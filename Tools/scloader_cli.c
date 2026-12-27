/* scloader_cli -- command-line equivalent of Tools/SCLoader.exe.
 *
 * SCLoader is a GUI-subsystem app: at startup none of the standard handles
 * exist, and it redirects the payload's stdout/stderr through an anonymous
 * pipe before creating the payload thread. Reproducing that from a console
 * program needs more than "run the payload and read a pipe" -- the exact
 * sequence matters, because a payload can observe any of it:
 *
 *   CreatePipe(&rd, &wr, &sa{bInheritHandle=TRUE}, 0)
 *   SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0)
 *   saved_out = GetStdHandle(STD_OUTPUT_HANDLE)      // NULL in a GUI process
 *   saved_err = GetStdHandle(STD_ERROR_HANDLE)
 *   SetStdHandle(STD_OUTPUT_HANDLE, wr)
 *   SetStdHandle(STD_ERROR_HANDLE, wr)
 *   saved_fd1 = _dup(1);  saved_fd2 = _dup(2)
 *   fd_wr = _open_osfhandle(wr, _O_TEXT)
 *   _dup2(fd_wr, 1);  _dup2(fd_wr, 2)
 *   ... and the same dance for stdin, ending in _dup2(fd_rd, 0)
 *
 * The _dup2 half matters: it rebinds the CRT file descriptors, not just the
 * PEB's standard handles. A payload that reaches stdout through the CRT
 * (__acrt_iob_func / __stdio_common_*) instead of GetStdHandle sees only that.
 *
 * Because this tool is a console program, it starts by clearing the standard
 * handles itself so the payload sees the same NULL-initialised state a GUI
 * process would, and it keeps a private handle to the console so it can still
 * report results. --keep-stdhandles skips the clearing, which is useful for
 * telling "the payload needs a console" apart from "the redirect is broken".
 */

#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "memllvm_sparse.h"

typedef void (*payload_entry_t)(void);

static HANDLE g_console = INVALID_HANDLE_VALUE;
static HANDLE g_log = INVALID_HANDLE_VALUE;
static HANDLE g_out_read = NULL;
static HANDLE g_out_write = NULL;
static HANDLE g_in_read = NULL;
static HANDLE g_in_write = NULL;
static int g_saved_fd[3] = {-1, -1, -1};
static int g_pipe_fd[3] = {-1, -1, -1};
static HANDLE g_saved_std[3] = {NULL, NULL, NULL};

/* Everything this tool prints goes through here. It cannot use stdout or
 * stderr: those are exactly what gets redirected to the payload's pipe. The
 * console handle is grabbed before the redirect, and a log file is kept as a
 * fallback for when there is no console at all (a pty, a service, CI). */
static void Out(const char *s)
{
    DWORD w = 0;
    DWORD len = (DWORD)lstrlenA(s);
    if (g_console != INVALID_HANDLE_VALUE)
        WriteFile(g_console, s, len, &w, NULL);
    if (g_log != INVALID_HANDLE_VALUE)
        WriteFile(g_log, s, len, &w, NULL);
}

static void OutFmt(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    wvsprintfA(buf, fmt, ap);
    va_end(ap);
    Out(buf);
}

typedef struct OutputCapture {
    unsigned char *data;
    size_t len;
    size_t cap;
    HANDLE hRead;
} OutputCapture;

static DWORD WINAPI OutputReaderThread(LPVOID param)
{
    OutputCapture *cap = (OutputCapture *)param;
    char chunk[8192];
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(cap->hRead, chunk, sizeof(chunk), &got, NULL) || got == 0)
            break;
        if (cap->len + got > cap->cap) {
            size_t new_cap = cap->cap ? cap->cap * 2 : 8192;
            while (new_cap < cap->len + got) new_cap *= 2;
            unsigned char *np = (unsigned char *)realloc(cap->data, new_cap);
            if (!np) break;
            cap->data = np;
            cap->cap = new_cap;
        }
        memcpy(cap->data + cap->len, chunk, got);
        cap->len += got;
    }
    return 0;
}

typedef struct LoadedPayloadInfo {
    size_t file_size;
    size_t memory_size;
    size_t entry_offset;
    int is_sparse;
    uint32_t range_count;
} LoadedPayloadInfo;

static unsigned char *LoadPayload(const char *path, LoadedPayloadInfo *info,
                                  const char **err_msg)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER fsize;
    unsigned char *file_buf = NULL;
    unsigned char *mem_buf = NULL;
    DWORD got = 0;
    if (err_msg) *err_msg = "failed to open file";
    if (info) memset(info, 0, sizeof(*info));
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    if (!GetFileSizeEx(h, &fsize) || fsize.QuadPart <= 0 ||
        (uint64_t)fsize.QuadPart > MEMLLVM_SPARSE_MAX_FILE_SIZE) {
        CloseHandle(h);
        if (err_msg) *err_msg = "invalid or oversized payload file";
        return NULL;
    }

    size_t raw_len = (size_t)fsize.QuadPart;
    file_buf = (unsigned char *)malloc(raw_len);
    if (!file_buf) {
        CloseHandle(h);
        if (err_msg) *err_msg = "out of memory reading payload file";
        return NULL;
    }
    if (!ReadFile(h, file_buf, (DWORD)raw_len, &got, NULL) || got != (DWORD)raw_len) {
        free(file_buf);
        CloseHandle(h);
        if (err_msg) *err_msg = "ReadFile failed";
        return NULL;
    }
    CloseHandle(h);

    if (memllvm_sparse_has_magic(file_buf, raw_len)) {
        MemllvmSparseHeader hdr;
        MemllvmSparseError serr = memllvm_sparse_validate(file_buf, raw_len, &hdr);
        if (serr != MEMLLVM_SPARSE_OK) {
            free(file_buf);
            if (err_msg) *err_msg = memllvm_sparse_error_str(serr);
            return NULL;
        }
        mem_buf = (unsigned char *)VirtualAlloc(NULL, (SIZE_T)hdr.image_memory_size,
                                                MEM_COMMIT | MEM_RESERVE,
                                                PAGE_EXECUTE_READWRITE);
        if (!mem_buf) {
            free(file_buf);
            if (err_msg) *err_msg = "VirtualAlloc failed";
            return NULL;
        }
        serr = memllvm_sparse_decode(file_buf, raw_len, mem_buf,
                                     (size_t)hdr.image_memory_size, NULL);
        free(file_buf);
        if (serr != MEMLLVM_SPARSE_OK) {
            VirtualFree(mem_buf, 0, MEM_RELEASE);
            if (err_msg) *err_msg = memllvm_sparse_error_str(serr);
            return NULL;
        }
        if (info) {
            info->file_size = raw_len;
            info->memory_size = (size_t)hdr.image_memory_size;
            info->entry_offset = (size_t)hdr.entry_offset;
            info->is_sparse = 1;
            info->range_count = hdr.range_count;
        }
        if (err_msg) *err_msg = NULL;
        return mem_buf;
    }

    mem_buf = (unsigned char *)VirtualAlloc(NULL, raw_len,
                                            MEM_COMMIT | MEM_RESERVE,
                                            PAGE_EXECUTE_READWRITE);
    if (!mem_buf) {
        free(file_buf);
        if (err_msg) *err_msg = "VirtualAlloc failed";
        return NULL;
    }
    memcpy(mem_buf, file_buf, raw_len);
    free(file_buf);
    if (info) {
        info->file_size = raw_len;
        info->memory_size = raw_len;
        info->entry_offset = 0;
        info->is_sparse = 0;
        info->range_count = 0;
    }
    if (err_msg) *err_msg = NULL;
    return mem_buf;
}

/* Rebind one standard stream to a pipe, the way SCLoader does it. */
static BOOL RedirectStream(DWORD std_id, int crt_fd, HANDLE pipe_handle)
{
    g_saved_std[crt_fd] = GetStdHandle(std_id);
    SetStdHandle(std_id, pipe_handle);
    g_saved_fd[crt_fd] = _dup(crt_fd);
    g_pipe_fd[crt_fd] = _open_osfhandle((intptr_t)pipe_handle, _O_TEXT);
    if (g_pipe_fd[crt_fd] == -1)
        return FALSE;
    return _dup2(g_pipe_fd[crt_fd], crt_fd) == 0;
}

static void RestoreStreams(void)
{
    int i;
    for (i = 0; i < 3; ++i) {
        if (g_saved_fd[i] != -1) {
            _dup2(g_saved_fd[i], i);
            _close(g_saved_fd[i]);
            g_saved_fd[i] = -1;
        }
    }
    SetStdHandle(STD_OUTPUT_HANDLE, g_saved_std[1]);
    SetStdHandle(STD_ERROR_HANDLE, g_saved_std[2]);
    SetStdHandle(STD_INPUT_HANDLE, g_saved_std[0]);
}

static DWORD WINAPI PayloadThread(LPVOID param)
{
    ((payload_entry_t)param)();
    return 0;
}

int main(int argc, char **argv)
{
    const char *payload_path = NULL;
    const char *stdin_file = NULL;
    DWORD timeout_ms = 30000;
    int keep_stdhandles = 0;
    int restore_early = 0;
    int close_write_early = 0;
    int direct_mode = 0;
    int has_expected_rc = 0;
    int expected_rc = 0;
    int i;
    unsigned char *img;
    LoadedPayloadInfo pinfo;
    const char *load_err = NULL;
    SECURITY_ATTRIBUTES sa;
    HANDLE hThread;
    HANDLE hOutputReader = NULL;
    OutputCapture capture;
    DWORD wait_result, exit_code = 0, total = 0;
    ULONGLONG t0, t1;

    for (i = 1; i < argc; ++i) {
        if (lstrcmpA(argv[i], "--keep-stdhandles") == 0)
            keep_stdhandles = 1;
        else if (lstrcmpA(argv[i], "--restore-early") == 0)
            restore_early = 1;
        else if (lstrcmpA(argv[i], "--close-write-early") == 0)
            close_write_early = 1;
        else if (lstrcmpA(argv[i], "--direct") == 0)
            direct_mode = 1;
        else if (lstrcmpA(argv[i], "--expect") == 0 && i + 1 < argc) {
            expected_rc = atoi(argv[++i]);
            has_expected_rc = 1;
        }
        else if (lstrcmpA(argv[i], "--timeout") == 0 && i + 1 < argc)
            timeout_ms = (DWORD)atoi(argv[++i]);
        else if (lstrcmpA(argv[i], "--stdin-file") == 0 && i + 1 < argc)
            stdin_file = argv[++i];
        else if (argv[i][0] != '-') {
            if (!payload_path) {
                payload_path = argv[i];
            } else if (direct_mode && !has_expected_rc) {
                expected_rc = atoi(argv[i]);
                has_expected_rc = 1;
            }
        }
        else {
            OutFmt("unknown option: %s\r\n", argv[i]);
            return 2;
        }
    }
    if (!payload_path) {
        Out("usage: scloader_cli <payload.bin> [--direct [expected_rc]] [--timeout ms]\r\n"
            "                    [--stdin-file path] [--keep-stdhandles]\r\n"
            "                    [--restore-early] [--close-write-early]\r\n"
            "\r\n"
            "  --direct             call payload directly in-process (like flat_run) and\r\n"
            "                       verify optional expected integer return code\r\n"
            "  --keep-stdhandles    leave the console handles in place instead of\r\n"
            "                       clearing them (a GUI host starts with none)\r\n"
            "  --restore-early      put the standard handles back right after\r\n"
            "                       CreateThread instead of after the payload exits\r\n"
            "  --close-write-early  close the pipe write end right after\r\n"
            "                       CreateThread, leaving the payload a dead handle\r\n");
        return 2;
    }

    if (direct_mode) {
        typedef int (*direct_entry_t)(void);
        int rc;
        img = LoadPayload(payload_path, &pinfo, &load_err);
        if (!img) {
            fprintf(stderr, "[-] cannot load payload %s: %s\n",
                    payload_path, load_err ? load_err : "unknown error");
            return 1;
        }
        if (pinfo.is_sparse) {
            printf("[*] sparse-v1: file=%zu bytes, memory=%zu bytes, ranges=%u, entry=+0x%zx mapped at 0x%p\n",
                   pinfo.file_size, pinfo.memory_size, pinfo.range_count,
                   pinfo.entry_offset, (void *)img);
        } else {
            printf("[*] image %zu bytes mapped at 0x%p\n", pinfo.memory_size, (void *)img);
        }
        rc = ((direct_entry_t)(void *)(img + pinfo.entry_offset))();
        printf("[*] returned %d\n", rc);
        VirtualFree(img, 0, MEM_RELEASE);
        if (has_expected_rc) {
            return (rc == expected_rc) ? 0 : 1;
        }
        return 0;
    }

    /* Keep private handles for reporting before anything is redirected. */
    g_console = CreateFileA("CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    g_log = CreateFileA("scloader_cli_out.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (!keep_stdhandles) {
        /* A GUI process has no standard handles at all; clear ours so the
         * payload starts from the same state. */
        SetStdHandle(STD_OUTPUT_HANDLE, NULL);
        SetStdHandle(STD_ERROR_HANDLE, NULL);
        SetStdHandle(STD_INPUT_HANDLE, NULL);
    }

    img = LoadPayload(payload_path, &pinfo, &load_err);
    if (!img) {
        OutFmt("[!] cannot load payload %s: %s\r\n",
               payload_path, load_err ? load_err : "unknown error");
        return 1;
    }
    OutFmt("[*] payload   : %s\r\n", payload_path);
    if (pinfo.is_sparse) {
        OutFmt("[*] format    : sparse-v1 (%u ranges)\r\n", pinfo.range_count);
        OutFmt("[*] file size : %lu bytes\r\n", (unsigned long)pinfo.file_size);
        OutFmt("[*] mem size  : %lu bytes\r\n", (unsigned long)pinfo.memory_size);
    } else {
        OutFmt("[*] size      : %lu bytes\r\n", (unsigned long)pinfo.memory_size);
    }
    OutFmt("[*] base      : %p (RWX, entry +0x%lx)\r\n",
           (void *)img, (unsigned long)pinfo.entry_offset);

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    if (!CreatePipe(&g_out_read, &g_out_write, &sa, 0)) {
        Out("[!] CreatePipe(stdout) failed\r\n");
        return 1;
    }
    SetHandleInformation(g_out_read, HANDLE_FLAG_INHERIT, 0);

    memset(&capture, 0, sizeof(capture));
    capture.hRead = g_out_read;
    hOutputReader = CreateThread(NULL, 0, OutputReaderThread, &capture, 0, NULL);
    if (!hOutputReader) {
        Out("[!] CreateThread(output reader) failed\r\n");
        return 1;
    }

    if (!CreatePipe(&g_in_read, &g_in_write, &sa, 0)) {
        Out("[!] CreatePipe(stdin) failed\r\n");
        return 1;
    }
    SetHandleInformation(g_in_read, HANDLE_FLAG_INHERIT, 0);

    if (!RedirectStream(STD_OUTPUT_HANDLE, 1, g_out_write) ||
        !RedirectStream(STD_ERROR_HANDLE, 2, g_out_write)) {
        Out("[!] redirecting stdout/stderr failed\r\n");
        return 1;
    }
    if (!RedirectStream(STD_INPUT_HANDLE, 0, g_in_read)) {
        Out("[!] redirecting stdin failed\r\n");
        return 1;
    }

    /* Optionally pre-load stdin. SCLoader leaves the pipe empty but open, so a
     * payload that reads stdin blocks forever; that is the behaviour being
     * reproduced unless --stdin-file is given. */
    if (stdin_file) {
        HANDLE hIn = CreateFileA(stdin_file, GENERIC_READ, FILE_SHARE_READ, NULL,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hIn != INVALID_HANDLE_VALUE) {
            char chunk[4096];
            DWORD got = 0;
            while (ReadFile(hIn, chunk, sizeof(chunk), &got, NULL) && got > 0) {
                DWORD wrote = 0;
                if (!WriteFile(g_in_write, chunk, got, &wrote, NULL))
                    break;
            }
            CloseHandle(hIn);
        }
        CloseHandle(g_in_write);
        g_in_write = NULL;
    }

    OutFmt("[*] std handles seen by the payload: out=%p err=%p in=%p\r\n",
           (void *)GetStdHandle(STD_OUTPUT_HANDLE),
           (void *)GetStdHandle(STD_ERROR_HANDLE),
           (void *)GetStdHandle(STD_INPUT_HANDLE));

    t0 = GetTickCount64();
    hThread = CreateThread(NULL, 0, PayloadThread, img + pinfo.entry_offset, 0, NULL);
    if (!hThread) {
        Out("[!] CreateThread failed\r\n");
        return 1;
    }

    /* Two loader-side mistakes that both look identical from the outside: the
     * payload runs to completion, exits 0, and produces no output at all.
     * Keeping them behind flags makes that failure mode reproducible. */
    if (close_write_early) {
        _close(g_pipe_fd[1]);
        g_pipe_fd[1] = -1;
        CloseHandle(g_out_write);
        g_out_write = NULL;
        Out("[!] --close-write-early: pipe write end closed before the payload ran\r\n");
    }
    if (restore_early) {
        RestoreStreams();
        Out("[!] --restore-early: standard handles restored before the payload ran\r\n");
        OutFmt("    payload now sees out=%p err=%p\r\n",
               (void *)GetStdHandle(STD_OUTPUT_HANDLE),
               (void *)GetStdHandle(STD_ERROR_HANDLE));
    }

    wait_result = WaitForSingleObject(hThread, timeout_ms);
    GetExitCodeThread(hThread, &exit_code);
    t1 = GetTickCount64();

    /* Restore CRT fds and close the write ends so the reader thread sees EOF. */
    RestoreStreams();
    if (g_pipe_fd[1] != -1) {
        _close(g_pipe_fd[1]);
        g_pipe_fd[1] = -1;
    }
    if (g_out_write) {
        CloseHandle(g_out_write);
        g_out_write = NULL;
    }
    WaitForSingleObject(hOutputReader, 5000);
    CloseHandle(hOutputReader);
    hOutputReader = NULL;

    Out("\r\n------------------------ [ PAYLOAD OUTPUT BEGIN ] ------------------------\r\n");
    if (capture.len > 0) {
        DWORD w = 0;
        if (g_console != INVALID_HANDLE_VALUE)
            WriteFile(g_console, capture.data, (DWORD)capture.len, &w, NULL);
        if (g_log != INVALID_HANDLE_VALUE)
            WriteFile(g_log, capture.data, (DWORD)capture.len, &w, NULL);
        total = (DWORD)capture.len;
    }
    Out("\r\n------------------------- [ PAYLOAD OUTPUT END ] -------------------------\r\n");
    if (capture.data) {
        free(capture.data);
        capture.data = NULL;
    }
    if (g_out_read) {
        CloseHandle(g_out_read);
        g_out_read = NULL;
    }

    OutFmt("[*] wait      : %s\r\n",
           wait_result == WAIT_TIMEOUT ? "TIMEOUT" : (wait_result == WAIT_OBJECT_0 ? "signaled" : "other"));
    OutFmt("[*] exit code : 0x%08lX (%lu)\r\n", exit_code, exit_code);
    OutFmt("[*] elapsed   : %llu ms\r\n", (unsigned long long)(t1 - t0));
    OutFmt("[*] captured  : %lu bytes\r\n", total);

    if (g_console != INVALID_HANDLE_VALUE)
        CloseHandle(g_console);
    if (g_log != INVALID_HANDLE_VALUE)
        CloseHandle(g_log);
    return wait_result == WAIT_OBJECT_0 ? 0 : 1;
}
