#pragma once
/*
 * vcsopcode.h - locate the native handler of a SCM opcode at runtime.
 *
 * Works on the optimised Release build: ProcessOneCommand dispatches by ranges of
 * 100 opcodes ("cmp ebx, imm; jae; mov edx, ebx; call ProcessCommandsXXX"), and each
 * ProcessCommandsXXX uses a jump table "mov eax, [base_reg + rax*4 + table_rva]"
 * where base_reg holds the image base. Requires vcs_script_init() to have succeeded
 * (uses rt->process_cmd_addr).
 */
#include "vcsscripting.h"

/* Returns the address of the ProcessCommandsXXX function for an opcode, 0 if unknown. */
static inline uintptr_t vcs_opcode_range_func(uintptr_t base, uint16_t opcode, uint16_t *range_lo)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt || rt->initialized != 1 || !rt->process_cmd_addr) return 0;
    const uint8_t *p = (const uint8_t *)rt->process_cmd_addr;
    uint32_t lo = 0, upper = 0;
    for (int i = 0; i < 0x280; i++) {
        /* cmp ebx, imm8 (83 FB ib) or cmp ebx, imm32 (81 FB id) */
        if (p[i] == 0x83 && p[i + 1] == 0xFB) upper = p[i + 2];
        else if (p[i] == 0x81 && p[i + 1] == 0xFB) memcpy(&upper, p + i + 2, 4);
        /* mov edx, ebx ; call rel32 */
        if (p[i] == 0x8B && p[i + 1] == 0xD3 && p[i + 2] == 0xE8 && upper) {
            int32_t rel;
            memcpy(&rel, p + i + 3, 4);
            uintptr_t target = (uintptr_t)(p + i + 7) + (intptr_t)rel;
            if (opcode >= lo && opcode < upper) {
                if (range_lo) *range_lo = (uint16_t)lo;
                return target;
            }
            lo = upper;
        }
    }
    return 0;
}

/* Returns the address of the code that handles `opcode` (case label in the jump table). */
static inline uintptr_t vcs_opcode_handler(uintptr_t base, uint16_t opcode)
{
    uint16_t lo = 0;
    uintptr_t fn = vcs_opcode_range_func(base, opcode, &lo);
    if (!fn) return 0;
    uintptr_t fstart = 0, fend = 0;
    const uint8_t *p = (const uint8_t *)fn;
    for (int i = 0; i < 0xC0; i++) {
        /* [REX.B] 8B 84 SIB(scale=4,index=rax) disp32  -> mov eax, [base + rax*4 + table] */
        if (p[i] == 0x8B && p[i + 1] == 0x84 && (p[i + 2] & 0xF8) == 0x80) {
            uint32_t table_rva;
            memcpy(&table_rva, p + i + 3, 4);
            uintptr_t table = base + table_rva;
            if (!vcs_memory_readable(table + 4u * (opcode - lo), 4)) return 0;
            uint32_t case_rva;
            memcpy(&case_rva, (const void *)(table + 4u * (opcode - lo)), 4);
            uintptr_t h = base + case_rva;
            /* the case label must belong to the same function (or one of its chunks) */
            if (!vcs_function_bounds(base, h, &fstart, &fend)) return 0;
            return h;
        }
    }
    return 0;
}

/* For handlers that just do "CollectParameters(1); global = param": returns &global. */
static inline float *vcs_opcode_float_global(uintptr_t base, uint16_t opcode)
{
    uintptr_t h = vcs_opcode_handler(base, opcode);
    if (!h) return NULL;
    const uint8_t *p = (const uint8_t *)h;
    for (int i = 0; i < 0x40; i++) {
        /* movss [rip+disp32], xmm0 : F3 0F 11 05 disp32 */
        if (p[i] == 0xF3 && p[i + 1] == 0x0F && p[i + 2] == 0x11 && p[i + 3] == 0x05) {
            uintptr_t addr = vcs_resolve_rip32((uintptr_t)(p + i), 8, 4);
            if (!vcs_memory_readable(addr, 4)) return NULL;
            return (float *)addr;
        }
    }
    return NULL;
}
