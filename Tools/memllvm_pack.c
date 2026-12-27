/*
 * memllvm_pack.c -- Zero-dependency native MemLLVM flat binary extractor
 *
 * Replaces Tools/extract_flat_bin.py with a pure C Win32 executable requiring
 * no Python runtime. Parses PE32/PE32+ headers, packs loadable sections in
 * virtual-address order, collects DIR64 relocations, preserves .pdata / .rsrc,
 * encrypts .rsrc leaf payloads using BCryptGenRandom, wipes leftover PE export
 * directory metadata, and appends the x64 self-rebase bootstrap stub.
 *
 * Usage:
 *   memllvm_pack.exe <input.exe> <output.bin>
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "memllvm_pack_lib.h"
#include "memllvm_sparse.h"

#pragma comment(lib, "bcrypt.lib")

#define DIR64 10
#define MEMLLVM_PDATA_MAGIC 0x7A2F9B8C5E1D4A30ULL
#define MEMLLVM_RSRC_MAGIC  0x5D7B2E94A1C8F036ULL

typedef struct {
    char     name[9];
    uint32_t virt_size;
    uint32_t virt_addr;
    uint32_t raw_size;
    uint32_t raw_ptr;
    uint32_t span;
} PeSection;

typedef struct {
    uint32_t   entry_rva;
    uint64_t   image_base;
    uint32_t   export_rva;
    uint32_t   export_size;
    uint32_t   reloc_rva;
    uint32_t   reloc_size;
    uint16_t   num_sections;
    PeSection *sections;
} PeInfo;

typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} ByteVec;

static void bv_reserve(ByteVec *v, size_t need) {
    if (need <= v->cap) return;
    size_t new_cap = v->cap ? v->cap : 256;
    while (new_cap < need) new_cap *= 2;
    uint8_t *p = (uint8_t *)realloc(v->data, new_cap);
    if (!p) {
        fprintf(stderr, "[-] out of memory\n");
        exit(1);
    }
    v->data = p;
    v->cap = new_cap;
}

static void bv_push(ByteVec *v, uint8_t b) {
    bv_reserve(v, v->len + 1);
    v->data[v->len++] = b;
}

static void bv_append(ByteVec *v, const void *src, size_t n) {
    bv_reserve(v, v->len + n);
    memcpy(v->data + v->len, src, n);
    v->len += n;
}

static void bv_u32(ByteVec *v, uint32_t val) { bv_append(v, &val, 4); }
static void bv_u64(ByteVec *v, uint64_t val) { bv_append(v, &val, 8); }

static uint16_t read_u16(const uint8_t *p, size_t off) {
    uint16_t v;
    memcpy(&v, p + off, 2);
    return v;
}

static uint32_t read_u32(const uint8_t *p, size_t off) {
    uint32_t v;
    memcpy(&v, p + off, 4);
    return v;
}

static uint64_t read_u64(const uint8_t *p, size_t off) {
    uint64_t v;
    memcpy(&v, p + off, 8);
    return v;
}

static void write_u32(uint8_t *p, size_t off, uint32_t val) {
    memcpy(p + off, &val, 4);
}

static uint8_t *read_entire_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[-] cannot open input file: %s\n", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0) {
        fclose(f);
        fprintf(stderr, "[-] empty or invalid file: %s\n", path);
        return NULL;
    }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    *out_size = (size_t)sz;
    return buf;
}

static int parse_pe(const uint8_t *data, size_t size, PeInfo *pe) {
    memset(pe, 0, sizeof(*pe));
    if (size < 0x40 || data[0] != 'M' || data[1] != 'Z') {
        fprintf(stderr, "[-] not a PE file (missing MZ signature)\n");
        return 0;
    }
    uint32_t e_lfanew = read_u32(data, 0x3C);
    if ((size_t)e_lfanew + 24 > size || memcmp(data + e_lfanew, "PE\0\0", 4) != 0) {
        fprintf(stderr, "[-] not a PE file (missing PE signature)\n");
        return 0;
    }

    size_t coff = (size_t)e_lfanew + 4;
    uint16_t num_sections = read_u16(data, coff + 2);
    uint16_t opt_size = read_u16(data, coff + 16);
    size_t opt = coff + 20;
    if (opt + opt_size > size || opt_size < 2) {
        fprintf(stderr, "[-] truncated optional header\n");
        return 0;
    }

    uint16_t magic = read_u16(data, opt);
    uint32_t num_dirs = 0;
    size_t dir_off = 0;
    if (magic == 0x20B) {
        if (opt_size < 112) {
            fprintf(stderr, "[-] truncated PE32+ optional header\n");
            return 0;
        }
        pe->entry_rva = read_u32(data, opt + 16);
        pe->image_base = read_u64(data, opt + 24);
        num_dirs = read_u32(data, opt + 108);
        dir_off = opt + 112;
    } else if (magic == 0x10B) {
        if (opt_size < 96) {
            fprintf(stderr, "[-] truncated PE32 optional header\n");
            return 0;
        }
        pe->entry_rva = read_u32(data, opt + 16);
        pe->image_base = read_u32(data, opt + 28);
        num_dirs = read_u32(data, opt + 92);
        dir_off = opt + 96;
    } else {
        fprintf(stderr, "[-] unsupported optional header magic 0x%X\n", magic);
        return 0;
    }

    if (num_dirs > 0 && dir_off + 8 <= size) {
        pe->export_rva = read_u32(data, dir_off);
        pe->export_size = read_u32(data, dir_off + 4);
    }
    if (num_dirs > 5 && dir_off + 6 * 8 <= size) {
        pe->reloc_rva = read_u32(data, dir_off + 5 * 8);
        pe->reloc_size = read_u32(data, dir_off + 5 * 8 + 4);
    }

    size_t sec_off = opt + opt_size;
    if (sec_off + (size_t)num_sections * 40 > size) {
        fprintf(stderr, "[-] truncated section table\n");
        return 0;
    }

    pe->num_sections = num_sections;
    pe->sections = (PeSection *)calloc(num_sections ? num_sections : 1, sizeof(PeSection));
    if (!pe->sections) return 0;

    for (uint16_t i = 0; i < num_sections; ++i) {
        size_t hdr = sec_off + (size_t)i * 40;
        PeSection *s = &pe->sections[i];
        memcpy(s->name, data + hdr, 8);
        s->name[8] = '\0';
        for (int k = 7; k >= 0 && s->name[k] == '\0'; --k) s->name[k] = '\0';
        s->virt_size = read_u32(data, hdr + 8);
        s->virt_addr = read_u32(data, hdr + 12);
        s->raw_size  = read_u32(data, hdr + 16);
        s->raw_ptr   = read_u32(data, hdr + 20);
        s->span      = s->virt_size > 0 ? s->virt_size : s->raw_size;
    }
    return 1;
}

static int rva_to_file_off(const PeInfo *pe, uint32_t rva, size_t *out_off) {
    for (uint16_t i = 0; i < pe->num_sections; ++i) {
        const PeSection *s = &pe->sections[i];
        if (rva >= s->virt_addr && rva < s->virt_addr + s->span) {
            uint32_t delta = rva - s->virt_addr;
            if (delta >= s->raw_size) return 0;
            *out_off = (size_t)s->raw_ptr + delta;
            return 1;
        }
    }
    return 0;
}

static int is_skip_section(const char *name) {
    return strcmp(name, ".reloc") == 0 ||
           strcmp(name, ".edata") == 0 ||
           strcmp(name, ".idata") == 0 ||
           strcmp(name, ".tls") == 0;
}

static uint32_t *collect_dir64_relocs(const uint8_t *data, size_t data_size,
                                      const PeInfo *pe, uint32_t base_rva,
                                      uint32_t total_size, size_t *out_count) {
    *out_count = 0;
    if (!pe->reloc_rva || !pe->reloc_size) return NULL;
    size_t off = 0;
    if (!rva_to_file_off(pe, pe->reloc_rva, &off)) return NULL;
    size_t end = off + pe->reloc_size;
    if (end > data_size) end = data_size;

    size_t cap = 64, count = 0;
    uint32_t *relocs = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!relocs) return NULL;

    while (off + 8 <= end) {
        uint32_t page_rva = read_u32(data, off);
        uint32_t block_size = read_u32(data, off + 4);
        if (block_size < 8) break;
        size_t entry_off = off + 8;
        size_t block_end = off + block_size;
        if (block_end > end) block_end = end;
        while (entry_off + 2 <= block_end) {
            uint16_t word = read_u16(data, entry_off);
            uint16_t etype = word >> 12;
            uint32_t rva = page_rva + (word & 0xFFF);
            if (etype == DIR64) {
                if (rva >= base_rva) {
                    uint32_t target = rva - base_rva;
                    if (target < total_size) {
                        if (count == cap) {
                            cap *= 2;
                            uint32_t *np = (uint32_t *)realloc(relocs, cap * sizeof(uint32_t));
                            if (!np) { free(relocs); return NULL; }
                            relocs = np;
                        }
                        relocs[count++] = target;
                    }
                }
            } else if (etype != 0) {
                printf("[!] skipping non-DIR64 relocation type %u at RVA 0x%X\n",
                       (unsigned)etype, rva);
            }
            entry_off += 2;
        }
        off += block_size;
    }
    *out_count = count;
    return relocs;
}

static size_t find_magic_u64(const uint8_t *buf, size_t len, uint64_t magic) {
    if (len < 8) return (size_t)-1;
    for (size_t i = 0; i <= len - 8; ++i) {
        if (memcmp(buf + i, &magic, 8) == 0) return i;
    }
    return (size_t)-1;
}

static uint32_t gen_rand_key(void) {
    uint32_t val = 0;
    if (BCryptGenRandom(NULL, (PUCHAR)&val, sizeof(val),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        val = (uint32_t)GetTickCount64() ^ (GetCurrentProcessId() * 0x9E3779B9u);
    }
    return (val & 0x7FFFFFFFu) | 0x80000000u;
}

static void crypt_payload(uint8_t *buf, uint32_t size, uint32_t key, uint32_t rva) {
    uint32_t state = key ^ (rva * 0x9E3779B9u) ^ (size * 0x85EBCA6Bu);
    for (uint32_t i = 0; i < size; ++i) {
        state = state * 1664525u + 1013904223u;
        buf[i] ^= (uint8_t)(state >> 24);
    }
}

typedef struct {
    uint32_t rva;
    uint32_t size;
    uint32_t key;
} EncryptedLeaf;

typedef struct {
    EncryptedLeaf *items;
    size_t count;
    size_t cap;
} EncryptedLeafTable;

static uint32_t encrypt_leaf_once(EncryptedLeafTable *leaves, uint8_t *flat_buf,
                                  uint32_t rva, uint32_t payload_off, uint32_t sz,
                                  int *out_count, uint64_t *out_bytes) {
    for (size_t i = 0; i < leaves->count; ++i) {
        if (leaves->items[i].rva == rva && leaves->items[i].size == sz) {
            return leaves->items[i].key;
        }
    }
    uint32_t key = gen_rand_key();
    crypt_payload(flat_buf + payload_off, sz, key, rva);
    if (leaves->count == leaves->cap) {
        size_t new_cap = leaves->cap ? leaves->cap * 2 : 8;
        EncryptedLeaf *np = (EncryptedLeaf *)realloc(leaves->items, new_cap * sizeof(EncryptedLeaf));
        if (!np) return key;
        leaves->items = np;
        leaves->cap = new_cap;
    }
    leaves->items[leaves->count].rva = rva;
    leaves->items[leaves->count].size = sz;
    leaves->items[leaves->count].key = key;
    leaves->count++;
    (*out_count)++;
    *out_bytes += sz;
    return key;
}

static void walk_rsrc_dir(uint8_t *flat_buf, size_t flat_len,
                          uint32_t rsrc_offset, uint32_t rsrc_size,
                          uint32_t base_rva, uint32_t dir_rel_off,
                          EncryptedLeafTable *leaves,
                          int *out_count, uint64_t *out_bytes,
                          int depth) {
    if (depth > 8) return;
    if (dir_rel_off + 16 > rsrc_size) return;
    uint32_t abs_dir = rsrc_offset + dir_rel_off;
    if ((size_t)abs_dir + 16 > flat_len) return;

    uint16_t num_named = read_u16(flat_buf, abs_dir + 12);
    uint16_t num_id    = read_u16(flat_buf, abs_dir + 14);
    uint32_t total_entries = (uint32_t)num_named + (uint32_t)num_id;
    uint32_t entries_rel = dir_rel_off + 16;

    for (uint32_t i = 0; i < total_entries; ++i) {
        uint32_t entry_rel = entries_rel + i * 8;
        if (entry_rel + 8 > rsrc_size) break;
        uint32_t abs_entry = rsrc_offset + entry_rel;
        if ((size_t)abs_entry + 8 > flat_len) break;

        uint32_t offset_to_data = read_u32(flat_buf, abs_entry + 4);
        int is_dir = (offset_to_data & 0x80000000u) != 0;
        uint32_t target = offset_to_data & 0x7FFFFFFFu;

        if (is_dir) {
            walk_rsrc_dir(flat_buf, flat_len, rsrc_offset, rsrc_size,
                          base_rva, target, leaves, out_count, out_bytes, depth + 1);
        } else {
            uint32_t leaf_abs = rsrc_offset + target;
            if ((size_t)leaf_abs + 16 > flat_len) continue;
            uint32_t rva = read_u32(flat_buf, leaf_abs);
            uint32_t sz  = read_u32(flat_buf, leaf_abs + 4);
            if (sz == 0) continue;

            if (rva >= base_rva) {
                uint32_t payload_off = rva - base_rva;
                if ((size_t)payload_off + sz <= flat_len) {
                    uint32_t key = encrypt_leaf_once(leaves, flat_buf, rva, payload_off, sz,
                                                     out_count, out_bytes);
                    write_u32(flat_buf, leaf_abs + 12, key);
                }
            }
        }
    }
}

static int cmp_u32(const void *a, const void *b) {
    uint32_t ua = *(const uint32_t *)a;
    uint32_t ub = *(const uint32_t *)b;
    return (ua < ub) ? -1 : (ua > ub ? 1 : 0);
}

static void encode_uleb128_relocs(const uint32_t *relocs, size_t count, ByteVec *out) {
    out->len = 0;
    uint32_t prev = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t delta = relocs[i] - prev;
        prev = relocs[i];
        do {
            uint8_t byte = (uint8_t)(delta & 0x7Fu);
            delta >>= 7;
            if (delta != 0) byte |= 0x80u;
            bv_push(out, byte);
        } while (delta != 0);
    }
}

static void build_stub(ByteVec *code, uint32_t stub_offset, uint64_t orig_base,
                       uint32_t entry_offset, uint32_t num_relocs,
                       uint32_t reloc_table_offset, const uint8_t orig5[5],
                       int has_pdata_info, uint32_t pdata_info_offset,
                       uint32_t pdata_offset, uint32_t pdata_count,
                       uint32_t base_rva,
                       int has_rsrc_info, uint32_t rsrc_info_offset,
                       uint32_t rsrc_offset, uint32_t rsrc_size) {
    code->len = 0;

    /* 0. Preserve caller argument registers (rcx, rdx, r8, r9). */
    bv_push(code, 0x51);
    bv_push(code, 0x52);
    bv_append(code, "\x41\x50", 2);
    bv_append(code, "\x41\x51", 2);

    /* 1. call $+5 ; pop rdx ; sub rdx, stub_offset + pop_rdx_off */
    bv_append(code, "\xE8\x00\x00\x00\x00\x5A", 6);
    uint32_t pop_rdx_off = (uint32_t)(code->len - 1);
    bv_append(code, "\x48\x81\xEA", 3);
    bv_u32(code, stub_offset + pop_rdx_off);

    /* 2. r8 = Delta = current_base - orig_base */
    bv_append(code, "\x48\xB8", 2);
    bv_u64(code, orig_base);
    bv_append(code, "\x49\x89\xD0", 3);
    bv_append(code, "\x49\x29\xC0", 3);

    /* 3. jz skip_rebase */
    size_t jz_idx = code->len;
    bv_append(code, "\x74\x00", 2);

    /* 4. Walk ULEB128 delta-encoded DIR64 relocation table */
    if (num_relocs > 0) {
        bv_push(code, 0x57);                    /* push rdi */
        bv_push(code, 0x56);                    /* push rsi */
        bv_append(code, "\x4C\x8D\x8A", 3);     /* lea r9, [rdx + reloc_table_offset] */
        bv_u32(code, reloc_table_offset);
        bv_append(code, "\x41\xBA", 2);         /* mov r10d, num_relocs */
        bv_u32(code, num_relocs);
        bv_append(code, "\x45\x31\xDB", 3);     /* xor r11d, r11d (running offset = 0) */

        size_t outer_start = code->len;
        bv_append(code, "\x31\xC0", 2);         /* xor eax, eax (delta = 0) */
        bv_append(code, "\x31\xC9", 2);         /* xor ecx, ecx (shift = 0) */

        size_t uleb_start = code->len;
        bv_append(code, "\x41\x0F\xB6\x31", 4); /* movzx esi, byte ptr [r9] */
        bv_append(code, "\x49\xFF\xC1", 3);     /* inc r9 */
        bv_append(code, "\x89\xF7", 2);         /* mov edi, esi */
        bv_append(code, "\x83\xE7\x7F", 3);     /* and edi, 0x7F */
        bv_append(code, "\xD3\xE7", 2);         /* shl edi, cl */
        bv_append(code, "\x09\xF8", 2);         /* or eax, edi */
        bv_append(code, "\x80\xC1\x07", 3);     /* add cl, 7 */
        bv_append(code, "\x40\xF6\xC6\x80", 4); /* test sil, 0x80 */
        int8_t uleb_disp = (int8_t)((intptr_t)uleb_start - (intptr_t)(code->len + 2));
        bv_push(code, 0x75);                    /* jnz uleb_start */
        bv_push(code, (uint8_t)uleb_disp);

        bv_append(code, "\x41\x01\xC3", 3);     /* add r11d, eax */
        bv_append(code, "\x4E\x01\x04\x1A", 4); /* add qword ptr [rdx + r11], r8 */
        bv_append(code, "\x41\xFF\xCA", 3);     /* dec r10d */
        int8_t outer_disp = (int8_t)((intptr_t)outer_start - (intptr_t)(code->len + 2));
        bv_push(code, 0x75);                    /* jnz outer_start */
        bv_push(code, (uint8_t)outer_disp);

        bv_push(code, 0x5E);                    /* pop rsi */
        bv_push(code, 0x5F);                    /* pop rdi */
    }

    size_t skip_target = code->len;
    code->data[jz_idx + 1] = (uint8_t)(skip_target - (jz_idx + 2));

    /* 4.5. Populate MemLLVM_PDataInfo */
    if (has_pdata_info && pdata_count > 0) {
        bv_append(code, "\x48\x89\xD0", 3);
        if (base_rva != 0) {
            bv_append(code, "\x48\x2D", 2);
            bv_u32(code, base_rva);
        }
        bv_append(code, "\x48\x89\x82", 3);
        bv_u32(code, pdata_info_offset + 8);

        bv_append(code, "\x48\x8D\x82", 3);
        bv_u32(code, pdata_offset);
        bv_append(code, "\x48\x89\x82", 3);
        bv_u32(code, pdata_info_offset + 16);

        bv_append(code, "\xC7\x82", 2);
        bv_u32(code, pdata_info_offset + 24);
        bv_u32(code, pdata_count);
    }

    /* 4.6. Populate MemLLVM_ResourceInfo */
    if (has_rsrc_info && rsrc_size > 0) {
        bv_append(code, "\x48\x89\xD0", 3);
        if (base_rva != 0) {
            bv_append(code, "\x48\x2D", 2);
            bv_u32(code, base_rva);
        }
        bv_append(code, "\x48\x89\x82", 3);
        bv_u32(code, rsrc_info_offset + 8);

        bv_append(code, "\x48\x8D\x82", 3);
        bv_u32(code, rsrc_offset);
        bv_append(code, "\x48\x89\x82", 3);
        bv_u32(code, rsrc_info_offset + 16);

        bv_append(code, "\xC7\x82", 2);
        bv_u32(code, rsrc_info_offset + 24);
        bv_u32(code, rsrc_size);

        bv_append(code, "\xC7\x82", 2);
        bv_u32(code, rsrc_info_offset + 28);
        bv_u32(code, base_rva);
    }

    /* 5. Restore original 5 bytes at offset 0 */
    uint32_t orig_dw = read_u32(orig5, 0);
    uint8_t  orig_b  = orig5[4];
    bv_append(code, "\xC7\x02", 2);
    bv_u32(code, orig_dw);
    bv_append(code, "\xC6\x42\x04", 3);
    bv_push(code, orig_b);

    /* 6. Jump to entry_offset after restoring r9, r8, rdx, rcx */
    bv_append(code, "\x48\x8D\x82", 3);
    bv_u32(code, entry_offset);
    bv_append(code, "\x41\x59", 2);
    bv_append(code, "\x41\x58", 2);
    bv_push(code, 0x5A);
    bv_push(code, 0x59);
    bv_append(code, "\xFF\xE0", 2);
}

static int ends_with_ci(const char *s, const char *suffix) {
    size_t sl = strlen(s), su = strlen(suffix);
    if (sl < su) return 0;
    return _stricmp(s + sl - su, suffix) == 0;
}

static int write_flat_image_output(const uint8_t *flat_image, size_t flat_size,
                                   uint64_t entry_offset, const char *out_path,
                                   MemllvmPackFormat format) {
    if (format == MEMLLVM_PACK_FORMAT_RAW) {
        FILE *out = fopen(out_path, "wb");
        if (!out) {
            fprintf(stderr, "[-] cannot open output file: %s\n", out_path);
            return 1;
        }
        if (flat_size > 0 && fwrite(flat_image, 1, flat_size, out) != flat_size) {
            fprintf(stderr, "[-] failed writing output file: %s\n", out_path);
            fclose(out);
            return 1;
        }
        fclose(out);
        printf("[+] Wrote %s (%zu bytes, %.2f KB)\n",
               out_path, flat_size, (double)flat_size / 1024.0);
        return 0;
    }

    if (format == MEMLLVM_PACK_FORMAT_SPARSE_V1) {
        uint8_t *encoded = NULL;
        size_t encoded_size = 0;
        MemllvmSparseEncodeStats stats;
        MemllvmSparseError err = memllvm_sparse_encode(
            flat_image, flat_size, entry_offset, &encoded, &encoded_size, &stats);
        if (err != MEMLLVM_SPARSE_OK) {
            fprintf(stderr, "[-] sparse-v1 encode failed: %s\n", memllvm_sparse_error_str(err));
            return 1;
        }

        FILE *out = fopen(out_path, "wb");
        if (!out) {
            fprintf(stderr, "[-] cannot open output file: %s\n", out_path);
            free(encoded);
            return 1;
        }
        if (encoded_size > 0 && fwrite(encoded, 1, encoded_size, out) != encoded_size) {
            fprintf(stderr, "[-] failed writing output file: %s\n", out_path);
            fclose(out);
            free(encoded);
            return 1;
        }
        fclose(out);
        free(encoded);

        printf("[+] Sparse-v1: ranges=%u, stored=%zu B, metadata=%zu B, file=%zu B (%.2f KB), memory=%zu B (%.2f KB)\n",
               stats.range_count, stats.stored_payload_size, stats.metadata_size,
               stats.file_size, (double)stats.file_size / 1024.0,
               stats.memory_size, (double)stats.memory_size / 1024.0);
        if (stats.file_size >= stats.memory_size) {
            printf("[!] Notice: sparse-v1 file (%zu B) is not smaller than raw (%zu B) due to container metadata.\n",
                   stats.file_size, stats.memory_size);
        }
        printf("[+] Wrote %s (format=sparse-v1)\n", out_path);
        return 0;
    }

    fprintf(stderr, "[-] unsupported pack output format: %d\n", (int)format);
    return 1;
}

int memllvm_pack_pe_buffer_ex(const uint8_t *pe_data, size_t pe_size,
                              const char *out_path, const char *display_name,
                              const MemllvmPackOptions *opts) {
    MemllvmPackFormat format = opts ? opts->format : MEMLLVM_PACK_FORMAT_RAW;
    const char *in_path = display_name ? display_name : "<memory>";
    if (!pe_data || pe_size == 0 || !out_path) return 1;

    PeInfo pe;
    if (!parse_pe(pe_data, pe_size, &pe)) {
        return 1;
    }

    int pe_has_pdata_magic = 0;
    for (uint16_t i = 0; i < pe.num_sections; ++i) {
        const PeSection *s = &pe.sections[i];
        if (is_skip_section(s->name) || strcmp(s->name, ".pdata") == 0) continue;
        uint32_t copy_len = s->raw_size < s->span ? s->raw_size : s->span;
        if (copy_len >= 8 && (size_t)s->raw_ptr + copy_len <= pe_size) {
            if (find_magic_u64(pe_data + s->raw_ptr, copy_len, MEMLLVM_PDATA_MAGIC) != (size_t)-1) {
                pe_has_pdata_magic = 1;
                break;
            }
        }
    }

    uint32_t base_rva = UINT32_MAX;
    uint32_t max_rva = 0;
    int packed_count = 0;

    for (uint16_t i = 0; i < pe.num_sections; ++i) {
        const PeSection *s = &pe.sections[i];
        if (strcmp(s->name, ".tls") == 0) {
            printf("[!] Notice: .tls section skipped. Native Thread Local Storage "
                   "(__declspec(thread)) requires OS TEB initialization not present "
                   "in flat memory binaries. Use MemLLVM thread-safe local statics or atomics.\n");
        }
        if (is_skip_section(s->name) || s->span == 0) continue;
        if (strcmp(s->name, ".pdata") == 0 && !pe_has_pdata_magic) continue;
        if (s->virt_addr < base_rva) base_rva = s->virt_addr;
        if (s->virt_addr + s->span > max_rva) max_rva = s->virt_addr + s->span;
        packed_count++;
    }

    if (packed_count == 0) {
        fprintf(stderr, "[-] no loadable sections found in %s\n", in_path);
        free(pe.sections);
        return 1;
    }

    if (pe.entry_rva < base_rva) {
        fprintf(stderr, "[-] entry point RVA 0x%X is below packed base 0x%X\n",
                pe.entry_rva, base_rva);
        free(pe.sections);
        return 1;
    }

    uint32_t entry_offset = pe.entry_rva - base_rva;
    uint64_t orig_base = pe.image_base + base_rva;
    uint32_t total_size = max_rva - base_rva;

    printf("[*] Processing PE: %s\n", in_path);
    printf("  ImageBase      : 0x%llX\n", (unsigned long long)pe.image_base);
    printf("  Base RVA       : 0x%X  (orig_base = 0x%llX)\n",
           base_rva, (unsigned long long)orig_base);
    printf("  Entry RVA      : 0x%X  (flat offset = 0x%X)\n",
           pe.entry_rva, entry_offset);

    uint8_t *flat_buf = (uint8_t *)calloc(total_size ? total_size : 1, 1);
    if (!flat_buf) {
        free(pe.sections);
        return 1;
    }

    const PeSection *pdata_sec = NULL;
    const PeSection *rsrc_sec = NULL;

    for (uint16_t i = 0; i < pe.num_sections; ++i) {
        const PeSection *s = &pe.sections[i];
        if (is_skip_section(s->name) || s->span == 0) continue;
        if (strcmp(s->name, ".pdata") == 0 && !pe_has_pdata_magic) continue;
        uint32_t off = s->virt_addr - base_rva;
        uint32_t copy_len = s->raw_size < s->span ? s->raw_size : s->span;
        if (copy_len > 0 && (size_t)s->raw_ptr + copy_len <= pe_size) {
            memcpy(flat_buf + off, pe_data + s->raw_ptr, copy_len);
        }
        printf("  Section %-8s RVA=0x%-6X span=0x%-6X raw=0x%-6X -> off 0x%X\n",
               s->name, s->virt_addr, s->span, s->raw_size, off);
        if (strcmp(s->name, ".pdata") == 0) pdata_sec = s;
        if (strcmp(s->name, ".rsrc") == 0) rsrc_sec = s;
    }

    printf("[+] Flat image size: %u bytes (0x%X)\n", total_size, total_size);

    size_t num_relocs = 0;
    uint32_t *relocs = collect_dir64_relocs(pe_data, pe_size, &pe, base_rva, total_size, &num_relocs);
    printf("[+] DIR64 relocations: %zu\n", num_relocs);

    uint32_t pdata_offset = 0, pdata_count = 0;
    if (pdata_sec) {
        pdata_offset = pdata_sec->virt_addr - base_rva;
        pdata_count = pdata_sec->span / 12;
        printf("  [+] Exception Handling: Preserved .pdata (%u entries at offset 0x%X)\n",
               pdata_count, pdata_offset);
    }

    if (pe.export_size > 0 && pe.export_rva >= base_rva) {
        uint32_t exp_off = pe.export_rva - base_rva;
        if ((size_t)exp_off + pe.export_size <= total_size) {
            printf("  [+] Sanitization: Wiped PE export directory (%u bytes at offset 0x%X)\n",
                   pe.export_size, exp_off);
            memset(flat_buf + exp_off, 0, pe.export_size);
        }
    }

    size_t pdata_info_idx = find_magic_u64(flat_buf, total_size, MEMLLVM_PDATA_MAGIC);
    int has_pdata_info = (pdata_info_idx != (size_t)-1);
    if (has_pdata_info && pdata_count > 0) {
        printf("  [+] Exception Handling: Bound MemLLVM_PDataInfo descriptor at offset 0x%zX\n",
               pdata_info_idx);
    }

    uint32_t rsrc_offset = 0, rsrc_size = 0;
    if (rsrc_sec) {
        rsrc_offset = rsrc_sec->virt_addr - base_rva;
        rsrc_size = rsrc_sec->span;
        printf("  [+] Resources: Preserved .rsrc (%u bytes at offset 0x%X)\n",
               rsrc_size, rsrc_offset);
        if (rsrc_size >= 16) {
            int enc_count = 0;
            uint64_t enc_bytes = 0;
            EncryptedLeafTable leaves = {0};
            walk_rsrc_dir(flat_buf, total_size, rsrc_offset, rsrc_size,
                          base_rva, 0, &leaves, &enc_count, &enc_bytes, 0);
            free(leaves.items);
            if (enc_count > 0) {
                printf("  [+] Resources: Encrypted %d leaf payloads (%llu bytes) with independent random keys\n",
                       enc_count, (unsigned long long)enc_bytes);
            }
        }
    }

    size_t rsrc_info_idx = find_magic_u64(flat_buf, total_size, MEMLLVM_RSRC_MAGIC);
    int has_rsrc_info = (rsrc_info_idx != (size_t)-1);
    if (has_rsrc_info && rsrc_size > 0) {
        printf("  [+] Resources: Bound MemLLVM_ResourceInfo descriptor at offset 0x%zX\n",
               rsrc_info_idx);
    }

    int need_stub = (num_relocs > 0 || entry_offset != 0 ||
                     (has_pdata_info && pdata_count > 0) ||
                     (has_rsrc_info && rsrc_size > 0));

    if (!need_stub) {
        printf("[+] Stub omitted (zero relocs, entry at 0x0, no dynamic descriptors)\n");
        int rc = write_flat_image_output(flat_buf, total_size, 0, out_path, format);
        free(relocs);
        free(flat_buf);
        free(pe.sections);
        return rc;
    }

    if (total_size < 5) {
        fprintf(stderr, "[-] flat image too small to host the entry stub\n");
        free(relocs);
        free(flat_buf);
        free(pe.sections);
        return 1;
    }

    uint8_t orig5[5];
    memcpy(orig5, flat_buf, 5);

    ByteVec packed_relocs = {0};
    if (num_relocs > 0) {
        qsort(relocs, num_relocs, sizeof(uint32_t), cmp_u32);
        size_t uniq = 0;
        for (size_t i = 0; i < num_relocs; ++i) {
            if (uniq == 0 || relocs[i] != relocs[uniq - 1]) {
                relocs[uniq++] = relocs[i];
            }
        }
        num_relocs = uniq;
        encode_uleb128_relocs(relocs, num_relocs, &packed_relocs);
    }

    uint32_t stub_offset = (total_size + 15u) & ~15u;

    ByteVec stub = {0};
    build_stub(&stub, stub_offset, orig_base, entry_offset, (uint32_t)num_relocs, 0, orig5,
               has_pdata_info, (uint32_t)pdata_info_idx, pdata_offset, pdata_count, base_rva,
               has_rsrc_info, (uint32_t)rsrc_info_idx, rsrc_offset, rsrc_size);
    uint32_t reloc_table_offset = stub_offset + (uint32_t)stub.len;

    build_stub(&stub, stub_offset, orig_base, entry_offset, (uint32_t)num_relocs,
               reloc_table_offset, orig5,
               has_pdata_info, (uint32_t)pdata_info_idx, pdata_offset, pdata_count, base_rva,
               has_rsrc_info, (uint32_t)rsrc_info_idx, rsrc_offset, rsrc_size);

    /* Patch entry offset 0 with `E9 rel32` jump to stub */
    flat_buf[0] = 0xE9;
    write_u32(flat_buf, 1, stub_offset - 5u);

    size_t final_size = (size_t)stub_offset + stub.len + packed_relocs.len;
    uint8_t *final_buf = (uint8_t *)calloc(final_size ? final_size : 1, 1);
    if (!final_buf) {
        fprintf(stderr, "[-] out of memory allocating final flat image (%zu bytes)\n", final_size);
        free(packed_relocs.data);
        free(stub.data);
        free(relocs);
        free(flat_buf);
        free(pe.sections);
        return 1;
    }

    memcpy(final_buf, flat_buf, total_size);
    /* pad_len bytes between total_size and stub_offset are already zero from calloc */
    memcpy(final_buf + stub_offset, stub.data, stub.len);
    if (packed_relocs.len > 0) {
        memcpy(final_buf + stub_offset + stub.len, packed_relocs.data, packed_relocs.len);
    }

    printf("[+] Stub at 0x%X, ULEB128 reloc table at 0x%X (%zu bytes for %zu relocs)\n",
           stub_offset, reloc_table_offset, packed_relocs.len, num_relocs);
    int rc = write_flat_image_output(final_buf, final_size, 0, out_path, format);

    free(final_buf);
    free(packed_relocs.data);
    free(stub.data);
    free(relocs);
    free(flat_buf);
    free(pe.sections);
    return rc;
}

int memllvm_pack_pe_buffer(const uint8_t *pe_data, size_t pe_size,
                           const char *out_path, const char *display_name) {
    MemllvmPackOptions opts;
    opts.format = MEMLLVM_PACK_FORMAT_RAW;
    return memllvm_pack_pe_buffer_ex(pe_data, pe_size, out_path, display_name, &opts);
}

int memllvm_pack_pe_file_ex(const char *in_path, const char *out_path,
                            const MemllvmPackOptions *opts) {
    size_t pe_size = 0;
    uint8_t *pe_data = read_entire_file(in_path, &pe_size);
    if (!pe_data) return 1;
    int rc = memllvm_pack_pe_buffer_ex(pe_data, pe_size, out_path, in_path, opts);
    free(pe_data);
    return rc;
}

int memllvm_pack_pe_file(const char *in_path, const char *out_path) {
    MemllvmPackOptions opts;
    opts.format = MEMLLVM_PACK_FORMAT_RAW;
    return memllvm_pack_pe_file_ex(in_path, out_path, &opts);
}

#ifndef MEMLLVM_PACK_AS_LIB
static int parse_pack_format(const char *val, MemllvmPackFormat *out_fmt) {
    if (_stricmp(val, "raw") == 0) {
        *out_fmt = MEMLLVM_PACK_FORMAT_RAW;
        return 1;
    }
    if (_stricmp(val, "sparse-v1") == 0) {
        *out_fmt = MEMLLVM_PACK_FORMAT_SPARSE_V1;
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    MemllvmPackOptions opts;
    opts.format = MEMLLVM_PACK_FORMAT_RAW;
    const char *pos[2] = { NULL, NULL };
    int pos_count = 0;

    for (int i = 1; i < argc; ++i) {
        if (_strnicmp(argv[i], "--format=", 9) == 0) {
            if (!parse_pack_format(argv[i] + 9, &opts.format)) {
                fprintf(stderr, "[-] invalid --format value '%s' (expected raw or sparse-v1)\n",
                        argv[i] + 9);
                return 2;
            }
        } else if (_stricmp(argv[i], "--format") == 0 && i + 1 < argc) {
            if (!parse_pack_format(argv[++i], &opts.format)) {
                fprintf(stderr, "[-] invalid --format value '%s' (expected raw or sparse-v1)\n",
                        argv[i]);
                return 2;
            }
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "[-] unknown option: %s\n", argv[i]);
            return 2;
        } else if (pos_count < 2) {
            pos[pos_count++] = argv[i];
        } else {
            pos_count++;
        }
    }

    if (pos_count != 2) {
        printf("usage: memllvm_pack [--format=raw|sparse-v1] <input.exe> <output.bin|.mbin>\n");
        return 2;
    }

    const char *in_path = pos[0];
    const char *out_path = pos[1];
    if ((ends_with_ci(in_path, ".bin") || ends_with_ci(in_path, ".mbin")) &&
        ends_with_ci(out_path, ".exe")) {
        in_path = pos[1];
        out_path = pos[0];
    }

    return memllvm_pack_pe_file_ex(in_path, out_path, &opts);
}
#endif
