// ============================================================================
// MemLLVM-LTL Runtime Type Information (RTTI) Shims
// Minimal freestanding implementations for vcruntime __std_type_info_* helpers
// ============================================================================

#include "ltl_config.h"
#include <cstddef>
#include <cstdint>

extern "C" {

int strcmp(const char* s1, const char* s2);

struct __std_type_info_data {
    const char* _UndecoratedName;
    const char  _DecoratedName[1];
};

int __cdecl __std_type_info_compare(
    const __std_type_info_data* lhs,
    const __std_type_info_data* rhs) {
    if (lhs == rhs) return 0;
    if (!lhs) return -1;
    if (!rhs) return 1;
    return strcmp(lhs->_DecoratedName, rhs->_DecoratedName);
}

size_t __cdecl __std_type_info_hash(const __std_type_info_data* data) {
    if (!data) return 0;
    size_t hash = 14695981039346656037ULL;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(data->_DecoratedName);
    while (*p) {
        hash ^= *p++;
        hash *= 1099511628211ULL;
    }
    return hash;
}

const char* __cdecl __std_type_info_name(
    __std_type_info_data* data,
    void* /*root_node*/) {
    if (!data) return "";
    if (data->_UndecoratedName) return data->_UndecoratedName;
    return data->_DecoratedName;
}

} // extern "C"
