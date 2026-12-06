#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int memllvm_pack_pe_buffer(const uint8_t *pe_data, size_t pe_size,
                           const char *out_path, const char *display_name);

int memllvm_pack_pe_file(const char *in_path, const char *out_path);

#ifdef __cplusplus
}
#endif
