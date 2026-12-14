#!/usr/bin/env python3
"""
MemLLVM flat binary extractor with self-rebase stub (legacy raw .bin only).

Note: This reference script only emits legacy raw flat .bin images. For
sparse-v1 (.mbin) container output, use `Tools/memllvm_pack.exe --format=sparse-v1`
or `Tools/memllvm-ld.exe /memllvm-format:sparse-v1`.

Turns a linked PE produced by the MemLLVM pipeline into a contiguous,
position-independent blob that can be dropped into arbitrary memory and
executed with a plain `jmp` to its first byte.

This script has no third-party dependency (no pefile); it walks the PE headers
by hand so it can be used as a generic post-link step from any build system.

    python extract_flat_bin.py <input.exe> <output.bin>

Layout of the produced blob
---------------------------
    0x0000                  : `E9 rel32` -> self-rebase stub (the original 5
                              bytes are saved and restored by the stub)
    [base_rva .. max_rva)   : section contents, in virtual-address order
    align 16                : stub
    stub + len(stub)        : DIR64 relocation table (u32 offsets, flat-relative)

Two things used to be wrong here and both are fixed:

1. `base_rva` was taken from `AddressOfEntryPoint`. That is only valid when the
   entry point happens to sit exactly at the start of the packed image, which is
   true for the bundled examples but false in general -- e.g. mimikatz has
   entry RVA 0x1028B0 while its first packed section starts at 0x1000. The
   resulting negative offset silently wrapped around and produced a blob whose
   real entry sat ~1 MB past where the stub jumped.

2. There was no relocation handling at all, so the output was not relocatable.
   Any absolute pointer baked in by the linker (vtables, string literals in
   .rdata, function pointer tables) still pointed at the original ImageBase.
"""

import struct
import sys

# IMAGE_REL_BASED_DIR64
DIR64 = 10

# Sections that carry no loadable content: the relocation directory is consumed
# to build the flat reloc table, and the symbol/import tables do not exist in a
# /nodefaultlib flat link anyway.
SKIP_SECTIONS = ('.reloc', '.edata', '.idata', '.tls')
SECTION_DIAGNOSTICS = {
    '.tls': '[!] Notice: .tls section skipped. Native Thread Local Storage (__declspec(thread)) requires OS TEB initialization not present in flat memory binaries. Use MemLLVM thread-safe local statics or atomics.'
}


def _u16(data, off):
    return struct.unpack_from('<H', data, off)[0]


def _u32(data, off):
    return struct.unpack_from('<I', data, off)[0]


def _u64(data, off):
    return struct.unpack_from('<Q', data, off)[0]


def parse_pe(data):
    """Parse the minimal subset of the PE headers this tool needs."""
    if data[:2] != b'MZ':
        raise SystemExit('[-] not a PE file (missing MZ signature)')

    e_lfanew = _u32(data, 0x3C)
    if data[e_lfanew:e_lfanew + 4] != b'PE\0\0':
        raise SystemExit('[-] not a PE file (missing PE signature)')

    coff = e_lfanew + 4
    num_sections = _u16(data, coff + 2)
    opt_size = _u16(data, coff + 16)

    opt = coff + 20
    magic = _u16(data, opt)
    if magic == 0x20B:      # PE32+
        entry_rva = _u32(data, opt + 16)
        image_base = _u64(data, opt + 24)
        num_dirs = _u32(data, opt + 108)
        dir_off = opt + 112
    elif magic == 0x10B:    # PE32
        entry_rva = _u32(data, opt + 16)
        image_base = _u32(data, opt + 28)
        num_dirs = _u32(data, opt + 92)
        dir_off = opt + 96
    else:
        raise SystemExit('[-] unsupported optional header magic 0x%X' % magic)

    sections = []
    sec_off = opt + opt_size
    for i in range(num_sections):
        hdr = sec_off + i * 40
        name = data[hdr:hdr + 8].rstrip(b'\0').decode('latin1', errors='ignore')
        virt_size, virt_addr, raw_size, raw_ptr = struct.unpack_from('<IIII', data, hdr + 8)
        actual_span = virt_size if virt_size > 0 else raw_size
        sections.append({
            'name': name,
            'virt_size': virt_size,
            'virt_addr': virt_addr,
            'raw_size': raw_size,
            'raw_ptr': raw_ptr,
            'span': actual_span,
        })

    # DataDirectory[0] == IMAGE_DIRECTORY_ENTRY_EXPORT
    export_rva = export_size = 0
    if num_dirs > 0:
        export_rva = _u32(data, dir_off)
        export_size = _u32(data, dir_off + 4)

    # DataDirectory[5] == IMAGE_DIRECTORY_ENTRY_BASERELOC
    reloc_rva = reloc_size = 0
    if num_dirs > 5:
        reloc_rva = _u32(data, dir_off + 5 * 8)
        reloc_size = _u32(data, dir_off + 5 * 8 + 4)

    return {
        'entry_rva': entry_rva,
        'image_base': image_base,
        'sections': sections,
        'export_rva': export_rva,
        'export_size': export_size,
        'reloc_rva': reloc_rva,
        'reloc_size': reloc_size,
    }


def rva_to_file_off(sections, rva):
    for sec in sections:
        if sec['virt_addr'] <= rva < sec['virt_addr'] + sec['span']:
            delta = rva - sec['virt_addr']
            if delta >= sec['raw_size']:
                return None   # inside the zero-filled tail of the section
            return sec['raw_ptr'] + delta
    return None


def collect_dir64_relocs(data, pe, base_rva, total_size):
    """Return flat-relative offsets of every IMAGE_REL_BASED_DIR64 fixup."""
    relocs = []
    if not pe['reloc_rva'] or not pe['reloc_size']:
        return relocs

    off = rva_to_file_off(pe['sections'], pe['reloc_rva'])
    if off is None:
        return relocs

    end = off + pe['reloc_size']
    while off + 8 <= end:
        page_rva = _u32(data, off)
        block_size = _u32(data, off + 4)
        if block_size < 8:
            break
        entry_off = off + 8
        block_end = min(off + block_size, end)
        while entry_off + 2 <= block_end:
            word = _u16(data, entry_off)
            etype = word >> 12
            if etype == DIR64:
                target = page_rva + (word & 0xFFF) - base_rva
                if 0 <= target < total_size:
                    relocs.append(target)
            elif etype != 0:
                print('[!] skipping non-DIR64 relocation type %d at RVA 0x%X'
                      % (etype, page_rva + (word & 0xFFF)))
            entry_off += 2
        off += block_size

    return relocs


def build_stub(stub_offset, orig_base, entry_offset, num_relocs,
               reloc_table_offset, orig5, pdata_info_offset=None,
               pdata_offset=0, pdata_count=0, base_rva=0,
               rsrc_info_offset=None, rsrc_offset=0, rsrc_size=0):
    """Emit the x64 self-rebase stub. Identical encoding to build_chip8.py."""
    code = bytearray()

    # 0. Preserve caller argument registers (rcx, rdx, r8, r9).
    code.extend(b'\x51')                              # push rcx
    code.extend(b'\x52')                              # push rdx
    code.extend(b'\x41\x50')                          # push r8
    code.extend(b'\x41\x51')                          # push r9

    # 1. Get RIP into RDX, then turn it into the real load address of the blob.
    code.extend(b'\xE8\x00\x00\x00\x00\x5A')          # call $+5 ; pop rdx
    pop_rdx_off = len(code) - 1
    code.extend(b'\x48\x81\xEA' + struct.pack('<I', stub_offset + pop_rdx_off))

    # 2. r8 = Delta = current_base - orig_base
    code.extend(b'\x48\xB8' + struct.pack('<Q', orig_base))   # mov rax, orig_base
    code.extend(b'\x49\x89\xD0')                              # mov r8, rdx
    code.extend(b'\x49\x29\xC0')                              # sub r8, rax

    # 3. jz skip_rebase  (nothing to do when the blob landed at its link address)
    jz_idx = len(code)
    code.extend(b'\x74\x00')

    # 4. Walk the DIR64 table: for each offset, [rdx + off] += Delta
    if num_relocs > 0:
        code.extend(b'\x4C\x8D\x8A' + struct.pack('<I', reloc_table_offset))
        code.extend(b'\x41\xBA' + struct.pack('<I', num_relocs))

        loop_start = len(code)
        code.extend(b'\x41\x8B\x01')        # mov eax, dword ptr [r9]
        code.extend(b'\x4C\x01\x04\x02')    # add qword ptr [rdx + rax], r8
        code.extend(b'\x49\x83\xC1\x04')    # add r9, 4
        code.extend(b'\x41\xFF\xCA')        # dec r10d
        loop_disp = loop_start - (len(code) + 2)
        code.extend(b'\x75' + struct.pack('b', loop_disp))

    skip_target = len(code)
    code[jz_idx + 1] = skip_target - (jz_idx + 2)

    # 4.5. If SEH exception table is present and descriptor exists, populate it:
    # rdx has the dynamic base address of the flat image (`mem`).
    if pdata_info_offset is not None and pdata_count > 0:
        # rax = rdx - base_rva (real ImageBase registered with OS)
        code.extend(b'\x48\x89\xD0')                  # mov rax, rdx
        if base_rva != 0:
            code.extend(b'\x48\x2D' + struct.pack('<I', base_rva)) # sub rax, base_rva
        # mov [rdx + pdata_info_offset + 8], rax (image_base)
        code.extend(b'\x48\x89\x82' + struct.pack('<I', pdata_info_offset + 8))

        # rax = rdx + pdata_offset (pointer to RUNTIME_FUNCTION array)
        code.extend(b'\x48\x8D\x82' + struct.pack('<I', pdata_offset)) # lea rax, [rdx + pdata_offset]
        # mov [rdx + pdata_info_offset + 16], rax (pdata_ptr)
        code.extend(b'\x48\x89\x82' + struct.pack('<I', pdata_info_offset + 16))

        # mov dword ptr [rdx + pdata_info_offset + 24], pdata_count
        code.extend(b'\xC7\x82' + struct.pack('<I', pdata_info_offset + 24) + struct.pack('<I', pdata_count))

    # 4.6. If Resource table is present and descriptor exists, populate it:
    if rsrc_info_offset is not None and rsrc_size > 0:
        # rax = rdx - base_rva (real ImageBase)
        code.extend(b'\x48\x89\xD0')                  # mov rax, rdx
        if base_rva != 0:
            code.extend(b'\x48\x2D' + struct.pack('<I', base_rva)) # sub rax, base_rva
        # mov [rdx + rsrc_info_offset + 8], rax (image_base)
        code.extend(b'\x48\x89\x82' + struct.pack('<I', rsrc_info_offset + 8))

        # rax = rdx + rsrc_offset (pointer to .rsrc section start)
        code.extend(b'\x48\x8D\x82' + struct.pack('<I', rsrc_offset)) # lea rax, [rdx + rsrc_offset]
        # mov [rdx + rsrc_info_offset + 16], rax (rsrc_ptr)
        code.extend(b'\x48\x89\x82' + struct.pack('<I', rsrc_info_offset + 16))

        # mov dword ptr [rdx + rsrc_info_offset + 24], rsrc_size
        code.extend(b'\xC7\x82' + struct.pack('<I', rsrc_info_offset + 24) + struct.pack('<I', rsrc_size))

        # mov dword ptr [rdx + rsrc_info_offset + 28], base_rva
        code.extend(b'\xC7\x82' + struct.pack('<I', rsrc_info_offset + 28) + struct.pack('<I', base_rva))

    # 5. Restore the 5 bytes we clobbered with the entry jmp.
    orig_dw, orig_b = struct.unpack('<IB', orig5)
    code.extend(b'\xC7\x02' + struct.pack('<I', orig_dw))
    code.extend(b'\xC6\x42\x04' + struct.pack('<B', orig_b))

    # 6. Compute entry point in rax, restore caller argument registers, and jmp.
    code.extend(b'\x48\x8D\x82' + struct.pack('<I', entry_offset))  # lea rax,[rdx+entry]
    code.extend(b'\x41\x59')                          # pop r9
    code.extend(b'\x41\x58')                          # pop r8
    code.extend(b'\x5A')                              # pop rdx
    code.extend(b'\x59')                              # pop rcx
    code.extend(b'\xFF\xE0')                          # jmp rax

    return bytes(code)


def crypt_payload(data, key, rva):
    size = len(data)
    state = (key ^ (rva * 0x9E3779B9) ^ (size * 0x85EBCA6B)) & 0xFFFFFFFF
    for i in range(size):
        state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
        data[i] ^= (state >> 24) & 0xFF


def encrypt_resource_leaves(flat_buf, rsrc_offset, rsrc_size, base_rva):
    """
    Walk the 3-level PE resource directory tree in flat_buf.
    Encrypt each leaf payload with an independent random key and record the key
    in IMAGE_RESOURCE_DATA_ENTRY.Reserved.
    """
    if rsrc_size < 16:
        return 0, 0

    import secrets
    count = 0
    total_bytes = 0

    def walk_dir(dir_rel_off):
        nonlocal count, total_bytes
        if dir_rel_off + 16 > rsrc_size:
            return
        abs_dir_off = rsrc_offset + dir_rel_off
        num_named = _u16(flat_buf, abs_dir_off + 12)
        num_id = _u16(flat_buf, abs_dir_off + 14)
        total_entries = num_named + num_id
        entries_rel_off = dir_rel_off + 16

        for i in range(total_entries):
            entry_rel_off = entries_rel_off + i * 8
            if entry_rel_off + 8 > rsrc_size:
                break
            abs_entry_off = rsrc_offset + entry_rel_off
            name_or_id = _u32(flat_buf, abs_entry_off)
            offset_to_data = _u32(flat_buf, abs_entry_off + 4)

            is_dir = bool(offset_to_data & 0x80000000)
            target = offset_to_data & 0x7FFFFFFF

            if is_dir:
                walk_dir(target)
            else:
                leaf_abs = rsrc_offset + target
                if leaf_abs + 16 > len(flat_buf):
                    continue
                rva = _u32(flat_buf, leaf_abs)
                size = _u32(flat_buf, leaf_abs + 4)
                if size == 0:
                    continue

                # Generate random 32-bit key with high bit set (ensures non-zero)
                key = (secrets.randbelow(0x7FFFFFFF) | 0x80000000)

                payload_offset = rva - base_rva
                if 0 <= payload_offset and payload_offset + size <= len(flat_buf):
                    chunk = bytearray(flat_buf[payload_offset : payload_offset + size])
                    crypt_payload(chunk, key, rva)
                    flat_buf[payload_offset : payload_offset + size] = chunk

                    # Store key into IMAGE_RESOURCE_DATA_ENTRY.Reserved
                    struct.pack_into('<I', flat_buf, leaf_abs + 12, key)
                    count += 1
                    total_bytes += size

    walk_dir(0)
    return count, total_bytes


def make_flat_bin(exe_path, out_bin_path):
    with open(exe_path, 'rb') as f:
        data = f.read()

    pe = parse_pe(data)
    for s in pe['sections']:
        if s['name'] in SECTION_DIAGNOSTICS:
            print(SECTION_DIAGNOSTICS[s['name']])
    packed = [s for s in pe['sections']
              if s['name'] not in SKIP_SECTIONS and s['span'] > 0]
    if not packed:
        raise SystemExit('[-] no loadable sections found in %s' % exe_path)

    # base_rva is the lowest virtual address among the packed sections -- NOT
    # the entry point. See the module docstring for why this matters.
    base_rva = min(s['virt_addr'] for s in packed)
    max_rva = max(s['virt_addr'] + s['span'] for s in packed)
    orig_base = pe['image_base'] + base_rva

    entry_offset = pe['entry_rva'] - base_rva
    if entry_offset < 0:
        raise SystemExit(
            '[-] entry point RVA 0x%X is below the packed image base 0x%X; '
            'the entry section is not part of the flat image'
            % (pe['entry_rva'], base_rva))

    print('[*] Processing PE: %s' % exe_path)
    print('  ImageBase      : 0x%X' % pe['image_base'])
    print('  Base RVA       : 0x%X  (orig_base = 0x%X)' % (base_rva, orig_base))
    print('  Entry RVA      : 0x%X  (flat offset = 0x%X)'
          % (pe['entry_rva'], entry_offset))

    total_size = max_rva - base_rva
    flat_buf = bytearray(total_size)

    for sec in packed:
        off = sec['virt_addr'] - base_rva
        copy_len = min(sec['raw_size'], sec['span'])
        raw = data[sec['raw_ptr']:sec['raw_ptr'] + copy_len]
        if raw:
            flat_buf[off:off + len(raw)] = raw
        if sec['span'] > copy_len:
            flat_buf[off + copy_len:off + sec['span']] = b'\0' * (sec['span'] - copy_len)
        print('  Section %-8s RVA=0x%-6X span=0x%-6X raw=0x%-6X -> off 0x%X'
              % (sec['name'], sec['virt_addr'], sec['span'], sec['raw_size'], off))

    print('[+] Flat image size: %d bytes (0x%X)' % (total_size, total_size))

    relocs = collect_dir64_relocs(data, pe, base_rva, total_size)
    print('[+] DIR64 relocations: %d' % len(relocs))

    pdata_sec = next((s for s in packed if s['name'] == '.pdata'), None)
    pdata_offset = 0
    pdata_count = 0
    if pdata_sec:
        pdata_offset = pdata_sec['virt_addr'] - base_rva
        pdata_count = pdata_sec['span'] // 12
        print('  [+] Exception Handling: Preserved .pdata (%d entries at offset 0x%X)'
              % (pdata_count, pdata_offset))

    # Wipe any leftover PE export directory table (which leaks .exe names and symbol names)
    if pe.get('export_size', 0) > 0:
        exp_rva = pe['export_rva']
        exp_sz = pe['export_size']
        exp_off = exp_rva - base_rva
        if 0 <= exp_off and exp_off + exp_sz <= len(flat_buf):
            print('  [+] Sanitization: Wiped PE export directory (%d bytes at offset 0x%X)'
                  % (exp_sz, exp_off))
            flat_buf[exp_off:exp_off + exp_sz] = b'\0' * exp_sz

    pdata_info_offset = None
    magic_bytes = struct.pack('<Q', 0x7A2F9B8C5E1D4A30)
    magic_idx = flat_buf.find(magic_bytes)
    if magic_idx != -1:
        pdata_info_offset = magic_idx
        if pdata_count > 0:
            print('  [+] Exception Handling: Bound MemLLVM_PDataInfo descriptor at offset 0x%X'
                  % pdata_info_offset)

    rsrc_sec = next((s for s in packed if s['name'] == '.rsrc'), None)
    rsrc_offset = 0
    rsrc_size = 0
    if rsrc_sec:
        rsrc_offset = rsrc_sec['virt_addr'] - base_rva
        rsrc_size = rsrc_sec['span']
        print('  [+] Resources: Preserved .rsrc (%d bytes at offset 0x%X)'
              % (rsrc_size, rsrc_offset))
        enc_count, enc_bytes = encrypt_resource_leaves(flat_buf, rsrc_offset, rsrc_size, base_rva)
        if enc_count > 0:
            print('  [+] Resources: Encrypted %d leaf payloads (%d bytes) with independent random keys'
                  % (enc_count, enc_bytes))

    rsrc_info_offset = None
    rsrc_magic_bytes = struct.pack('<Q', 0x5D7B2E94A1C8F036)
    rsrc_magic_idx = flat_buf.find(rsrc_magic_bytes)
    if rsrc_magic_idx != -1:
        rsrc_info_offset = rsrc_magic_idx
        if rsrc_size > 0:
            print('  [+] Resources: Bound MemLLVM_ResourceInfo descriptor at offset 0x%X'
                  % rsrc_info_offset)

    # Displace the first 5 bytes with a jmp into the stub; the stub puts them back.
    if total_size < 5:
        raise SystemExit('[-] flat image too small to host the entry stub')
    orig5 = bytes(flat_buf[:5])

    stub_offset = (len(flat_buf) + 15) & ~15
    flat_buf.extend(b'\0' * (stub_offset - len(flat_buf)))

    # Two-pass: the stub length depends on reloc_table_offset, which depends on
    # the stub length. The length is invariant to the value, so measure first.
    dummy = build_stub(stub_offset, orig_base, entry_offset, len(relocs), 0, orig5,
                       pdata_info_offset, pdata_offset, pdata_count, base_rva,
                       rsrc_info_offset, rsrc_offset, rsrc_size)
    reloc_table_offset = stub_offset + len(dummy)
    stub = build_stub(stub_offset, orig_base, entry_offset, len(relocs),
                      reloc_table_offset, orig5,
                      pdata_info_offset, pdata_offset, pdata_count, base_rva,
                      rsrc_info_offset, rsrc_offset, rsrc_size)
    assert len(stub) == len(dummy)

    reloc_bytes = struct.pack('<%dI' % len(relocs), *relocs) if relocs else b''

    flat_buf[:5] = struct.pack('<BI', 0xE9, stub_offset - 5)
    flat_buf.extend(stub)
    flat_buf.extend(reloc_bytes)

    with open(out_bin_path, 'wb') as f:
        f.write(flat_buf)

    print('[+] Stub at 0x%X, reloc table at 0x%X' % (stub_offset, reloc_table_offset))
    print('[+] Wrote %s (%d bytes, %.2f KB)'
          % (out_bin_path, len(flat_buf), len(flat_buf) / 1024.0))


def main(argv):
    if len(argv) != 3:
        print('usage: python extract_flat_bin.py <input.exe> <output.bin>')
        return 2
    in_path, out_path = argv[1], argv[2]
    if in_path.endswith('.bin') and out_path.endswith('.exe'):
        in_path, out_path = out_path, in_path
    make_flat_bin(in_path, out_path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
