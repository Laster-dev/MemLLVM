#pragma once

/*
 * MemLLVM Sparse v1 Container Format ("MLVMSP01")
 *
 * Wire layout (all integers are explicit little-endian, no struct padding):
 *
 *   Header (48 bytes):
 *     [0..7]   magic[8]             = "MLVMSP01"
 *     [8..9]   version              = 1 (uint16)
 *     [10..11] flags                = 0 (uint16, must be 0 in v1)
 *     [12..15] header_size          = 48 (uint32)
 *     [16..23] image_memory_size    = logical flat image size in memory (uint64)
 *     [24..31] entry_offset         = execution entry offset in memory (uint64)
 *     [32..35] range_count          = number of copy ranges (uint32)
 *     [36..39] range_table_offset   = 48 (uint32)
 *     [40..47] stored_payload_size  = total payload bytes across ranges (uint64)
 *
 *   Range Table (range_count * 24 bytes, at range_table_offset):
 *     Each entry (24 bytes):
 *       [0..7]   file_offset        (uint64)
 *       [8..15]  memory_offset      (uint64)
 *       [16..23] length             (uint64)
 *
 *   Payload Bytes:
 *     Concatenated raw byte runs starting at range_table_offset + range_count * 24.
 *     All memory offsets not covered by any range are zero-filled.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MEMLLVM_SPARSE_MAGIC_LEN          8u
#define MEMLLVM_SPARSE_VERSION_1          1u
#define MEMLLVM_SPARSE_HEADER_SIZE        48u
#define MEMLLVM_SPARSE_RANGE_SIZE         24u
#define MEMLLVM_SPARSE_MIN_ZERO_RUN       64u

/* Defensive limits to reject hostile/corrupted containers before allocation. */
#define MEMLLVM_SPARSE_MAX_FILE_SIZE      ((uint64_t)512u * 1024u * 1024u)
#define MEMLLVM_SPARSE_MAX_MEMORY_SIZE    ((uint64_t)512u * 1024u * 1024u)
#define MEMLLVM_SPARSE_MAX_RANGES         65536u

typedef enum MemllvmSparseError {
    MEMLLVM_SPARSE_OK = 0,
    MEMLLVM_SPARSE_ERR_BAD_ARG = 1,
    MEMLLVM_SPARSE_ERR_BAD_MAGIC = 2,
    MEMLLVM_SPARSE_ERR_TRUNCATED = 3,
    MEMLLVM_SPARSE_ERR_BAD_VERSION = 4,
    MEMLLVM_SPARSE_ERR_BAD_FLAGS = 5,
    MEMLLVM_SPARSE_ERR_BAD_HEADER = 6,
    MEMLLVM_SPARSE_ERR_MEMORY_LIMIT = 7,
    MEMLLVM_SPARSE_ERR_RANGE_LIMIT = 8,
    MEMLLVM_SPARSE_ERR_BAD_ENTRY = 9,
    MEMLLVM_SPARSE_ERR_BAD_RANGE = 10,
    MEMLLVM_SPARSE_ERR_OVERLAP = 11,
    MEMLLVM_SPARSE_ERR_PAYLOAD_MISMATCH = 12,
    MEMLLVM_SPARSE_ERR_OOM = 13
} MemllvmSparseError;

typedef struct MemllvmSparseHeader {
    uint16_t version;
    uint16_t flags;
    uint32_t header_size;
    uint64_t image_memory_size;
    uint64_t entry_offset;
    uint32_t range_count;
    uint32_t range_table_offset;
    uint64_t stored_payload_size;
} MemllvmSparseHeader;

typedef struct MemllvmSparseRange {
    uint64_t file_offset;
    uint64_t memory_offset;
    uint64_t length;
} MemllvmSparseRange;

typedef struct MemllvmSparseEncodeStats {
    size_t memory_size;
    size_t file_size;
    size_t metadata_size;
    size_t stored_payload_size;
    uint32_t range_count;
} MemllvmSparseEncodeStats;

static inline const char *memllvm_sparse_error_str(MemllvmSparseError err) {
    switch (err) {
    case MEMLLVM_SPARSE_OK: return "ok";
    case MEMLLVM_SPARSE_ERR_BAD_ARG: return "invalid argument";
    case MEMLLVM_SPARSE_ERR_BAD_MAGIC: return "invalid sparse magic";
    case MEMLLVM_SPARSE_ERR_TRUNCATED: return "truncated sparse container";
    case MEMLLVM_SPARSE_ERR_BAD_VERSION: return "unsupported sparse container version";
    case MEMLLVM_SPARSE_ERR_BAD_FLAGS: return "unsupported sparse container flags";
    case MEMLLVM_SPARSE_ERR_BAD_HEADER: return "invalid sparse header layout";
    case MEMLLVM_SPARSE_ERR_MEMORY_LIMIT: return "image_memory_size out of bounds";
    case MEMLLVM_SPARSE_ERR_RANGE_LIMIT: return "range_count exceeds limit";
    case MEMLLVM_SPARSE_ERR_BAD_ENTRY: return "entry_offset out of bounds";
    case MEMLLVM_SPARSE_ERR_BAD_RANGE: return "copy range out of bounds or overflow";
    case MEMLLVM_SPARSE_ERR_OVERLAP: return "copy ranges are unsorted or overlapping";
    case MEMLLVM_SPARSE_ERR_PAYLOAD_MISMATCH: return "stored_payload_size mismatch";
    case MEMLLVM_SPARSE_ERR_OOM: return "out of memory";
    }
    return "unknown error";
}

static inline uint16_t memllvm_sp_rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t memllvm_sp_rd32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint64_t memllvm_sp_rd64(const uint8_t *p) {
    return (uint64_t)memllvm_sp_rd32(p) |
           ((uint64_t)memllvm_sp_rd32(p + 4) << 32);
}

static inline void memllvm_sp_wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void memllvm_sp_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void memllvm_sp_wr64(uint8_t *p, uint64_t v) {
    memllvm_sp_wr32(p, (uint32_t)(v & 0xFFFFFFFFu));
    memllvm_sp_wr32(p + 4, (uint32_t)(v >> 32));
}

static inline int memllvm_sparse_has_magic(const uint8_t *data, size_t size) {
    static const uint8_t kMagic[8] = { 'M', 'L', 'V', 'M', 'S', 'P', '0', '1' };
    if (!data || size < MEMLLVM_SPARSE_MAGIC_LEN) return 0;
    return memcmp(data, kMagic, MEMLLVM_SPARSE_MAGIC_LEN) == 0;
}

static inline MemllvmSparseError memllvm_sparse_validate(
    const uint8_t *data, size_t size, MemllvmSparseHeader *out_hdr) {
    if (!data) return MEMLLVM_SPARSE_ERR_BAD_ARG;
    if (!memllvm_sparse_has_magic(data, size)) return MEMLLVM_SPARSE_ERR_BAD_MAGIC;
    if (size < MEMLLVM_SPARSE_HEADER_SIZE) return MEMLLVM_SPARSE_ERR_TRUNCATED;
    if ((uint64_t)size > MEMLLVM_SPARSE_MAX_FILE_SIZE) return MEMLLVM_SPARSE_ERR_MEMORY_LIMIT;

    MemllvmSparseHeader h;
    h.version             = memllvm_sp_rd16(data + 8);
    h.flags               = memllvm_sp_rd16(data + 10);
    h.header_size         = memllvm_sp_rd32(data + 12);
    h.image_memory_size   = memllvm_sp_rd64(data + 16);
    h.entry_offset        = memllvm_sp_rd64(data + 24);
    h.range_count         = memllvm_sp_rd32(data + 32);
    h.range_table_offset  = memllvm_sp_rd32(data + 36);
    h.stored_payload_size = memllvm_sp_rd64(data + 40);

    if (h.version != MEMLLVM_SPARSE_VERSION_1) return MEMLLVM_SPARSE_ERR_BAD_VERSION;
    if (h.flags != 0) return MEMLLVM_SPARSE_ERR_BAD_FLAGS;
    if (h.header_size != MEMLLVM_SPARSE_HEADER_SIZE) return MEMLLVM_SPARSE_ERR_BAD_HEADER;
    if (h.range_table_offset != MEMLLVM_SPARSE_HEADER_SIZE) return MEMLLVM_SPARSE_ERR_BAD_HEADER;
    if (h.image_memory_size == 0 || h.image_memory_size > MEMLLVM_SPARSE_MAX_MEMORY_SIZE) {
        return MEMLLVM_SPARSE_ERR_MEMORY_LIMIT;
    }
    if (h.entry_offset >= h.image_memory_size) return MEMLLVM_SPARSE_ERR_BAD_ENTRY;
    if (h.range_count > MEMLLVM_SPARSE_MAX_RANGES) return MEMLLVM_SPARSE_ERR_RANGE_LIMIT;

    uint64_t table_bytes = (uint64_t)h.range_count * (uint64_t)MEMLLVM_SPARSE_RANGE_SIZE;
    uint64_t table_end = (uint64_t)h.range_table_offset + table_bytes;
    if (table_end < (uint64_t)h.range_table_offset || table_end > (uint64_t)size) {
        return MEMLLVM_SPARSE_ERR_TRUNCATED;
    }

    uint64_t prev_mem_end = 0;
    uint64_t total_len = 0;
    for (uint32_t i = 0; i < h.range_count; ++i) {
        const uint8_t *rp = data + h.range_table_offset + (size_t)i * MEMLLVM_SPARSE_RANGE_SIZE;
        uint64_t file_off = memllvm_sp_rd64(rp + 0);
        uint64_t mem_off  = memllvm_sp_rd64(rp + 8);
        uint64_t len      = memllvm_sp_rd64(rp + 16);

        if (len == 0) return MEMLLVM_SPARSE_ERR_BAD_RANGE;
        if (file_off < table_end) return MEMLLVM_SPARSE_ERR_BAD_RANGE;

        uint64_t file_end = file_off + len;
        if (file_end < file_off || file_end > (uint64_t)size) {
            return MEMLLVM_SPARSE_ERR_BAD_RANGE;
        }

        uint64_t mem_end = mem_off + len;
        if (mem_end < mem_off || mem_end > h.image_memory_size) {
            return MEMLLVM_SPARSE_ERR_BAD_RANGE;
        }

        if (i > 0 && mem_off < prev_mem_end) {
            return MEMLLVM_SPARSE_ERR_OVERLAP;
        }
        prev_mem_end = mem_end;

        uint64_t next_total = total_len + len;
        if (next_total < total_len) return MEMLLVM_SPARSE_ERR_BAD_RANGE;
        total_len = next_total;
    }

    if (total_len != h.stored_payload_size) {
        return MEMLLVM_SPARSE_ERR_PAYLOAD_MISMATCH;
    }
    if (table_end + total_len < table_end || table_end + total_len > (uint64_t)size) {
        return MEMLLVM_SPARSE_ERR_TRUNCATED;
    }

    if (out_hdr) *out_hdr = h;
    return MEMLLVM_SPARSE_OK;
}

static inline MemllvmSparseError memllvm_sparse_decode(
    const uint8_t *src, size_t src_size,
    uint8_t *dst, size_t dst_size,
    MemllvmSparseHeader *out_hdr) {
    MemllvmSparseHeader h;
    MemllvmSparseError err = memllvm_sparse_validate(src, src_size, &h);
    if (err != MEMLLVM_SPARSE_OK) return err;
    if (!dst || (uint64_t)dst_size < h.image_memory_size) {
        return MEMLLVM_SPARSE_ERR_BAD_ARG;
    }

    /* Always explicitly zero the logical image (safe even on reused buffers). */
    memset(dst, 0, (size_t)h.image_memory_size);

    for (uint32_t i = 0; i < h.range_count; ++i) {
        const uint8_t *rp = src + h.range_table_offset + (size_t)i * MEMLLVM_SPARSE_RANGE_SIZE;
        uint64_t file_off = memllvm_sp_rd64(rp + 0);
        uint64_t mem_off  = memllvm_sp_rd64(rp + 8);
        uint64_t len      = memllvm_sp_rd64(rp + 16);
        memcpy(dst + (size_t)mem_off, src + (size_t)file_off, (size_t)len);
    }

    if (out_hdr) *out_hdr = h;
    return MEMLLVM_SPARSE_OK;
}

static inline MemllvmSparseError memllvm_sparse_encode(
    const uint8_t *flat_buf, size_t flat_size, uint64_t entry_offset,
    uint8_t **out_buf, size_t *out_size, MemllvmSparseEncodeStats *out_stats) {
    if (!flat_buf || !out_buf || !out_size) return MEMLLVM_SPARSE_ERR_BAD_ARG;
    *out_buf = NULL;
    *out_size = 0;

    if (flat_size == 0 || (uint64_t)flat_size > MEMLLVM_SPARSE_MAX_MEMORY_SIZE) {
        return MEMLLVM_SPARSE_ERR_MEMORY_LIMIT;
    }
    if (entry_offset >= (uint64_t)flat_size) {
        return MEMLLVM_SPARSE_ERR_BAD_ENTRY;
    }

    size_t cap = 16;
    size_t count = 0;
    MemllvmSparseRange *ranges = (MemllvmSparseRange *)malloc(cap * sizeof(MemllvmSparseRange));
    if (!ranges) return MEMLLVM_SPARSE_ERR_OOM;

    /* Scan for non-zero runs, splitting only on zero runs >= MEMLLVM_SPARSE_MIN_ZERO_RUN. */
    size_t pos = 0;
    while (pos < flat_size) {
        while (pos < flat_size && flat_buf[pos] == 0) ++pos;
        if (pos >= flat_size) break;

        size_t run_start = pos;
        size_t run_end = pos;
        while (pos < flat_size) {
            if (flat_buf[pos] != 0) {
                ++pos;
                run_end = pos;
            } else {
                size_t zstart = pos;
                while (pos < flat_size && flat_buf[pos] == 0) ++pos;
                size_t zlen = pos - zstart;
                if (pos >= flat_size || zlen >= MEMLLVM_SPARSE_MIN_ZERO_RUN) {
                    break;
                }
                /* Small interior zero gap: keep inside current range to save range table overhead. */
            }
        }

        if (count >= MEMLLVM_SPARSE_MAX_RANGES) {
            /* Merge tail into last range if we ever hit the range cap. */
            ranges[count - 1].length = (uint64_t)run_end - ranges[count - 1].memory_offset;
        } else {
            if (count == cap) {
                size_t new_cap = cap * 2;
                MemllvmSparseRange *nr = (MemllvmSparseRange *)realloc(
                    ranges, new_cap * sizeof(MemllvmSparseRange));
                if (!nr) {
                    free(ranges);
                    return MEMLLVM_SPARSE_ERR_OOM;
                }
                ranges = nr;
                cap = new_cap;
            }
            ranges[count].file_offset = 0;
            ranges[count].memory_offset = (uint64_t)run_start;
            ranges[count].length = (uint64_t)(run_end - run_start);
            ++count;
        }
    }

    uint64_t stored_payload = 0;
    for (size_t i = 0; i < count; ++i) {
        stored_payload += ranges[i].length;
    }

    size_t meta_size = (size_t)MEMLLVM_SPARSE_HEADER_SIZE + count * (size_t)MEMLLVM_SPARSE_RANGE_SIZE;
    size_t total_file_size = meta_size + (size_t)stored_payload;
    uint8_t *buf = (uint8_t *)malloc(total_file_size);
    if (!buf) {
        free(ranges);
        return MEMLLVM_SPARSE_ERR_OOM;
    }

    /* Write fixed little-endian header */
    static const uint8_t kMagic[8] = { 'M', 'L', 'V', 'M', 'S', 'P', '0', '1' };
    memcpy(buf, kMagic, 8);
    memllvm_sp_wr16(buf + 8,  (uint16_t)MEMLLVM_SPARSE_VERSION_1);
    memllvm_sp_wr16(buf + 10, 0);
    memllvm_sp_wr32(buf + 12, (uint32_t)MEMLLVM_SPARSE_HEADER_SIZE);
    memllvm_sp_wr64(buf + 16, (uint64_t)flat_size);
    memllvm_sp_wr64(buf + 24, entry_offset);
    memllvm_sp_wr32(buf + 32, (uint32_t)count);
    memllvm_sp_wr32(buf + 36, (uint32_t)MEMLLVM_SPARSE_HEADER_SIZE);
    memllvm_sp_wr64(buf + 40, stored_payload);

    /* Write range table and concatenated payload bytes */
    uint64_t payload_cursor = (uint64_t)meta_size;
    for (size_t i = 0; i < count; ++i) {
        uint8_t *rp = buf + MEMLLVM_SPARSE_HEADER_SIZE + i * MEMLLVM_SPARSE_RANGE_SIZE;
        ranges[i].file_offset = payload_cursor;
        memllvm_sp_wr64(rp + 0,  ranges[i].file_offset);
        memllvm_sp_wr64(rp + 8,  ranges[i].memory_offset);
        memllvm_sp_wr64(rp + 16, ranges[i].length);

        memcpy(buf + (size_t)payload_cursor,
               flat_buf + (size_t)ranges[i].memory_offset,
               (size_t)ranges[i].length);
        payload_cursor += ranges[i].length;
    }

    free(ranges);

    *out_buf = buf;
    *out_size = total_file_size;
    if (out_stats) {
        out_stats->memory_size = flat_size;
        out_stats->file_size = total_file_size;
        out_stats->metadata_size = meta_size;
        out_stats->stored_payload_size = (size_t)stored_payload;
        out_stats->range_count = (uint32_t)count;
    }
    return MEMLLVM_SPARSE_OK;
}

#ifdef __cplusplus
}
#endif
