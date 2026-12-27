#!/usr/bin/env python3
"""
Minimal flat binary runner (for validation and automated testing).

Maps a raw flat .bin image (entry at offset 0) into RWX memory and calls it.

Usage: python flat_run.py <bin> [expected_rc]
"""

import ctypes
import sys

MEM_COMMIT_RESERVE = 0x3000
MEM_RELEASE = 0x8000
PAGE_EXECUTE_READWRITE = 0x40


def main():
    if len(sys.argv) < 2:
        print('usage: python flat_run.py <bin> [expected_rc]')
        return 1

    expected_rc = int(sys.argv[2]) if len(sys.argv) >= 3 else None

    with open(sys.argv[1], 'rb') as f:
        raw = f.read()

    if len(raw) == 0:
        print('[-] empty payload file')
        return 1

    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.VirtualAlloc.restype = ctypes.c_void_p
    k32.VirtualAlloc.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                 ctypes.c_uint32, ctypes.c_uint32]
    k32.VirtualFree.restype = ctypes.c_int
    k32.VirtualFree.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32]

    alloc_size = len(raw) + 0x1000
    base = k32.VirtualAlloc(None, alloc_size, MEM_COMMIT_RESERVE, PAGE_EXECUTE_READWRITE)
    if not base:
        print('[-] VirtualAlloc failed: %d' % ctypes.get_last_error())
        return 1

    try:
        ctypes.memmove(base, raw, len(raw))
        print('[*] image %d bytes mapped at 0x%X' % (len(raw), base))
        entry = ctypes.CFUNCTYPE(ctypes.c_int)(base)
        rc = entry()
        print('[*] returned %d' % rc)
    finally:
        k32.VirtualFree(base, 0, MEM_RELEASE)

    if expected_rc is not None:
        return 0 if rc == expected_rc else 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
