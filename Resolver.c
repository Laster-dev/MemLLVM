/*
 * Resolver.c — Ultra-compact unified MemLLVM_GetApiAddress & MemLLVM_GetApiAddressByOrdinal
 * with iterative PEB walk, unified name/ordinal lookup, and forwarder resolution
 */

typedef unsigned int uint32_t;
typedef unsigned short uint16_t;
typedef unsigned char uint8_t;
typedef unsigned long long uintptr_t;

#define MAX_FORWARD_DEPTH 4

/*
 * Dynamic hash configuration parameters injected per-build by ApiResolvePass.
 * Defaults are classic ROR13 parameters for zero-friction fallback.
 */
volatile uint32_t g_memllvm_hash_seed = 0;
volatile uint32_t g_memllvm_hash_rot  = 13;
volatile uint32_t g_memllvm_hash_mul  = 1;
volatile uint32_t g_memllvm_hash_xor  = 0;
volatile uint32_t g_memllvm_hash_loadlibrarya = 0xEC0E4E8E;

static uint32_t memllvm_hash(const char *s) {
  uint32_t h = g_memllvm_hash_seed;
  uint32_t rot = g_memllvm_hash_rot & 31;
  uint32_t mul = g_memllvm_hash_mul;
  uint32_t xor_val = g_memllvm_hash_xor;
  uint8_t c;
  while ((c = (uint8_t)*s++) != 0) {
    h = (h >> rot) | (h << ((32 - rot) & 31));
    h += (c * mul) ^ xor_val;
  }
  return h;
}

static uint32_t memllvm_hash_wide_lower(const uint16_t *ws, uint32_t len) {
  uint32_t h = g_memllvm_hash_seed;
  uint32_t rot = g_memllvm_hash_rot & 31;
  uint32_t mul = g_memllvm_hash_mul;
  uint32_t xor_val = g_memllvm_hash_xor;
  for (uint32_t i = 0; i < len; ++i) {
    uint32_t c = ws[i];
    if (c >= 'A' && c <= 'Z') c += ('a' - 'A');
    h = (h >> rot) | (h << ((32 - rot) & 31));
    h += ((uint8_t)c * mul) ^ xor_val;
  }
  return h;
}

static uint8_t *memllvm_peb_head(void) {
  uint8_t *peb;
  __asm__ volatile("movq %%gs:0x60, %0" : "=r"(peb));
  if (!peb) return 0;
  uint8_t *ldr = *(uint8_t **)(peb + 0x18);
  return ldr ? (ldr + 0x10) : 0;
}

static void *memllvm_lookup(uint8_t *base, uint32_t key, int by_ord, int depth);

static void *memllvm_resolve_forwarder(const char *fwd, int depth) {
  char buf[64];
  int n = 0;
  while (fwd[n] && fwd[n] != '.' && n < 60) {
    buf[n] = fwd[n];
    n++;
  }
  if (fwd[n] != '.') return 0;
  buf[n] = '\0';

  void *(*load_lib)(const char *) =
      (void *(*)(const char *))memllvm_lookup(0, g_memllvm_hash_loadlibrarya, 0, depth + 1);
  if (!load_lib) return 0;

  uint8_t *target_base = (uint8_t *)load_lib(buf);
  if (!target_base) return 0;

  const char *target_func = fwd + n + 1;
  if (*target_func == '#') {
    uint32_t ord = 0;
    target_func++;
    while ((uint8_t)(*target_func - '0') <= 9) {
      ord = ord * 10 + (uint32_t)(*target_func++ - '0');
    }
    return memllvm_lookup(target_base, ord, 1, depth + 1);
  }

  return memllvm_lookup(target_base, memllvm_hash(target_func), 0, depth + 1);
}

static void *memllvm_lookup(uint8_t *base, uint32_t key, int by_ord, int depth) {
  if (depth > MAX_FORWARD_DEPTH || (by_ord && !key))
    return 0;

  uint8_t *head = 0;
  uint8_t *cur = 0;
  if (!base) {
    head = memllvm_peb_head();
    if (!head) return 0;
    cur = *(uint8_t **)head;
  }

  for (;;) {
    uint8_t *mod = base;
    if (!mod) {
      if (!cur || cur == head) return 0;
      mod = *(uint8_t **)(cur + 0x30);
      cur = *(uint8_t **)cur;
    }

    if (mod && *(uint16_t *)mod == 0x5A4D) {
      uint32_t pe = *(uint32_t *)(mod + 0x3C);
      if (*(uint32_t *)(mod + pe) == 0x4550) {
        uint32_t exp_rva = *(uint32_t *)(mod + pe + 0x88);
        uint32_t exp_sz  = *(uint32_t *)(mod + pe + 0x8C);
        if (exp_rva && exp_sz) {
          uint8_t *dir = mod + exp_rva;
          uint32_t *funcs = (uint32_t *)(mod + *(uint32_t *)(dir + 0x1C));
          uint32_t fn_rva = 0;

          if (by_ord) {
            uint32_t idx = key - *(uint32_t *)(dir + 0x10);
            if (idx < *(uint32_t *)(dir + 0x14))
              fn_rva = funcs[idx];
          } else {
            uint32_t num_names = *(uint32_t *)(dir + 0x18);
            uint32_t *names = (uint32_t *)(mod + *(uint32_t *)(dir + 0x20));
            uint16_t *ords  = (uint16_t *)(mod + *(uint32_t *)(dir + 0x24));
            for (uint32_t i = 0; i < num_names; ++i) {
              if (memllvm_hash((const char *)(mod + names[i])) == key) {
                fn_rva = funcs[ords[i]];
                break;
              }
            }
          }

          if (fn_rva) {
            if ((uint32_t)(fn_rva - exp_rva) >= exp_sz)
              return mod + fn_rva;
            void *p = memllvm_resolve_forwarder((const char *)(mod + fn_rva), depth);
            if (p) return p;
          }
        }
      }
    }

    if (base) return 0;
  }
}

static uint8_t *memllvm_find_module(uint32_t dll_hash) {
  uint8_t *head = memllvm_peb_head();
  if (!head) return 0;
  uint8_t *cur = *(uint8_t **)head;
  while (cur && cur != head) {
    uint8_t *b = *(uint8_t **)(cur + 0x30);
    if (dll_hash) {
      uint16_t len = *(uint16_t *)(cur + 0x58);
      uint16_t *buf = *(uint16_t **)(cur + 0x60);
      if (buf && len && memllvm_hash_wide_lower(buf, len / 2) == dll_hash)
        return b;
    }
    cur = *(uint8_t **)cur;
  }
  return 0;
}

void *MemLLVM_GetApiAddress(uint32_t api_hash) {
  return memllvm_lookup(0, api_hash, 0, 0);
}

void *MemLLVM_GetApiAddressByName(const char *name) {
  if (!name) return 0;
  return memllvm_lookup(0, memllvm_hash(name), 0, 0);
}

void *MemLLVM_GetApiAddressByOrdinal(uint32_t dll_hash, uint32_t ordinal) {
  uint8_t *base = dll_hash ? memllvm_find_module(dll_hash) : 0;
  return memllvm_lookup(base, ordinal, 1, 0);
}

void *MemLLVM_GetProcAddress(void *module_base, const char *name_or_ordinal) {
  if (!module_base || !name_or_ordinal) return 0;
  if ((uintptr_t)name_or_ordinal <= 0xFFFF)
    return memllvm_lookup((uint8_t *)module_base, (uint32_t)(uintptr_t)name_or_ordinal, 1, 0);
  return memllvm_lookup((uint8_t *)module_base, memllvm_hash(name_or_ordinal), 0, 0);
}
