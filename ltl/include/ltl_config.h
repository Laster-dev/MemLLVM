#pragma once

// ============================================================================
// MemLLVM-LTL: Lightweight Toolset Library Configuration
// Inspired by VC-LTL architecture for zero-dependency flat machine code
// ============================================================================

#ifndef _CRT_WINDOWS_USE_VISTA_TSS
#define _CRT_WINDOWS_USE_VISTA_TSS 1
#endif

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601 // Windows 7 SP1+
#endif

#ifndef _HAS_EXCEPTIONS
#define _HAS_EXCEPTIONS 0
#endif

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif

#ifndef _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING 1
#endif

#ifndef _CRT_DISABLE_PERFCRIT_LOCKS
#define _CRT_DISABLE_PERFCRIT_LOCKS 1
#endif

// Automatically merge .rdata into .text to eliminate 4KB PE section padding
#pragma comment(linker, "/merge:.rdata=.text")

// ltl.lib / ltl_format.lib are built against the static CRT (/MT). Emit a
// clear mismatch tag when a translation unit compiles with /MD or /MDd.
#ifdef _DLL
#pragma detect_mismatch("MemLLVM_LTL", "MD_is_unsupported_use_MT")
#else
#pragma detect_mismatch("MemLLVM_LTL", "MT")
#endif

