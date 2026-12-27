/*
 * Resolver.c — Ultra-compact pay-as-you-go MemLLVM dynamic API resolver
 *   - MemLLVM_FindHashAsm : minimal x64 asm PEB + ExportTable + Forwarder engine (default)
 *   - MemLLVM_LookupOrdAsm: ordinal/GetProcAddress engine in separate COMDAT (0 B if unused)
 */

typedef unsigned int uint32_t;
typedef unsigned short uint16_t;
typedef unsigned char uint8_t;
typedef unsigned long long uintptr_t;

/*
 * Dynamic hash configuration parameters injected per-build by ApiResolvePass.
 * Defaults are classic ROR13 parameters for zero-friction fallback.
 */
volatile uint32_t g_memllvm_hash_seed = 0;
volatile uint32_t g_memllvm_hash_rot  = 13;
volatile uint32_t g_memllvm_hash_mul  = 1;
volatile uint32_t g_memllvm_hash_xor  = 0;
volatile uint32_t g_memllvm_hash_loadlibrarya = 0xEC0E4E8E;

__attribute__((noinline, minsize, used))
uint32_t MemLLVM_HashAnsi(const char *s) {
  uint32_t h = g_memllvm_hash_seed;
  uint8_t rot = (uint8_t)g_memllvm_hash_rot;
  uint32_t mul = g_memllvm_hash_mul;
  uint32_t xor_val = g_memllvm_hash_xor;
  uint8_t c;
  while ((c = (uint8_t)*s++) != 0) {
    __asm__("rorl %1, %0" : "+r"(h) : "c"(rot));
    h += (c * mul) ^ xor_val;
  }
  return h;
}

__attribute__((noinline, minsize))
static uint32_t memllvm_hash_wide_lower(const uint16_t *ws, uint32_t len) {
  uint32_t h = g_memllvm_hash_seed;
  uint8_t rot = (uint8_t)g_memllvm_hash_rot;
  uint32_t mul = g_memllvm_hash_mul;
  uint32_t xor_val = g_memllvm_hash_xor;
  while (len--) {
    uint8_t c = (uint8_t)*ws++;
    if ((uint8_t)(c - 'A') <= ('Z' - 'A')) c += 32;
    __asm__("rorl %1, %0" : "+r"(h) : "c"(rot));
    h += (c * mul) ^ xor_val;
  }
  return h;
}

/*
 * MemLLVM_FindHashAsm(uint8_t *base, uint32_t hash, uint32_t loadlib_hash)
 *   rcx = base (0 = walk PEB InLoadOrderModuleList, non-zero = specific module)
 *   edx = API name hash
 *   r8d = dynamic hash of "LoadLibraryA"
 */
__attribute__((naked, noinline))
void *MemLLVM_FindHashAsm(uint8_t *base, uint32_t hash, uint32_t loadlib_hash) {
  __asm__ volatile(
    ".intel_syntax noprefix\n"
    "    push rbx\n"
    "    push rbp\n"
    "    push rsi\n"
    "    push rdi\n"
    "    push r12\n"
    "    push r13\n"
    "    push r14\n"
    "    push r15\n"
    "    sub rsp, 0x68\n"
    "    mov rbx, rcx\n"
    "    mov edi, edx\n"
    "    mov esi, r8d\n"
    "    xor r13d, r13d\n"
    "    test rbx, rbx\n"
    "    jnz .Lh_pe\n"
    "    mov rax, qword ptr gs:[0x60]\n"
    "    mov r13, [rax + 0x18]\n"
    "    add r13, 0x10\n"
    "    mov r12, [r13]\n"
    ".Lh_next:\n"
    "    cmp r12, r13\n"
    "    je .Lh_ret0\n"
    "    mov rbx, [r12 + 0x30]\n"
    "    mov r12, [r12]\n"
    "    test rbx, rbx\n"
    "    jz .Lh_next\n"
    ".Lh_pe:\n"
    "    cmp word ptr [rbx], 0x5A4D\n"
    "    jne .Lh_end\n"
    "    mov eax, [rbx + 0x3C]\n"
    "    mov ecx, [rbx + rax + 0x88]\n"
    "    test ecx, ecx\n"
    "    jz .Lh_end\n"
    "    lea rbp, [rbx + rcx]\n"
    "    mov r15d, [rbp + 0x18]\n"
    "    mov eax, [rbp + 0x20]\n"
    "    lea r14, [rbx + rax]\n"
    ".Lh_nlp:\n"
    "    dec r15d\n"
    "    js .Lh_end\n"
    "    mov ecx, [r14 + r15 * 4]\n"
    "    add rcx, rbx\n"
    "    call MemLLVM_HashAnsi\n"
    "    cmp eax, edi\n"
    "    jne .Lh_nlp\n"
    "    mov edx, [rbp + 0x24]\n"
    "    add rdx, rbx\n"
    "    movzx eax, word ptr [rdx + r15 * 2]\n"
    "    mov edx, [rbp + 0x1C]\n"
    "    add rdx, rbx\n"
    "    mov eax, [rdx + rax * 4]\n"
    "    mov ecx, [rbx + 0x3C]\n"
    "    mov r11d, [rbx + rcx + 0x8C]\n"
    "    sub rbp, rbx\n"
    "    mov ecx, eax\n"
    "    sub ecx, ebp\n"
    "    add rax, rbx\n"
    "    cmp ecx, r11d\n"
    "    jae .Lh_ret\n"
    "    mov r14, rax\n"
    "    lea rdi, [rsp + 0x20]\n"
    "    push 60\n"
    "    pop rcx\n"
    ".Lh_fcp:\n"
    "    mov al, [r14]\n"
    "    inc r14\n"
    "    cmp al, 0x2E\n"
    "    je .Lh_fdot\n"
    "    test al, al\n"
    "    jz .Lh_ret0\n"
    "    stosb\n"
    "    loop .Lh_fcp\n"
    "    jmp .Lh_ret0\n"
    ".Lh_fdot:\n"
    "    mov byte ptr [rdi], 0\n"
    "    xor ecx, ecx\n"
    "    mov edx, esi\n"
    "    mov r8d, esi\n"
    "    call MemLLVM_FindHashAsm\n"
    "    test rax, rax\n"
    "    jz .Lh_ret0\n"
    "    lea rcx, [rsp + 0x20]\n"
    "    call rax\n"
    "    test rax, rax\n"
    "    jz .Lh_ret0\n"
    "    mov rbx, rax\n"
    "    mov rcx, r14\n"
    "    call MemLLVM_HashAnsi\n"
    "    mov rcx, rbx\n"
    "    mov edx, eax\n"
    "    mov r8d, esi\n"
    "    call MemLLVM_FindHashAsm\n"
    "    jmp .Lh_ret\n"
    ".Lh_end:\n"
    "    test r13, r13\n"
    "    jnz .Lh_next\n"
    ".Lh_ret0:\n"
    "    xor eax, eax\n"
    ".Lh_ret:\n"
    "    add rsp, 0x68\n"
    "    pop r15\n"
    "    pop r14\n"
    "    pop r13\n"
    "    pop r12\n"
    "    pop rdi\n"
    "    pop rsi\n"
    "    pop rbp\n"
    "    pop rbx\n"
    "    ret\n"
    ".att_syntax prefix\n"
  );
}

__attribute__((minsize))
static void *memllvm_resolve_ordinal_forwarder(uint8_t *mod, uint32_t fn_rva) {
  const char *fwd = (const char *)(mod + fn_rva);
  char dll[64];
  int i = 0;
  while (fwd[i] && fwd[i] != '.' && i < 63) {
    dll[i] = fwd[i];
    i++;
  }
  if (fwd[i] != '.' || i == 0) return 0;
  dll[i] = 0;
  const char *fn = fwd + i + 1;
  if (!*fn) return 0;
  typedef void *(__stdcall *PFN_LoadLibraryA)(const char *);
  PFN_LoadLibraryA loadlib = (PFN_LoadLibraryA)MemLLVM_FindHashAsm(
      0, g_memllvm_hash_loadlibrarya, g_memllvm_hash_loadlibrarya);
  if (!loadlib) return 0;
  uint8_t *target = (uint8_t *)loadlib(dll);
  if (!target) return 0;
  return MemLLVM_FindHashAsm(target, MemLLVM_HashAnsi(fn), g_memllvm_hash_loadlibrarya);
}

__attribute__((noinline, minsize))
static void *memllvm_find_ordinal(uint8_t *base, uint32_t ordinal) {
  if (!ordinal) return 0;
  uint8_t *head = 0, *cur = 0;
  if (!base) {
    uint8_t *peb;
    __asm__ volatile("movq %%gs:0x60, %0" : "=r"(peb));
    head = *(uint8_t **)(peb + 0x18) + 0x10;
    cur = *(uint8_t **)head;
  }
  for (;;) {
    uint8_t *mod = base;
    if (!mod) {
      if (cur == head) return 0;
      mod = *(uint8_t **)(cur + 0x30);
      cur = *(uint8_t **)cur;
    }
    if (mod && *(uint16_t *)mod == 0x5A4D) {
      uint32_t pe = *(uint32_t *)(mod + 0x3C);
      uint32_t exp_rva = *(uint32_t *)(mod + pe + 0x88);
      uint32_t exp_sz  = *(uint32_t *)(mod + pe + 0x8C);
      if (exp_rva && exp_sz) {
        uint8_t *dir = mod + exp_rva;
        uint32_t idx = ordinal - *(uint32_t *)(dir + 0x10);
        if (idx < *(uint32_t *)(dir + 0x14)) {
          uint32_t fn_rva = ((uint32_t *)(mod + *(uint32_t *)(dir + 0x1C)))[idx];
          if (fn_rva) {
            if ((uint32_t)(fn_rva - exp_rva) >= exp_sz)
              return memllvm_resolve_ordinal_forwarder(mod, fn_rva);
            return mod + fn_rva;
          }
        }
      }
    }
    if (base) return 0;
  }
}

__attribute__((minsize))
static uint8_t *memllvm_find_module(uint32_t dll_hash) {
  uint8_t *peb;
  __asm__ volatile("movq %%gs:0x60, %0" : "=r"(peb));
  uint8_t *head = *(uint8_t **)(peb + 0x18) + 0x10;
  for (uint8_t *cur = *(uint8_t **)head; cur != head; cur = *(uint8_t **)cur) {
    uint16_t len = *(uint16_t *)(cur + 0x58);
    uint16_t *buf = *(uint16_t **)(cur + 0x60);
    if (buf && len && memllvm_hash_wide_lower(buf, len >> 1) == dll_hash)
      return *(uint8_t **)(cur + 0x30);
  }
  return 0;
}

__attribute__((minsize))
void *MemLLVM_GetApiAddress(uint32_t api_hash) {
  return MemLLVM_FindHashAsm(0, api_hash, g_memllvm_hash_loadlibrarya);
}

__attribute__((minsize))
void *MemLLVM_GetApiAddressByName(const char *name) {
  return name ? MemLLVM_FindHashAsm(0, MemLLVM_HashAnsi(name), g_memllvm_hash_loadlibrarya) : 0;
}

__attribute__((minsize))
void *MemLLVM_GetApiAddressByOrdinal(uint32_t dll_hash, uint32_t ordinal) {
  return memllvm_find_ordinal(dll_hash ? memllvm_find_module(dll_hash) : 0, ordinal);
}

__attribute__((minsize))
void *MemLLVM_GetProcAddress(void *module_base, const char *name_or_ordinal) {
  if (!module_base || !name_or_ordinal) return 0;
  if ((uintptr_t)name_or_ordinal <= 0xFFFF)
    return memllvm_find_ordinal((uint8_t *)module_base, (uint32_t)(uintptr_t)name_or_ordinal);
  return MemLLVM_FindHashAsm((uint8_t *)module_base, MemLLVM_HashAnsi(name_or_ordinal), g_memllvm_hash_loadlibrarya);
}
