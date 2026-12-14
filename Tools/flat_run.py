#!/usr/bin/env python3
"""
Minimal flat binary runner (for validation and automated testing).

Supports both:
  1. Legacy raw flat .bin images (mapped directly into RWX memory, entry at 0).
  2. MemLLVM sparse-v1 (.mbin) containers ("MLVMSP01" magic): validates header
     and copy ranges, allocates full image_memory_size, zero-fills, restores
     each range at its logical offset, and invokes base + entry_offset.

Usage: python flat_run.py <bin_or_mbin> [expected_rc]
"""

import ctypes
import struct
import sys

MEM_COMMIT_RESERVE = 0x3000
MEM_RELEASE = 0x8000
PAGE_EXECUTE_READWRITE = 0x40

SPARSE_MAGIC = b'MLVMSP01'
SPARSE_VERSION_1 = 1
SPARSE_HEADER_SIZE = 48
SPARSE_RANGE_SIZE = 24
SPARSE_MAX_FILE_SIZE = 512 * 1024 * 1024
SPARSE_MAX_MEMORY_SIZE = 512 * 1024 * 1024
SPARSE_MAX_RANGES = 65536


def parse_sparse_v1(raw: bytes):
    """Validate and parse a sparse-v1 container, returning (mem_size, entry_off, ranges)."""
    file_size = len(raw)
    if file_size < SPARSE_HEADER_SIZE:
        raise ValueError('truncated sparse-v1 header')
    if file_size > SPARSE_MAX_FILE_SIZE:
        raise ValueError('sparse-v1 file exceeds max size')

    magic, version, flags, header_size, mem_size, entry_off, range_count, table_off, stored_size = (
        struct.unpack_from('<8sHHIQQIIQ', raw, 0)
    )
    if magic != SPARSE_MAGIC:
        raise ValueError('invalid sparse magic')
    if version != SPARSE_VERSION_1:
        raise ValueError(f'unsupported sparse version: {version}')
    if flags != 0:
        raise ValueError(f'unsupported sparse flags: 0x{flags:X}')
    if header_size != SPARSE_HEADER_SIZE or table_off != SPARSE_HEADER_SIZE:
        raise ValueError('invalid sparse header/table offset')
    if mem_size == 0 or mem_size > SPARSE_MAX_MEMORY_SIZE:
        raise ValueError(f'invalid image_memory_size: {mem_size}')
    if entry_off >= mem_size:
        raise ValueError(f'entry_offset 0x{entry_off:X} out of bounds (mem_size=0x{mem_size:X})')
    if range_count > SPARSE_MAX_RANGES:
        raise ValueError(f'range_count exceeds limit: {range_count}')

    table_end = table_off + range_count * SPARSE_RANGE_SIZE
    if table_end > file_size:
        raise ValueError('truncated sparse range table')

    ranges = []
    prev_mem_end = 0
    total_len = 0
    for i in range(range_count):
        f_off, m_off, length = struct.unpack_from('<QQQ', raw, table_off + i * SPARSE_RANGE_SIZE)
        if length == 0:
            raise ValueError(f'range {i} has zero length')
        if f_off < table_end or f_off + length > file_size:
            raise ValueError(f'range {i} file slice out of bounds')
        if m_off + length > mem_size:
            raise ValueError(f'range {i} memory slice out of bounds')
        if i > 0 and m_off < prev_mem_end:
            raise ValueError(f'range {i} overlaps or is unsorted')
        prev_mem_end = m_off + length
        total_len += length
        ranges.append((f_off, m_off, length))

    if total_len != stored_size:
        raise ValueError(f'stored_payload_size mismatch: header={stored_size}, actual={total_len}')
    if table_end + total_len > file_size:
        raise ValueError('truncated sparse payload')

    return mem_size, entry_off, ranges


def main():
    if len(sys.argv) < 2:
        print('usage: python flat_run.py <bin_or_mbin> [expected_rc]')
        return 1

    expected_rc = int(sys.argv[2]) if len(sys.argv) >= 3 else None

    with open(sys.argv[1], 'rb') as f:
        raw = f.read()

    if len(raw) == 0:
        print('[-] empty payload file')
        return 1

    is_sparse = len(raw) >= 8 and raw[:8] == SPARSE_MAGIC
    if is_sparse:
        try:
            mem_size, entry_off, ranges = parse_sparse_v1(raw)
        except ValueError as e:
            print(f'[-] invalid sparse-v1 container: {e}')
            return 1
    else:
        mem_size = len(raw)
        entry_off = 0
        ranges = [(0, 0, len(raw))]

    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.VirtualAlloc.restype = ctypes.c_void_p
    k32.VirtualAlloc.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                 ctypes.c_uint32, ctypes.c_uint32]
    k32.VirtualFree.restype = ctypes.c_int
    k32.VirtualFree.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32]

    alloc_size = mem_size + 0x1000
    base = k32.VirtualAlloc(None, alloc_size, MEM_COMMIT_RESERVE, PAGE_EXECUTE_READWRITE)
    if not base:
        print('[-] VirtualAlloc failed: %d' % ctypes.get_last_error())
        return 1

    try:
        ctypes.memset(base, 0, mem_size)
        for f_off, m_off, length in ranges:
            ctypes.memmove(base + m_off, raw[f_off:f_off + length], length)

        if is_sparse:
            print('[*] sparse-v1: file=%d bytes, memory=%d bytes, ranges=%d, entry=+0x%X mapped at 0x%X'
                  % (len(raw), mem_size, len(ranges), entry_off, base))
        else:
            print('[*] image %d bytes mapped at 0x%X' % (mem_size, base))

        entry = ctypes.CFUNCTYPE(ctypes.c_int)(base + entry_off)
        rc = entry()
        print('[*] returned %d' % rc)
    finally:
        k32.VirtualFree(base, 0, MEM_RELEASE)

    if expected_rc is not None:
        return 0 if rc == expected_rc else 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
