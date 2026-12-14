#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum MemllvmPackFormat {
  MEMLLVM_PACK_FORMAT_RAW = 0,
  MEMLLVM_PACK_FORMAT_SPARSE_V1 = 1
} MemllvmPackFormat;

typedef struct MemllvmPackOptions {
  MemllvmPackFormat format;
} MemllvmPackOptions;

int memllvm_pack_pe_buffer_ex(const uint8_t *pe_data, size_t pe_size,
                              const char *out_path, const char *display_name,
                              const MemllvmPackOptions *opts);

int memllvm_pack_pe_file_ex(const char *in_path, const char *out_path,
                            const MemllvmPackOptions *opts);

int memllvm_pack_pe_buffer(const uint8_t *pe_data, size_t pe_size,
                           const char *out_path, const char *display_name);

int memllvm_pack_pe_file(const char *in_path, const char *out_path);

#ifdef __cplusplus
}
#endif
