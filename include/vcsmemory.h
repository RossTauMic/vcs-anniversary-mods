#pragma once
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifndef VCSMEM_PATTERN_MAX
#define VCSMEM_PATTERN_MAX 128
#endif

#define VCS_SCAN_ALL 0
#define VCS_SCAN_EXECUTABLE 1

static inline int vcs_hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline int vcs_parse_pattern(const char *sig, uint8_t *bytes, uint8_t *masks, size_t max_len)
{
    size_t n = 0;
    if (!sig) return 0;
    while (*sig) {
        while (*sig == ' ' || *sig == '\t' || *sig == '\r' || *sig == '\n') sig++;
        if (!*sig) break;
        const char *start = sig;
        while (*sig && *sig != ' ' && *sig != '\t' && *sig != '\r' && *sig != '\n') sig++;
        size_t len = (size_t)(sig - start);
        if (n >= max_len) return 0;
        if (len == 1 && (start[0] == '?' || start[0] == '*')) {
            bytes[n] = 0;
            masks[n] = 0;
        } else if (len == 2) {
            uint8_t v = 0, m = 0;
            for (int i = 0; i < 2; i++) {
                char c = start[i];
                v <<= 4;
                m <<= 4;
                if (c == '?' || c == '*') {
                    v |= 0;
                } else {
                    int h = vcs_hex_nibble(c);
                    if (h < 0) return 0;
                    v |= (uint8_t)h;
                    m |= 0x0F;
                }
            }
            bytes[n] = v;
            masks[n] = m;
        } else {
            return 0;
        }
        n++;
    }
    return (int)n;
}

static inline int vcs_memory_readable(uintptr_t addr, size_t len)
{
    if (!addr || !len) return 0;
    uintptr_t p = addr, end = addr + len;
    if (end < p) return 0;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)p, &mbi, sizeof(mbi))) return 0;
        if (mbi.State != MEM_COMMIT) return 0;
        DWORD prot = mbi.Protect & 0xFF;
        if (prot == PAGE_NOACCESS || prot == PAGE_GUARD) return 0;
        if ((mbi.Protect & PAGE_GUARD) != 0) return 0;
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (next <= p) return 0;
        p = next;
    }
    return 1;
}

static inline int vcs_read_bytes(uintptr_t addr, void *dst, size_t len)
{
    if (!dst || !len) return 0;
    if (!vcs_memory_readable(addr, len)) return 0;
    memcpy(dst, (const void *)addr, len);
    return 1;
}

static inline int vcs_write_bytes(uintptr_t addr, const void *src, size_t len)
{
    if (!addr || !src || !len) return 0;
    DWORD old_prot = 0, tmp = 0;
    if (!VirtualProtect((void *)addr, len, PAGE_EXECUTE_READWRITE, &old_prot)) return 0;
    memcpy((void *)addr, src, len);
    VirtualProtect((void *)addr, len, old_prot, &tmp);
    FlushInstructionCache(GetCurrentProcess(), (const void *)addr, len);
    return 1;
}

static inline int vcs_check_bytes(uintptr_t addr, const void *expected, size_t len)
{
    if (!addr || !expected || !len) return 0;
    if (!vcs_memory_readable(addr, len)) return 0;
    return memcmp((const void *)addr, expected, len) == 0;
}

static inline int vcs_check_pattern(uintptr_t addr, const char *sig)
{
    uint8_t bytes[VCSMEM_PATTERN_MAX], masks[VCSMEM_PATTERN_MAX];
    int len = vcs_parse_pattern(sig, bytes, masks, VCSMEM_PATTERN_MAX);
    if (len <= 0) return 0;
    if (!vcs_memory_readable(addr, (size_t)len)) return 0;
    const uint8_t *p = (const uint8_t *)addr;
    for (int i = 0; i < len; i++)
        if ((p[i] & masks[i]) != (bytes[i] & masks[i])) return 0;
    return 1;
}

static inline int vcs_check_prologue(uintptr_t addr, const void *expected, size_t len)
{
    return vcs_check_bytes(addr, expected, len);
}

static inline int vcs_check_prologue_pattern(uintptr_t addr, const char *sig)
{
    return vcs_check_pattern(addr, sig);
}

static inline int vcs_find_pattern_in_range(uintptr_t start, uintptr_t end, const char *sig, uintptr_t *out)
{
    uint8_t bytes[VCSMEM_PATTERN_MAX], masks[VCSMEM_PATTERN_MAX];
    int len = vcs_parse_pattern(sig, bytes, masks, VCSMEM_PATTERN_MAX);
    if (len <= 0 || start >= end || (uintptr_t)len > end - start) return 0;
    uintptr_t last = end - (uintptr_t)len;
    for (uintptr_t p = start; p <= last; p++) {
        if ((*(const uint8_t *)p & masks[0]) != (bytes[0] & masks[0])) continue;
        const uint8_t *q = (const uint8_t *)p;
        int i = 1;
        for (; i < len; i++)
            if ((q[i] & masks[i]) != (bytes[i] & masks[i])) break;
        if (i == len) {
            if (out) *out = p;
            return 1;
        }
        if (p == last) break;
    }
    return 0;
}

static inline size_t vcs_find_pattern_all_in_range(uintptr_t start, uintptr_t end, const char *sig,
                                                   uintptr_t *out, size_t max_out)
{
    uint8_t bytes[VCSMEM_PATTERN_MAX], masks[VCSMEM_PATTERN_MAX];
    int len = vcs_parse_pattern(sig, bytes, masks, VCSMEM_PATTERN_MAX);
    if (len <= 0 || start >= end || (uintptr_t)len > end - start) return 0;
    uintptr_t last = end - (uintptr_t)len;
    size_t count = 0;
    for (uintptr_t p = start; p <= last; p++) {
        if ((*(const uint8_t *)p & masks[0]) != (bytes[0] & masks[0])) continue;
        const uint8_t *q = (const uint8_t *)p;
        int i = 1;
        for (; i < len; i++)
            if ((q[i] & masks[i]) != (bytes[i] & masks[i])) break;
        if (i == len) {
            if (out && count < max_out) out[count] = p;
            count++;
        }
        if (p == last) break;
    }
    return count;
}

static inline int vcs_pe_valid(uintptr_t base)
{
    if (!base) return 0;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE && nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
}

static inline size_t vcs_image_size(uintptr_t base)
{
    if (!vcs_pe_valid(base)) return 0;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
    return nt->OptionalHeader.SizeOfImage;
}

static inline int vcs_scan_image_ex(uintptr_t base, const char *sig, int flags, uintptr_t *out,
                                    uintptr_t *section_start_out, size_t *section_size_out)
{
    uint8_t bytes[VCSMEM_PATTERN_MAX], masks[VCSMEM_PATTERN_MAX];
    int len = vcs_parse_pattern(sig, bytes, masks, VCSMEM_PATTERN_MAX);
    if (len <= 0 || !vcs_pe_valid(base)) return 0;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    size_t image_size = nt->OptionalHeader.SizeOfImage;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (flags & VCS_SCAN_EXECUTABLE) {
            if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        }
        uintptr_t start = base + sec[i].VirtualAddress;
        size_t size = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (!size || start < base || start >= base + image_size) continue;
        if (size > (size_t)(base + image_size - start)) size = (size_t)(base + image_size - start);
        if (vcs_find_pattern_in_range(start, start + size, sig, out)) {
            if (section_start_out) *section_start_out = start;
            if (section_size_out) *section_size_out = size;
            return 1;
        }
    }
    return 0;
}

static inline int vcs_find_pattern_image(uintptr_t base, const char *sig, uintptr_t *out)
{
    return vcs_scan_image_ex(base, sig, VCS_SCAN_EXECUTABLE, out, NULL, NULL);
}

static inline size_t vcs_find_pattern_image_all(uintptr_t base, const char *sig, uintptr_t *out, size_t max_out)
{
    uint8_t bytes[VCSMEM_PATTERN_MAX], masks[VCSMEM_PATTERN_MAX];
    int len = vcs_parse_pattern(sig, bytes, masks, VCSMEM_PATTERN_MAX);
    if (len <= 0 || !vcs_pe_valid(base)) return 0;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    size_t image_size = nt->OptionalHeader.SizeOfImage;
    size_t count = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uintptr_t start = base + sec[i].VirtualAddress;
        size_t size = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (!size || start < base || start >= base + image_size) continue;
        if (size > (size_t)(base + image_size - start)) size = (size_t)(base + image_size - start);
        if ((uintptr_t)len > size) continue;
        uintptr_t last = start + size - (uintptr_t)len;
        for (uintptr_t p = start; p <= last; p++) {
            if ((*(const uint8_t *)p & masks[0]) != (bytes[0] & masks[0])) continue;
            const uint8_t *q = (const uint8_t *)p;
            int j = 1;
            for (; j < len; j++)
                if ((q[j] & masks[j]) != (bytes[j] & masks[j])) break;
            if (j == len) {
                if (out && count < max_out) out[count] = p;
                count++;
            }
            if (p == last) break;
        }
    }
    return count;
}

static inline int vcs_find_pattern(uintptr_t base, const char *sig, uintptr_t *out)
{
    return vcs_find_pattern_image(base, sig, out);
}

static inline int32_t vcs_read_i32(uintptr_t addr)
{
    int32_t value = 0;
    vcs_read_bytes(addr, &value, sizeof(value));
    return value;
}

static inline uint64_t vcs_read_u64(uintptr_t addr)
{
    uint64_t value = 0;
    vcs_read_bytes(addr, &value, sizeof(value));
    return value;
}

static inline uintptr_t vcs_follow_jmp(uintptr_t addr)
{
    for (int depth = 0; depth < 8; depth++) {
        if (!addr || !vcs_memory_readable(addr, 5)) return 0;
        if (*(const uint8_t *)addr != 0xE9) return addr;
        uintptr_t target = (uintptr_t)((intptr_t)addr + 5 + (intptr_t)vcs_read_i32(addr + 1));
        if (!target || target == addr) return target;
        addr = target;
    }
    return addr;
}

static inline uintptr_t vcs_rip_target(uintptr_t insn_addr, size_t insn_len, int32_t disp)
{
    return (uintptr_t)((intptr_t)insn_addr + (intptr_t)insn_len + (intptr_t)disp);
}

static inline uintptr_t vcs_resolve_rip32(uintptr_t insn_addr, size_t insn_len, size_t disp_off)
{
    return vcs_rip_target(insn_addr, insn_len, vcs_read_i32(insn_addr + disp_off));
}

static inline int vcs_function_bounds(uintptr_t base, uintptr_t addr, uintptr_t *start_out, uintptr_t *end_out)
{
    if (!vcs_pe_valid(base)) return 0;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (!dir.VirtualAddress || dir.Size < sizeof(RUNTIME_FUNCTION)) return 0;
    const RUNTIME_FUNCTION *funcs = (const RUNTIME_FUNCTION *)(base + dir.VirtualAddress);
    size_t count = dir.Size / sizeof(RUNTIME_FUNCTION);
    size_t lo = 0, hi = count;
    uintptr_t rva = addr - base;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if ((uintptr_t)funcs[mid].BeginAddress <= rva) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return 0;
    const RUNTIME_FUNCTION *f = &funcs[lo - 1];
    if (rva < (uintptr_t)f->BeginAddress || rva >= (uintptr_t)f->EndAddress) return 0;
    if (start_out) *start_out = base + (uintptr_t)f->BeginAddress;
    if (end_out) *end_out = base + (uintptr_t)f->EndAddress;
    return 1;
}

static inline uintptr_t vcs_find_function_start(uintptr_t base, uintptr_t addr)
{
    uintptr_t start = 0, end = 0;
    if (!vcs_function_bounds(base, addr, &start, &end)) return 0;
    return start;
}

static inline uintptr_t vcs_find_pattern_function_start(uintptr_t base, const char *sig, uintptr_t *match_out)
{
    uintptr_t match = 0;
    if (!vcs_find_pattern_image(base, sig, &match)) return 0;
    if (match_out) *match_out = match;
    uintptr_t start = vcs_find_function_start(base, match);
    return start ? start : match;
}

static inline int vcs_iat_find_slot(uintptr_t base, const char *dll_name, const char *func_name, uintptr_t **slot_out)
{
    if (!vcs_pe_valid(base) || !dll_name || !func_name) return 0;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(base + (uintptr_t)dos->e_lfanew);
    IMAGE_DATA_DIRECTORY imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imp.VirtualAddress || !imp.Size) return 0;
    IMAGE_IMPORT_DESCRIPTOR *desc = (IMAGE_IMPORT_DESCRIPTOR *)(base + imp.VirtualAddress);
    for (; desc->Name; desc++) {
        const char *dll = (const char *)(base + desc->Name);
        if (_stricmp(dll, dll_name) != 0) continue;
        IMAGE_THUNK_DATA64 *orig = desc->OriginalFirstThunk ? (IMAGE_THUNK_DATA64 *)(base + desc->OriginalFirstThunk) : NULL;
        IMAGE_THUNK_DATA64 *iat = (IMAGE_THUNK_DATA64 *)(base + desc->FirstThunk);
        for (; iat && iat->u1.Function; orig++, iat++) {
            if (orig) {
                if (IMAGE_SNAP_BY_ORDINAL64(orig->u1.Ordinal)) continue;
                IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(base + orig->u1.AddressOfData);
                if (strcmp((const char *)ibn->Name, func_name) == 0) {
                    if (slot_out) *slot_out = (uintptr_t *)&iat->u1.Function;
                    return 1;
                }
            } else {
                if (IMAGE_SNAP_BY_ORDINAL64(iat->u1.Ordinal)) continue;
                IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(base + (iat->u1.AddressOfData & 0x7FFFFFFF));
                if (strcmp((const char *)ibn->Name, func_name) == 0) {
                    if (slot_out) *slot_out = (uintptr_t *)&iat->u1.Function;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static inline int vcs_iat_patch(uintptr_t base, const char *dll_name, const char *func_name, void *new_fn, void **old_fn)
{
    uintptr_t *slot = NULL;
    if (!vcs_iat_find_slot(base, dll_name, func_name, &slot) || !slot) return 0;
    if (!*slot || *slot == (uintptr_t)new_fn) return 0;
    DWORD old_prot = 0, tmp = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_EXECUTE_READWRITE, &old_prot)) return 0;
    if (old_fn) *old_fn = (void *)*slot;
    *slot = (uintptr_t)new_fn;
    VirtualProtect(slot, sizeof(void *), old_prot, &tmp);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void *));
    return 1;
}

static inline void *vcs_alloc_near(uintptr_t target, uintptr_t hint_base, size_t size)
{
    for (int i = 1; i < 0x800; i++) {
        uintptr_t cand = (hint_base - (uintptr_t)i * 0x100000) & ~0xffffULL;
        void *p = VirtualAlloc((void *)cand, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) {
            intptr_t rel = (intptr_t)p - (intptr_t)(target + 5);
            if (rel >= INT32_MIN && rel <= INT32_MAX) return p;
            VirtualFree(p, 0, MEM_RELEASE);
        }
        cand = (hint_base + (uintptr_t)i * 0x100000) & ~0xffffULL;
        p = VirtualAlloc((void *)cand, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) {
            intptr_t rel = (intptr_t)p - (intptr_t)(target + 5);
            if (rel >= INT32_MIN && rel <= INT32_MAX) return p;
            VirtualFree(p, 0, MEM_RELEASE);
        }
    }
    return NULL;
}

static inline int vcs_install_hook(uintptr_t image_base, uintptr_t target, const char *prologue_sig,
                                   void *hook_fn, void **orig_fn_out)
{
    uint8_t bytes[VCSMEM_PATTERN_MAX], masks[VCSMEM_PATTERN_MAX];
    int len = vcs_parse_pattern(prologue_sig, bytes, masks, VCSMEM_PATTERN_MAX);
    if (len < 5 || len > 0x50 || !hook_fn || !vcs_memory_readable(target, (size_t)len)) return 0;
    const uint8_t *tp = (const uint8_t *)target;
    for (int i = 0; i < len; i++)
        if ((tp[i] & masks[i]) != (bytes[i] & masks[i])) return 0;
    unsigned char *tramp = (unsigned char *)vcs_alloc_near(target, image_base, 0x1000);
    if (!tramp) return 0;
    memcpy(tramp, tp, (size_t)len);
    tramp[len] = 0xFF; tramp[len + 1] = 0x25;
    *(uint32_t *)(tramp + len + 2) = 0;
    *(uint64_t *)(tramp + len + 6) = (uint64_t)(target + (uintptr_t)len);
    unsigned char *relay = tramp + 0x60;
    relay[0] = 0xFF; relay[1] = 0x25;
    *(uint32_t *)(relay + 2) = 0;
    *(uint64_t *)(relay + 6) = (uint64_t)hook_fn;
    intptr_t rel = (intptr_t)relay - (intptr_t)(target + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return 0;
    }
    DWORD old_prot = 0, tmp = 0;
    if (!VirtualProtect((void *)target, (size_t)len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return 0;
    }
    unsigned char *p = (unsigned char *)target;
    p[0] = 0xE9;
    *(int32_t *)(p + 1) = (int32_t)rel;
    for (int i = 5; i < len; i++) p[i] = 0x90;
    VirtualProtect((void *)target, (size_t)len, old_prot, &tmp);
    FlushInstructionCache(GetCurrentProcess(), (const void *)target, (size_t)len);
    if (orig_fn_out) *orig_fn_out = tramp;
    return 1;
}

static inline void *vcs_make_trampoline(uintptr_t image_base, uintptr_t target, const char *prologue_sig, void *hook_fn)
{
    void *orig = NULL;
    if (!vcs_install_hook(image_base, target, prologue_sig, hook_fn, &orig)) return NULL;
    return orig;
}
