#pragma once
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "vcsmemory.h"

#ifndef VCS_SCRIPT_MAX_CUSTOM_OPCODES
#define VCS_SCRIPT_MAX_CUSTOM_OPCODES 128
#endif

#define VCS_SCRIPT_SPACE_SIZE 300000u
#define VCS_SCRIPT_CONTINUE 0
#define VCS_SCRIPT_YIELD 1

#ifndef VCS_SCRIPT_START_QUEUE
#define VCS_SCRIPT_START_QUEUE 64
#endif
#ifndef VCS_SCRIPT_CALL_SLOTS
#define VCS_SCRIPT_CALL_SLOTS 32
#endif
#ifndef VCS_SCRIPT_CALL_SLOT_SIZE
#define VCS_SCRIPT_CALL_SLOT_SIZE 256
#endif
#ifndef VCS_SCRIPT_CALL_BASE
#define VCS_SCRIPT_CALL_BASE 0x47000u
#endif
#define VCS_SCRIPT_MAX_VARIABLES 16
#define VCS_SCRIPT_INTERNAL_SETUP 0x7FFE
#define VCS_SCRIPT_INTERNAL_DONE 0x7FFD

typedef struct VCSScript VCSScript;

typedef union VCSScriptVar {
    uint32_t u32;
    int32_t i32;
    float f32;
    uint16_t u16;
    int16_t i16;
    uint8_t u8;
    int8_t i8;
} VCSScriptVar;

typedef struct VCSScriptCommand {
    uint16_t opcode;
    const char *args;
} VCSScriptCommand;

typedef int (*VCSScriptOpcodeHandler)(VCSScript *script, uint16_t opcode, void *userdata);

#pragma pack(push, 8)
struct VCSScript {
    VCSScript *previous;              /* +0x00 */
    VCSScript *next;                  /* +0x08 */
    uint32_t id;                      /* +0x10 */
    uint32_t current_ip;              /* +0x14 offset into script space */
    uint32_t stack[16];               /* +0x18 */
    uint8_t local_storage[0x1A8];     /* +0x58 */
    uint32_t local_base;              /* +0x200 */
    uint32_t wake_time;               /* +0x204 */
    uint16_t sp;                      /* +0x208 */
    uint16_t logical_op;              /* +0x20A */
    uint8_t is_active;                /* +0x20C */
    uint8_t cond_result;              /* +0x20D */
    uint8_t flags_20e;                /* +0x20E */
    uint8_t flags_20f;                /* +0x20F */
    uint8_t not_flag;                 /* +0x210 */
    uint8_t flags_211;                /* +0x211 */
    uint8_t flags_212;                /* +0x212 */
    char name[8];                     /* +0x213 */
    uint8_t flags_21b;                /* +0x21B */
    uint8_t reserved_21c[4];          /* +0x21C */
};
#pragma pack(pop)

#if defined(__cplusplus)
static_assert(sizeof(VCSScript) == 0x220, "VCSScript layout mismatch");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(VCSScript) == 0x220, "VCSScript layout mismatch");
#endif

typedef int (__fastcall *VCS_ProcessOneCommandFn)(VCSScript *script);
typedef int (__fastcall *VCS_CollectParamsFn)(VCSScript *script, uint32_t *ip, int count, VCSScriptVar *out);
typedef void *(__fastcall *VCS_GetVarPtrFn)(VCSScript *script, uint32_t *ip);
typedef void (__fastcall *VCS_UpdateCompareFlagFn)(VCSScript *script, uint8_t result);
typedef VCSScript *(__fastcall *VCS_StartNewScriptFn)(uint32_t ip);

#if defined(__cplusplus)
static_assert(sizeof(VCSScriptVar) == 4, "VCSScriptVar must be 4 bytes");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(VCSScriptVar) == 4, "VCSScriptVar must be 4 bytes");
#endif

typedef struct VCSScriptOpcodeEntry {
    uint16_t opcode;
    uint16_t used;
    VCSScriptOpcodeHandler handler;
    void *userdata;
} VCSScriptOpcodeEntry;

typedef struct VCSScriptCallSlot {
    volatile LONG busy;
    int var_count;
    uint32_t vars[VCS_SCRIPT_MAX_VARIABLES];
    uint32_t *out_ptrs[VCS_SCRIPT_MAX_VARIABLES];
} VCSScriptCallSlot;

typedef struct VCSScriptRuntime {
    uintptr_t base;
    uintptr_t scm_block_addr;
    uintptr_t process_cmd_addr;
    uintptr_t collect_params_addr;
    uintptr_t get_var_ptr_addr;
    uintptr_t update_compare_addr;
    uintptr_t start_new_addr;
    VCS_ProcessOneCommandFn orig_process_cmd;
    VCS_CollectParamsFn collect_params;
    VCS_GetVarPtrFn get_var_ptr;
    VCS_UpdateCompareFlagFn update_compare;
    VCS_StartNewScriptFn start_new;
    int initialized;
    VCSScriptOpcodeEntry opcodes[VCS_SCRIPT_MAX_CUSTOM_OPCODES];
    int opcode_count;
    VCSScriptCallSlot call_slots[VCS_SCRIPT_CALL_SLOTS];
    uint32_t start_queue[VCS_SCRIPT_START_QUEUE];
    int queue_head;
    int queue_tail;
    int queue_count;
    volatile LONG queue_lock;
} VCSScriptRuntime;

static VCSScriptRuntime *g_vcs_script_rt_ptr;
static HANDLE g_vcs_script_rt_map;

static inline VCSScriptRuntime *vcs_script_rt(void)
{
    return g_vcs_script_rt_ptr;
}

static inline VCSScriptRuntime *vcs_script_rt_attach(void)
{
    if (g_vcs_script_rt_ptr) return g_vcs_script_rt_ptr;
    char name[96];
    wsprintfA(name, "Local\\VCSPluginScriptRuntime_%lu", (unsigned long)GetCurrentProcessId());
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)sizeof(VCSScriptRuntime), name);
    if (!h) return NULL;
    void *view = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(VCSScriptRuntime));
    if (!view) {
        CloseHandle(h);
        return NULL;
    }
    g_vcs_script_rt_map = h;
    g_vcs_script_rt_ptr = (VCSScriptRuntime *)view;
    return g_vcs_script_rt_ptr;
}

static inline VCSScriptOpcodeEntry *vcs_script_find_opcode(uint16_t opcode)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt) return NULL;
    for (int i = 0; i < rt->opcode_count; i++) {
        VCSScriptOpcodeEntry *e = &rt->opcodes[i];
        if (e->used && e->opcode == opcode) return e;
    }
    return NULL;
}

static inline int vcs_script_queue_push(uint32_t ip)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt || !rt->start_new || ip >= VCS_SCRIPT_SPACE_SIZE) return 0;
    while (InterlockedCompareExchange(&rt->queue_lock, 1, 0) != 0) Sleep(0);
    int ok = 0;
    if (rt->queue_count < VCS_SCRIPT_START_QUEUE) {
        rt->start_queue[rt->queue_tail] = ip;
        rt->queue_tail = (rt->queue_tail + 1) % VCS_SCRIPT_START_QUEUE;
        rt->queue_count++;
        ok = 1;
    }
    InterlockedExchange(&rt->queue_lock, 0);
    return ok;
}

static inline int vcs_script_queue_pop_all(uint32_t *out, int max_out)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt) return 0;
    while (InterlockedCompareExchange(&rt->queue_lock, 1, 0) != 0) Sleep(0);
    int n = rt->queue_count;
    if (n > max_out) n = max_out;
    for (int i = 0; i < n; i++) {
        out[i] = rt->start_queue[rt->queue_head];
        rt->queue_head = (rt->queue_head + 1) % VCS_SCRIPT_START_QUEUE;
    }
    rt->queue_count -= n;
    InterlockedExchange(&rt->queue_lock, 0);
    return n;
}

static inline int vcs_script_read_internal_slot(VCSScript *script, uint32_t *slot_out)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt) return 0;
    uint8_t *space = (uint8_t *)vcs_read_u64(rt->scm_block_addr);
    uint32_t ip = script->current_ip;
    if (!space || !vcs_memory_readable((uintptr_t)space + ip, 5)) return 0;
    if (space[ip] != 0x06 && space[ip] != 0x09) return 0;
    uint32_t slot = 0;
    memcpy(&slot, space + ip + 1, 4);
    script->current_ip = ip + 5;
    if (slot >= VCS_SCRIPT_CALL_SLOTS) return 0;
    *slot_out = slot;
    return 1;
}

static int __fastcall vcs_script_hook_process_one(VCSScript *script)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt) return -1;
    uint32_t queued[VCS_SCRIPT_START_QUEUE];
    int nq = vcs_script_queue_pop_all(queued, VCS_SCRIPT_START_QUEUE);
    if (nq > 0 && rt->start_new) {
        for (int i = nq - 1; i >= 0; i--) {
            if (queued[i] < VCS_SCRIPT_SPACE_SIZE)
                rt->start_new(queued[i]);
        }
    }
    if (!script) return rt->orig_process_cmd ? rt->orig_process_cmd(script) : -1;
    uint8_t *space = (uint8_t *)vcs_read_u64(rt->scm_block_addr);
    uint32_t ip = script->current_ip;
    if (!space || !vcs_memory_readable((uintptr_t)space + ip, 2))
        return rt->orig_process_cmd ? rt->orig_process_cmd(script) : -1;
    uint16_t raw = (uint16_t)(space[ip] | ((uint16_t)space[ip + 1] << 8));
    uint16_t opcode = raw & 0x7FFF;
    if (opcode == VCS_SCRIPT_INTERNAL_SETUP || opcode == VCS_SCRIPT_INTERNAL_DONE) {
        script->current_ip = ip + 2;
        uint32_t slot = 0;
        if (vcs_script_read_internal_slot(script, &slot)) {
            VCSScriptCallSlot *cs = &rt->call_slots[slot];
            uint32_t *locals = (uint32_t *)script->local_storage;
            if (opcode == VCS_SCRIPT_INTERNAL_SETUP) {
                for (int i = 0; i < cs->var_count && i < VCS_SCRIPT_MAX_VARIABLES; i++)
                    locals[i] = cs->vars[i];
            } else {
                for (int i = 0; i < cs->var_count && i < VCS_SCRIPT_MAX_VARIABLES; i++) {
                    if (cs->out_ptrs[i]) *cs->out_ptrs[i] = locals[i];
                    cs->out_ptrs[i] = NULL;
                }
                int result = 0;
                if (rt->orig_process_cmd)
                    result = rt->orig_process_cmd(script); /* executes TERMINATE_THIS_SCRIPT */
                InterlockedExchange(&cs->busy, 0);
                return result;
            }
        }
        return 0;
    }
    VCSScriptOpcodeEntry *entry = vcs_script_find_opcode(opcode);
    if (!entry || !entry->handler)
        return rt->orig_process_cmd ? rt->orig_process_cmd(script) : -1;
    script->current_ip = ip + 2;
    script->not_flag = (raw & 0x8000) ? 1 : 0;
    return entry->handler(script, opcode, entry->userdata);
}

/*
 * UpdateCompareFlag re-implemented in C: in the optimised (Release) build it is
 * inlined everywhere, so there is no function to call. Same logic as the game:
 * NOT flag (+0x210), AND/OR state (+0x20A: 1..8 = ANDs, 21..28 = ORs), result (+0x20D).
 */
static void __fastcall vcs_script_update_compare_impl(VCSScript *script, uint8_t result)
{
    uint8_t flag = result ? 1 : 0;
    if (script->not_flag) flag = (uint8_t)!flag;
    uint16_t *andor = &script->logical_op;
    if (*andor == 0) {
        script->cond_result = flag;
    } else if ((uint16_t)(*andor - 1) <= 7) {
        script->cond_result &= flag;
        *andor = (*andor == 1) ? 0 : (uint16_t)(*andor - 1);
    } else {
        script->cond_result |= flag;
        *andor = (*andor > 21) ? (uint16_t)(*andor - 1) : 0;
    }
}

/*
 * Signature profile for the optimised x64 Release build of gta_vcs.exe
 * (CPP_NEW\bin\win-amd64-librw_d3d9-oal\Release, PE timestamp 2026-12-14).
 * Each pattern matches exactly once in that build.
 */
static inline int vcs_script_init_release(VCSScriptRuntime *rt, uintptr_t base)
{
    /* inside ProcessOneCommand: inc word [CommandsExecuted]; mov dil,-1; mov r9d,[rcx+14h]; mov rax,[ScriptSpace] ... */
    static const char *SIG_PROCESS_BODY =
        "66 FF 05 ?? ?? ?? ?? 40 B7 FF 44 8B 49 14 48 8B 05 ?? ?? ?? ?? 41 8D 51 01 0F B6 1C 02";
    static const char *SIG_PROCESS_PROLOGUE = "48 89 5C 24 10 57 48 83 EC 20";
    static const char *SIG_COLLECT =
        "66 45 85 C0 0F 84 ?? ?? ?? ?? 48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 20 4C 89 74 24 30";
    static const char *SIG_GETVAR =
        "48 89 5C 24 10 48 89 6C 24 18 48 89 7C 24 20 41 56 48 83 EC 20 44 8B 02 4C 8B CA 48 8B 05 ?? ?? ?? ?? 4C 8B F1 45 8D 50 01";
    static const char *SIG_START =
        "48 89 5C 24 08 57 48 83 EC 20 48 8B 1D ?? ?? ?? ?? 8B F9 E8 ?? ?? ?? ?? 48 8B 53 08 48 8B 03";

    uintptr_t hit = 0;
    if (!vcs_find_pattern_image(base, SIG_PROCESS_BODY, &hit)) return 0;
    rt->scm_block_addr = vcs_resolve_rip32(hit + 0x0E, 7, 3);
    if (!rt->scm_block_addr || !vcs_memory_readable(rt->scm_block_addr, 8)) return 0;
    rt->process_cmd_addr = vcs_find_function_start(base, hit);
    if (!rt->process_cmd_addr || rt->process_cmd_addr + 0x0A != hit) return 0;

    if (!vcs_find_pattern_image(base, SIG_COLLECT, &rt->collect_params_addr)) return 0;
    if (!vcs_find_pattern_image(base, SIG_GETVAR, &rt->get_var_ptr_addr)) return 0;
    if (!vcs_find_pattern_image(base, SIG_START, &rt->start_new_addr)) return 0;
    rt->update_compare_addr = (uintptr_t)&vcs_script_update_compare_impl;

    rt->collect_params = (VCS_CollectParamsFn)rt->collect_params_addr;
    rt->get_var_ptr = (VCS_GetVarPtrFn)rt->get_var_ptr_addr;
    rt->update_compare = (VCS_UpdateCompareFlagFn)rt->update_compare_addr;
    rt->start_new = (VCS_StartNewScriptFn)rt->start_new_addr;

    void *tramp = NULL;
    if (!vcs_install_hook(base, rt->process_cmd_addr, SIG_PROCESS_PROLOGUE,
                          (void *)&vcs_script_hook_process_one, &tramp)) return 0;
    rt->orig_process_cmd = (VCS_ProcessOneCommandFn)tramp;
    return 1;
}

static inline int vcs_script_init(uintptr_t base)
{
    VCSScriptRuntime *rt = vcs_script_rt_attach();
    if (!rt) return 0;
    if (rt->initialized == 1) return 1;
    if (InterlockedCompareExchange((volatile LONG *)&rt->initialized, -1, 0) != 0) {
        while (rt->initialized == -1) Sleep(0);
        return rt->initialized == 1;
    }
    memset(rt, 0, sizeof(*rt));
    rt->initialized = -1; /* keep other plugins waiting while we resolve */
    rt->base = base;

    if (vcs_script_init_release(rt, base)) {
        rt->initialized = 1;
        return 1;
    }
    memset(rt, 0, sizeof(*rt));
    rt->initialized = -1;
    rt->base = base;

    static const char *SIG_SCM_BLOCK =
        "48 8B 85 00 01 00 00 8B 00 48 8B 0D ?? ?? ?? ?? 0F B6 04 01 88 45 04";
    static const char *SIG_PROCESS_BODY =
        "81 7D 24 F2 04 00 00 75 17 8B 55 24 48 8B 8D E0 01 00 00";
    static const char *SIG_PROCESS_PROLOGUE =
        "48 89 4C 24 08 55 57 48 81 EC E8 01 00 00 48 8D 6C 24 20";
    static const char *SIG_COLLECT_BODY =
        "0F B7 85 00 01 00 00 66 89 85 C0 00 00 00 0F B7 85 00 01 00 00 "
        "66 FF C8 66 89 85 00 01 00 00";
    static const char *SIG_GETVAR_BODY =
        "0F B6 45 04 3D E6 00 00 00 0F 8C";
    static const char *SIG_COMPARE_BODY =
        "0F B6 80 10 02 00 00 85 C0 74 2E 0F B6 85 F8 00 00 00";
    static const char *SIG_START_BODY =
        "48 8B 05 ?? ?? ?? ?? 48 89 45 08 E8 ?? ?? ?? ?? 48 8D 15 ?? ?? ?? ?? "
        "48 8B 4D 08 E8 ?? ?? ?? ?? 48 8B 45 08 8B 0D";

    uintptr_t hit = 0;
    if (!vcs_find_pattern_image(base, SIG_SCM_BLOCK, &hit)) goto fail;
    rt->scm_block_addr = vcs_resolve_rip32(hit + 9, 7, 3);
    if (!rt->scm_block_addr || !vcs_memory_readable(rt->scm_block_addr, 8)) goto fail;

    if (!vcs_find_pattern_image(base, SIG_PROCESS_BODY, &hit)) goto fail;
    rt->process_cmd_addr = vcs_find_function_start(base, hit);
    if (!rt->process_cmd_addr) rt->process_cmd_addr = hit;

    if (!vcs_find_pattern_image(base, SIG_COLLECT_BODY, &hit)) goto fail;
    rt->collect_params_addr = vcs_find_function_start(base, hit);
    if (!rt->collect_params_addr) goto fail;

    if (!vcs_find_pattern_image(base, SIG_GETVAR_BODY, &hit)) goto fail;
    rt->get_var_ptr_addr = vcs_find_function_start(base, hit);
    if (!rt->get_var_ptr_addr) goto fail;

    if (!vcs_find_pattern_image(base, SIG_COMPARE_BODY, &hit)) goto fail;
    rt->update_compare_addr = vcs_find_function_start(base, hit);
    if (!rt->update_compare_addr) goto fail;

    if (!vcs_find_pattern_image(base, SIG_START_BODY, &hit)) goto fail;
    rt->start_new_addr = vcs_find_function_start(base, hit);
    if (!rt->start_new_addr) goto fail;

    rt->collect_params = (VCS_CollectParamsFn)rt->collect_params_addr;
    rt->get_var_ptr = (VCS_GetVarPtrFn)rt->get_var_ptr_addr;
    rt->update_compare = (VCS_UpdateCompareFlagFn)rt->update_compare_addr;
    rt->start_new = (VCS_StartNewScriptFn)rt->start_new_addr;

    void *tramp = NULL;
    if (!vcs_install_hook(base, rt->process_cmd_addr, SIG_PROCESS_PROLOGUE,
                          (void *)&vcs_script_hook_process_one, &tramp)) goto fail;
    rt->orig_process_cmd = (VCS_ProcessOneCommandFn)tramp;
    rt->initialized = 1;
    return 1;
fail:
    rt->initialized = 0;
    return 0;
}

static inline int vcs_script_is_initialized(void)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    return rt && rt->initialized == 1;
}

static inline int vcs_script_register_opcode(uint16_t opcode, VCSScriptOpcodeHandler handler, void *userdata)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt) return 0;
    opcode &= 0x7FFF;
    if (opcode == VCS_SCRIPT_INTERNAL_SETUP || opcode == VCS_SCRIPT_INTERNAL_DONE) return 0;
    VCSScriptOpcodeEntry *e = vcs_script_find_opcode(opcode);
    if (e) {
        e->handler = handler;
        e->userdata = userdata;
        e->used = handler ? 1 : 0;
        return 1;
    }
    if (!handler || rt->opcode_count >= VCS_SCRIPT_MAX_CUSTOM_OPCODES) return 0;
    e = &rt->opcodes[rt->opcode_count++];
    e->opcode = opcode;
    e->used = 1;
    e->handler = handler;
    e->userdata = userdata;
    return 1;
}

static inline int vcs_script_unregister_opcode(uint16_t opcode)
{
    opcode &= 0x7FFF;
    VCSScriptOpcodeEntry *e = vcs_script_find_opcode(opcode);
    if (!e) return 0;
    e->used = 0;
    e->handler = NULL;
    e->userdata = NULL;
    return 1;
}

static inline uint8_t *vcs_script_space(void)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt || !rt->scm_block_addr) return NULL;
    return (uint8_t *)vcs_read_u64(rt->scm_block_addr);
}

static inline uint32_t vcs_script_space_size(void)
{
    return VCS_SCRIPT_SPACE_SIZE;
}

static inline const char *vcs_script_string(uint32_t offset)
{
    uint8_t *space = vcs_script_space();
    if (!space || offset >= VCS_SCRIPT_SPACE_SIZE) return NULL;
    if (!vcs_memory_readable((uintptr_t)space + offset, 1)) return NULL;
    return (const char *)(space + offset);
}

static inline int vcs_script_collect_params(VCSScript *script, int count, VCSScriptVar *out)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!script || count <= 0 || !out || !rt || !rt->collect_params) return 0;
    rt->collect_params(script, &script->current_ip, count, out);
    return 1;
}

static inline void *vcs_script_get_var_ptr(VCSScript *script)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!script || !rt || !rt->get_var_ptr) return NULL;
    return rt->get_var_ptr(script, &script->current_ip);
}

static inline int vcs_script_store_params(VCSScript *script, int count, const VCSScriptVar *in)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!script || count <= 0 || !in || !rt || !rt->get_var_ptr) return 0;
    for (int i = 0; i < count; i++) {
        void *dst = rt->get_var_ptr(script, &script->current_ip);
        if (!dst) return 0;
        memcpy(dst, &in[i], sizeof(uint32_t));
    }
    return 1;
}

static inline void vcs_script_update_compare_flag(VCSScript *script, int result)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (script && rt && rt->update_compare)
        rt->update_compare(script, result ? 1 : 0);
}

static inline int vcs_script_not_flag(const VCSScript *script)
{
    return script && script->not_flag != 0;
}

static inline VCSScript *vcs_script_start_new(uint32_t ip)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt || !rt->start_new || ip >= VCS_SCRIPT_SPACE_SIZE) return NULL;
    return rt->start_new(ip);
}

static inline int vcs_script_start_new_deferred(uint32_t ip)
{
    return vcs_script_queue_push(ip);
}

static inline uint8_t *vcs_script_put_u16(uint8_t *p, uint8_t *end, uint16_t v)
{
    if ((size_t)(end - p) < 2) return NULL;
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

static inline uint8_t *vcs_script_put_imm32(uint8_t *p, uint8_t *end, uint32_t v)
{
    if ((size_t)(end - p) < 5) return NULL;
    *p++ = 0x06;
    memcpy(p, &v, 4);
    return p + 4;
}

static inline int vcs_script_command(const VCSScriptCommand *cmd, ...)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!rt || !cmd || !cmd->args || rt->initialized != 1 || !rt->start_new)
        return 0;
    for (const char *a = cmd->args; *a; a++) {
        if (*a != 'v' && *a != 'i' && *a != 'f' && *a != 's') return 0;
    }
    int slot_id = -1;
    for (int i = 0; i < VCS_SCRIPT_CALL_SLOTS; i++) {
        if (InterlockedCompareExchange(&rt->call_slots[i].busy, 1, 0) == 0) {
            slot_id = i;
            break;
        }
    }
    if (slot_id < 0) return 0;
    VCSScriptCallSlot *cs = &rt->call_slots[slot_id];
    cs->var_count = 0;
    memset(cs->vars, 0, sizeof(cs->vars));
    memset(cs->out_ptrs, 0, sizeof(cs->out_ptrs));

    uint8_t *space = vcs_script_space();
    if (!space) { InterlockedExchange(&cs->busy, 0); return 0; }
    uint32_t ip = VCS_SCRIPT_CALL_BASE + (uint32_t)slot_id * VCS_SCRIPT_CALL_SLOT_SIZE;
    if (ip + VCS_SCRIPT_CALL_SLOT_SIZE > VCS_SCRIPT_SPACE_SIZE) {
        InterlockedExchange(&cs->busy, 0);
        return 0;
    }
    uint8_t *p = space + ip;
    uint8_t *end = p + VCS_SCRIPT_CALL_SLOT_SIZE;
    p = vcs_script_put_u16(p, end, VCS_SCRIPT_INTERNAL_SETUP);
    if (p) p = vcs_script_put_imm32(p, end, (uint32_t)slot_id);
    if (p) p = vcs_script_put_u16(p, end, (uint16_t)(cmd->opcode & 0x7FFF));

    va_list ap;
    va_start(ap, cmd);
    for (const char *a = cmd->args; p && *a; a++) {
        switch (*a) {
        case 'i': {
            int v = va_arg(ap, int);
            p = vcs_script_put_imm32(p, end, (uint32_t)v);
            break;
        }
        case 'f': {
            double d = va_arg(ap, double);
            float f = (float)d;
            uint32_t bits;
            memcpy(&bits, &f, 4);
            p = vcs_script_put_imm32(p, end, bits);
            break;
        }
        case 's': {
            const char *str = va_arg(ap, const char *);
            if (!str) str = "";
            size_t len = strlen(str);
            if ((size_t)(end - p) < len + 2) { p = NULL; break; }
            *p++ = 0x0A;
            memcpy(p, str, len);
            p += len;
            *p++ = 0;
            break;
        }
        case 'v': {
            uint32_t *ptr = va_arg(ap, uint32_t *);
            if (cs->var_count >= VCS_SCRIPT_MAX_VARIABLES || (size_t)(end - p) < 1) {
                p = NULL;
                break;
            }
            cs->out_ptrs[cs->var_count] = ptr;
            cs->vars[cs->var_count] = ptr ? *ptr : 0;
            *p++ = (uint8_t)(0x0D + cs->var_count);
            cs->var_count++;
            break;
        }
        }
    }
    va_end(ap);

    if (p) p = vcs_script_put_u16(p, end, VCS_SCRIPT_INTERNAL_DONE);
    if (p) p = vcs_script_put_imm32(p, end, (uint32_t)slot_id);
    if (p) p = vcs_script_put_u16(p, end, 0x0023); /* TERMINATE_THIS_SCRIPT */
    int ok = (p != NULL) && vcs_script_queue_push(ip);
    if (!ok) InterlockedExchange(&cs->busy, 0);
    return ok;
}

/* ---- VCS SCM command definitions (from the game binary / VCS opcode set) ---- */
/*
 * Argument signature characters:
 *   v = variable/handle operand (entity handle input or output variable slot)
 *   i = integer/bool/enum/model/label
 *   f = float
 *   s = string/GXT/zone key
 *   a = variable-length argument list
 */

#if defined(__GNUC__) || defined(__clang__)
#define VCS_SCRIPT_UNUSED __attribute__((unused))
#else
#define VCS_SCRIPT_UNUSED
#endif

static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_nop = { 0x0000, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_wait = { 0x0001, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_goto = { 0x0002, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_shake_cam = { 0x0003, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_var_int = { 0x0004, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_var_float = { 0x0005, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_var_text_label = { 0x0006, "vs" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_val_to_int_var = { 0x0007, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_val_to_float_var = { 0x0008, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sub_val_from_int_var = { 0x0009, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sub_val_from_float_var = { 0x000a, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mult_int_var_by_val = { 0x000b, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mult_float_var_by_val = { 0x000c, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_div_int_var_by_val = { 0x000d, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_div_float_var_by_val = { 0x000e, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_greater_than_number = { 0x000f, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_number_greater_than_int_var = { 0x0010, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_greater_than_int_var = { 0x0011, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_float_var_greater_than_number = { 0x0012, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_number_greater_than_float_var = { 0x0013, "fv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_float_var_greater_than_float_var = { 0x0014, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_greater_or_equal_to_number = { 0x0015, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_number_greater_or_equal_to_int_var = { 0x0016, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_greater_or_equal_to_int_var = { 0x0017, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_float_var_greater_or_equal_to_number = { 0x0018, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_number_greater_or_equal_to_float_var = { 0x0019, "fv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_float_var_greater_or_equal_to_float_var = { 0x001a, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_equal_to_number = { 0x001b, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_equal_to_int_var = { 0x001c, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_float_var_equal_to_number = { 0x001d, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_float_var_equal_to_float_var = { 0x001e, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_var_text_label_equal_to_text_label = { 0x001f, "vs" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_var_text_label_equal_to_var_text_label = { 0x0020, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_goto_if_true = { 0x0021, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_goto_if_false = { 0x0022, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_terminate_this_script = { 0x0023, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_new_script = { 0x0024, "ia" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_gosub = { 0x0025, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_return = { 0x0026, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_line = { 0x0027, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_player = { 0x0028, "ifffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_int_var_to_int_var = { 0x0029, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_float_var_to_float_var = { 0x002a, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sub_int_var_from_int_var = { 0x002b, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sub_float_var_from_float_var = { 0x002c, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mult_int_var_by_int_var = { 0x002d, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mult_float_var_by_float_var = { 0x002e, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_div_int_var_by_int_var = { 0x002f, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_div_float_var_by_float_var = { 0x0030, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_timed_val_to_float_var = { 0x0031, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_timed_float_var_to_float_var = { 0x0032, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sub_timed_val_from_float_var = { 0x0033, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sub_timed_float_var_from_float_var = { 0x0034, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_var_int_to_var_int = { 0x0035, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_var_float_to_var_float = { 0x0036, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_var_text_label_to_var_text_label = { 0x0037, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_cset_var_int_to_var_float = { 0x0038, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_cset_var_float_to_var_int = { 0x0039, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_abs_int = { 0x003a, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_abs_float = { 0x003b, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_generate_random_float = { 0x003c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_generate_random_int = { 0x003d, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_char = { 0x003e, "iifffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_delete_char = { 0x003f, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_char_wander_dir = { 0x0040, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_char_follow_path = { 0x0041, "vfffii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_char_set_idle = { 0x0042, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_coordinates = { 0x0043, "vvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_coordinates = { 0x0044, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_still_alive = { 0x0045, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_area_2d = { 0x0046, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_area_3d = { 0x0047, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_car = { 0x0048, "ifffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_delete_car = { 0x0049, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_car_goto_coordinates = { 0x004a, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_car_wander_randomly = { 0x004b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_car_set_idle = { 0x004c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_coordinates = { 0x004d, "vvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_coordinates = { 0x004e, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_still_alive = { 0x004f, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_cruise_speed = { 0x0050, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_driving_style = { 0x0051, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_mission = { 0x0052, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_in_area_2d = { 0x0053, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_in_area_3d = { 0x0054, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_big = { 0x0055, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print = { 0x0056, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_now = { 0x0057, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_soon = { 0x0058, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_prints = { 0x0059, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_time_of_day = { 0x005a, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_time_of_day = { 0x005b, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_minutes_to_time_of_day = { 0x005c, "iiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_point_on_screen = { 0x005d, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_return_true = { 0x005e, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_return_false = { 0x005f, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_if = { 0x0078, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_launch_mission = { 0x0079, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mission_has_finished = { 0x007a, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_car_char_is_in = { 0x007b, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_car = { 0x007c, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_model = { 0x007d, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_any_car = { 0x007e, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_button_pressed = { 0x007f, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_2d = { 0x0080, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_2d = { 0x0081, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_2d = { 0x0082, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_char_any_means_2d = { 0x0083, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_char_on_foot_2d = { 0x0084, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_char_in_car_2d = { 0x0085, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_char_2d = { 0x0086, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_char_2d = { 0x0087, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_char_2d = { 0x0088, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_3d = { 0x0089, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_3d = { 0x008a, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_3d = { 0x008b, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_char_any_means_3d = { 0x008c, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_char_on_foot_3d = { 0x008d, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_char_in_car_3d = { 0x008e, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_char_3d = { 0x008f, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_char_3d = { 0x0090, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_char_3d = { 0x0091, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_object = { 0x0092, "ifffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_delete_object = { 0x0093, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_score = { 0x0094, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_score_greater = { 0x0095, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_score = { 0x0096, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_give_remote_controlled_car_to_player = { 0x0097, "vffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_alter_wanted_level = { 0x0098, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_alter_wanted_level_no_drop = { 0x0099, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_wanted_level_greater = { 0x009a, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_wanted_level = { 0x009b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_deatharrest_state = { 0x009c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_deatharrest_been_executed = { 0x009d, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_ammo_to_char = { 0x009e, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_dead = { 0x009f, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_dead = { 0x00a0, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_threat_search = { 0x00a1, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_no_obj = { 0x00a2, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_objective_passed = { 0x00a3, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_char_inside_car = { 0x00a4, "viiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_player_been_arrested = { 0x00a5, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_model = { 0x00a6, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_give_car_alarm = { 0x00a7, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_crushed = { 0x00a8, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_car_generator = { 0x00a9, "ffffiiiiiiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_car_generator = { 0x00aa, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_onscreen_timer = { 0x00ab, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_onscreen_timer = { 0x00ac, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_onscreen_counter = { 0x00ad, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_onscreen_counter = { 0x00ae, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_zone_car_info = { 0x00af, "siiiiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_zone = { 0x00b0, "vs" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_density = { 0x00b1, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_ped_density = { 0x00b2, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_point_camera_at_player = { 0x00b3, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_point_camera_at_car = { 0x00b4, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_point_camera_at_char = { 0x00b5, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_restore_camera = { 0x00b6, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_zone_ped_info = { 0x00b7, "siiiiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_time_scale = { 0x00b8, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_fixed_camera_position = { 0x00b9, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_point_camera_at_point = { 0x00ba, "fffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_blip = { 0x00bb, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_blip_colour = { 0x00bc, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_dim_blip = { 0x00bd, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_blip_for_coord_old = { 0x00be, "fffiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_blip_scale = { 0x00bf, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_blip_for_car = { 0x00c0, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_blip_for_char = { 0x00c1, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_blip_for_object = { 0x00c2, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_blip_for_coord = { 0x00c3, "fffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_blip_display = { 0x00c4, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_sprite_blip_for_contact_point = { 0x00c5, "fffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_sprite_blip_for_coord = { 0x00c6, "fffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_short_range_sprite_blip_for_coord = { 0x00c7, "fffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_fading_colour = { 0x00c8, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_do_fade = { 0x00c9, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_fading_status = { 0x00ca, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_hospital_restart = { 0x00cb, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_police_restart = { 0x00cc, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_override_next_restart = { 0x00cd, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_heading = { 0x00ce, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_heading = { 0x00cf, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_heading = { 0x00d0, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_heading = { 0x00d1, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_object_heading = { 0x00d2, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_heading = { 0x00d3, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_touching_object = { 0x00d4, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_ammo = { 0x00d5, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_declare_mission_flag = { 0x00d6, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_health_greater = { 0x00d7, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_health_greater = { 0x00d8, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_one_off_sound = { 0x00d9, "fffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_continuous_sound = { 0x00da, "fffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_sound = { 0x00db, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_stuck_on_roof = { 0x00dc, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_upsidedown_car_check = { 0x00dd, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_upsidedown_car_check = { 0x00de, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_wait_on_foot = { 0x00df, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_flee_on_foot_till_safe = { 0x00e0, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_guard_spot = { 0x00e1, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_guard_area = { 0x00e2, "vffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_wait_in_car = { 0x00e3, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_kill_char_on_foot = { 0x00e4, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_kill_char_any_means = { 0x00e5, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_flee_char_on_foot_always = { 0x00e6, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_goto_char_on_foot = { 0x00e7, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_leave_car = { 0x00e8, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_enter_car_as_passenger = { 0x00e9, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_enter_car_as_driver = { 0x00ea, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_destroy_object = { 0x00eb, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_destroy_car = { 0x00ec, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_goto_area_on_foot = { 0x00ed, "vffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_goto_coord_on_foot = { 0x00ee, "vff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_follow_char_in_formation = { 0x00ef, "vvi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_steal_any_car = { 0x00f0, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_leave_any_car = { 0x00f1, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_flee_car = { 0x00f2, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_walk_to_char = { 0x00f3, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_aim_gun_at_char = { 0x00f4, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_sprint_to_coord = { 0x00f5, "vff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_area_on_foot_2d = { 0x00f6, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_area_in_car_2d = { 0x00f7, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stopped_in_area_2d = { 0x00f8, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stopped_in_area_on_foot_2d = { 0x00f9, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stopped_in_area_in_car_2d = { 0x00fa, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_area_on_foot_3d = { 0x00fb, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_area_in_car_3d = { 0x00fc, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stopped_in_area_3d = { 0x00fd, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stopped_in_area_on_foot_3d = { 0x00fe, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stopped_in_area_in_car_3d = { 0x00ff, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_stopped_in_area_2d = { 0x0100, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_stopped_in_area_3d = { 0x0101, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_car_2d = { 0x0102, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_car_2d = { 0x0103, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_car_3d = { 0x0104, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_stopped_car_3d = { 0x0105, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_give_weapon_to_char = { 0x0106, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_control = { 0x0107, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_force_weather = { 0x0108, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_force_weather_now = { 0x0109, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_release_weather = { 0x010a, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_current_char_weapon = { 0x010b, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_object_coordinates = { 0x010c, "vvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_coordinates = { 0x010d, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_game_timer = { 0x010e, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_turn_char_to_face_coord = { 0x010f, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_wanted_level = { 0x0110, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_stopped = { 0x0111, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mark_char_as_no_longer_needed = { 0x0112, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mark_car_as_no_longer_needed = { 0x0113, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mark_object_as_no_longer_needed = { 0x0114, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_dont_remove_char = { 0x0115, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_dont_remove_car = { 0x0116, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_dont_remove_object = { 0x0117, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_char_as_passenger = { 0x0118, "viiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_as_leader = { 0x0119, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_leave_group = { 0x011a, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_follow_route = { 0x011b, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_route_point = { 0x011c, "ifff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_number_big = { 0x011d, "siii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_number = { 0x011e, "siii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_number_now = { 0x011f, "siii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_number_soon = { 0x0120, "siii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_roads_on = { 0x0121, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_roads_off = { 0x0122, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_passengers = { 0x0123, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_maximum_number_of_passengers = { 0x0124, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_density_multiplier = { 0x0125, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_heavy = { 0x0126, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_threat_search = { 0x0127, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_max_wanted_level = { 0x0128, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_in_air_proper = { 0x012c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_upsidedown = { 0x012d, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_police_ignore_player = { 0x012e, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_kill_frenzy = { 0x012f, "siiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_read_kill_frenzy_status = { 0x0130, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sqrt = { 0x0131, "fv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_car_2d = { 0x0132, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_car_2d = { 0x0133, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_car_2d = { 0x0134, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_car_3d = { 0x0135, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_car_3d = { 0x0136, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_car_3d = { 0x0137, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_generate_random_float_in_range = { 0x0138, "ffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_generate_random_int_in_range = { 0x0139, "iiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_lock_car_doors = { 0x013a, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_explode_car = { 0x013b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_explosion = { 0x013c, "fffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_upright = { 0x013d, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_turn_char_to_face_char = { 0x013e, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_pickup = { 0x013f, "iifffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_pickup_been_collected = { 0x0140, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_pickup = { 0x0141, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_taxi_lights = { 0x0142, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_big_q = { 0x0143, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_number_big_q = { 0x0144, "siii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_garage = { 0x0145, "ffffffffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_target_car_for_mission_garage = { 0x0146, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_in_mission_garage = { 0x0147, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_free_bombs = { 0x0148, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_armed_with_any_bomb = { 0x0149, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_apply_brakes_to_players_car = { 0x014a, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_health = { 0x014b, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_health = { 0x014c, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_health = { 0x014d, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_health = { 0x014e, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_armed_with_bomb = { 0x014f, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_car_colour = { 0x0150, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_ped_roads_on = { 0x0151, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_ped_roads_off = { 0x0152, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_char_look_at_char_always = { 0x0153, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_stop_char_looking = { 0x0154, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_gang_ped_models = { 0x0155, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_gang_car_model = { 0x0156, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_gang_weapons = { 0x0157, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_run_to_coord = { 0x0158, "vff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_special_character = { 0x0159, "is" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_special_character_loaded = { 0x015a, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_in_remote_mode = { 0x015b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_arm_car_with_bomb = { 0x015c, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_personality = { 0x015d, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_cutscene_offset = { 0x015e, "fff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_anim_group_for_char = { 0x015f, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_request_model = { 0x0160, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_model_loaded = { 0x0161, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mark_model_as_no_longer_needed = { 0x0162, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_grab_phone = { 0x0163, "ffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_turn_phone_off = { 0x0164, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_draw_corona = { 0x0165, "ffffiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_weather = { 0x0166, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_restore_weather = { 0x0167, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_clock = { 0x0168, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_restore_clock = { 0x0169, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_restart_critical_mission = { 0x016a, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_016b = { 0x016b, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_016c = { 0x016c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_016d = { 0x016d, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_016e = { 0x016e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_016f = { 0x016f, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0170 = { 0x0170, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0171 = { 0x0171, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0172 = { 0x0172, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0173 = { 0x0173, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0174 = { 0x0174, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0175 = { 0x0175, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0176 = { 0x0176, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0177 = { 0x0177, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0178 = { 0x0178, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0179 = { 0x0179, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_017a = { 0x017a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_017b = { 0x017b, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_017c = { 0x017c, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_017d = { 0x017d, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_017e = { 0x017e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_017f = { 0x017f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0180 = { 0x0180, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0181 = { 0x0181, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0182 = { 0x0182, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0183 = { 0x0183, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0184 = { 0x0184, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0185 = { 0x0185, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0186 = { 0x0186, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0187 = { 0x0187, "iiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0188 = { 0x0188, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0189 = { 0x0189, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_018a = { 0x018a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_018b = { 0x018b, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_018c = { 0x018c, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_018d = { 0x018d, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_018e = { 0x018e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_018f = { 0x018f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_heed_threats = { 0x01a4, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_controller_mode = { 0x01a5, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_can_respray_car = { 0x01a6, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_unload_special_character = { 0x01a7, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_reset_num_of_models_killed_by_player = { 0x01a8, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_num_of_models_killed_by_player = { 0x01a9, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_object_no_offset = { 0x01aa, "ifffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_boat = { 0x01ab, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stopped = { 0x01ac, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_message_wait = { 0x01ad, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_widescreen = { 0x01ae, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_only_damaged_by_player = { 0x01af, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_only_damaged_by_player = { 0x01b0, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_proofs = { 0x01b1, "viiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_proofs = { 0x01b2, "viiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_in_water = { 0x01b3, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_closest_char_node = { 0x01b4, "fffvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_closest_car_node = { 0x01b5, "fffvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_car_goto_coordinates_accurate = { 0x01b6, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_on_screen = { 0x01b7, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_on_screen = { 0x01b8, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_object_on_screen = { 0x01b9, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_gosub_file = { 0x01ba, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_ground_z_for_3d_coord = { 0x01bb, "fffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_script_fire = { 0x01bc, "fffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_script_fire_extinguished = { 0x01bd, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_script_fire = { 0x01be, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_boat_goto_coords = { 0x01bf, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_boat_stop = { 0x01c0, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_shooting_in_area = { 0x01c1, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_current_char_weapon = { 0x01c2, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_boat_cruise_speed = { 0x01c3, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_char_in_area = { 0x01c4, "ffffiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_char_in_zone = { 0x01c5, "siiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_shooting = { 0x01c6, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_shooting = { 0x01c7, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_money_pickup = { 0x01c8, "fffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_accuracy = { 0x01c9, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_speed = { 0x01ca, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_cutscene = { 0x01cb, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_cutscene = { 0x01cc, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_cutscene_finished = { 0x01cd, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_cutscene = { 0x01ce, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_restore_camera_jumpcut = { 0x01cf, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_model = { 0x01d0, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_special_model = { 0x01d1, "is" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sin = { 0x01d2, "fv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_cos = { 0x01d3, "fv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_forward_x = { 0x01d4, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_forward_y = { 0x01d5, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_garage_type = { 0x01d6, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_activate_crusher_crane = { 0x01d7, "ffffffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_2_numbers = { 0x01d8, "siiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_2_numbers_now = { 0x01d9, "siiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_2_numbers_soon = { 0x01da, "siiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_3_numbers = { 0x01db, "siiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_3_numbers_now = { 0x01dc, "siiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_4_numbers = { 0x01dd, "siiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_6_numbers = { 0x01de, "siiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_player_made_progress = { 0x01df, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_progress_total = { 0x01e0, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_jump_distance = { 0x01e1, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_jump_height = { 0x01e2, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_jump_flips = { 0x01e3, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_jump_spins = { 0x01e4, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_jump_stunt = { 0x01e5, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_unique_jump_found = { 0x01e6, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_unique_jumps_total = { 0x01e7, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_passenger_dropped_off_taxi = { 0x01e8, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_money_made_taxi = { 0x01e9, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_mission_given = { 0x01ea, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_mission_passed = { 0x01eb, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_running = { 0x01ec, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_all_script_fires = { 0x01ed, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_been_damaged_by_weapon = { 0x01ee, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_car_been_damaged_by_weapon = { 0x01ef, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_chars_group = { 0x01f0, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_explode_char_head = { 0x01f1, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_anchor_boat = { 0x01f2, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_zone_group = { 0x01f3, "sii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_car_fire = { 0x01f4, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_char_fire = { 0x01f5, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_car_of_type_in_area = { 0x01f6, "ffffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_respray_happened = { 0x01f7, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_camera_zoom = { 0x01f8, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_pickup_with_ammo = { 0x01f9, "iiifffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_ram_car = { 0x01fa, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_never_gets_tired = { 0x01fb, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_fast_reload = { 0x01fc, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_bleeding = { 0x01fd, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_big_wheels = { 0x01fe, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_free_resprays = { 0x01ff, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_visible = { 0x0200, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_visible = { 0x0201, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_area_occupied = { 0x0202, "ffffffiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_text = { 0x0203, "ffs" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_scale = { 0x0204, "ff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_colour = { 0x0205, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_justify = { 0x0206, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_centre = { 0x0207, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_wrapx = { 0x0208, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_background = { 0x0209, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_proportional = { 0x020a, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_rotate_object = { 0x020b, "vffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_slide_object = { 0x020c, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_char_elegantly = { 0x020d, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_stay_in_same_place = { 0x020e, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_undress_char = { 0x020f, "vs" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_explosion_in_area = { 0x0210, "iffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_place_object_relative_to_car = { 0x0211, "vvfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_make_object_targettable = { 0x0212, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_armour_to_char = { 0x0213, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_open_garage = { 0x0214, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_close_garage = { 0x0215, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_warp_char_from_car_to_coord = { 0x0216, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_visibility_of_closest_object_of_type = { 0x0217, "ffffii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_spotted_char = { 0x0218, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_hail_taxi = { 0x0219, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_object_been_damaged = { 0x021a, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_kill_frenzy_headshot = { 0x021b, "siiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_warp_char_into_car = { 0x021c, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_car_radio = { 0x021d, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_2_numbers_big = { 0x021e, "siiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_3_numbers_big = { 0x021f, "siiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_wait_state = { 0x0220, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_camera_behind_player = { 0x0221, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_random_char = { 0x0222, "fffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_sniper_bullet_in_area = { 0x0223, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_velocity = { 0x0224, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_collision = { 0x0225, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_string_in_string_now = { 0x0226, "ssii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_point_obscured_by_a_mission_entity = { 0x0227, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_all_models_now = { 0x0228, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_to_object_velocity = { 0x0229, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_dynamic = { 0x022a, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_play_mission_passed_tune = { 0x022b, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_area = { 0x022c, "ffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_freeze_onscreen_timer = { 0x022d, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_car_siren = { 0x022e, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_ped_roads_off_angled = { 0x022f, "fffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_watertight = { 0x0230, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_moving_particle_effect = { 0x0231, "vfffffffiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_cant_be_dragged_out = { 0x0232, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_turn_car_to_face_coord = { 0x0233, "vff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_crane_lifting_car = { 0x0234, "ffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_draw_sphere = { 0x0235, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_status = { 0x0236, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_male = { 0x0237, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_script_name = { 0x0238, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_save_int_to_debug_file = { 0x0239, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_save_float_to_debug_file = { 0x023a, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_save_newline_to_debug_file = { 0x023b, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_police_radio_message = { 0x023c, "fff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_strong = { 0x023d, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_route = { 0x023e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_rubbish = { 0x023f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_particle_effects_in_area = { 0x0240, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_streaming = { 0x0241, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_garage_open = { 0x0242, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_garage_closed = { 0x0243, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_swap_nearest_building_model = { 0x0244, "ffffii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_world_processing = { 0x0245, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_area_of_cars = { 0x0246, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_rotating_garage_door = { 0x0247, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_sphere = { 0x0248, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_sphere = { 0x0249, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_everyone_ignore_player = { 0x024a, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_car_char_is_in_no_save = { 0x024b, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_onscreen_timer_with_string = { 0x024c, "vis" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_onscreen_counter_with_string = { 0x024d, "vis" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_random_car_for_car_park = { 0x024e, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_wanted_multiplier = { 0x024f, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_camera_in_front_of_player = { 0x0250, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_visibly_damaged = { 0x0251, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_does_object_exist = { 0x0252, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_scene = { 0x0253, "fff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_stuck_car_check = { 0x0254, "vfi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_stuck_car_check = { 0x0255, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_stuck = { 0x0256, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_mission_audio = { 0x0257, "is" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_mission_audio_loaded = { 0x0258, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_play_mission_audio = { 0x0259, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_mission_audio_finished = { 0x025a, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_closest_car_node_with_heading = { 0x025b, "fffvvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_import_garage_slot_been_filled = { 0x025c, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_this_print = { 0x025d, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_this_big_print = { 0x025e, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_mission_audio_position = { 0x025f, "ifff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_activate_save_menu = { 0x0260, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_save_game_finished = { 0x0261, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_no_special_camera_for_this_garage = { 0x0262, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_blip_for_pickup = { 0x0263, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_ped_density_multiplier = { 0x0264, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_force_random_ped_type = { 0x0265, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_right_justify = { 0x0266, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help = { 0x0267, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_help = { 0x0268, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_flash_hud_object = { 0x0269, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_control = { 0x026a, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_generate_cars_around_camera = { 0x026b, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_small_prints = { 0x026c, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_upsidedown_car_not_damaged = { 0x026d, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_can_player_start_mission = { 0x026e, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_make_player_safe_for_cutscene = { 0x026f, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_use_text_commands = { 0x0270, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_threat_for_ped_type = { 0x0271, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_threat_for_ped_type = { 0x0272, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_colours = { 0x0273, "vvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_all_cars_can_be_damaged = { 0x0274, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_can_be_damaged = { 0x0275, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_chars_chatting = { 0x0276, "vvi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_drunk_input_delay = { 0x0277, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_money = { 0x0278, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_offset_from_object_in_world_coords = { 0x0279, "vfffvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_life_saved = { 0x027a, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_criminal_caught = { 0x027b, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_ambulance_level = { 0x027c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_fire_extinguished = { 0x027d, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_turn_phone_on = { 0x027e, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_offset_from_car_in_world_coords = { 0x027f, "vfffvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_total_number_of_kill_frenzies = { 0x0280, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_blow_up_rc_buggy = { 0x0281, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_french_game = { 0x0282, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_german_game = { 0x0283, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_mission_audio = { 0x0284, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_use_pednode_seek = { 0x0285, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_get_out_of_jail_free = { 0x0286, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_free_health_care = { 0x0287, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_and_launch_mission_internal = { 0x0289, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_draw_last = { 0x028a, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_ammo_in_char_weapon = { 0x028b, "viv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_say = { 0x028c, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_near_clip = { 0x028d, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_radio_channel = { 0x028e, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_does_garage_contain_car = { 0x028f, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_traction = { 0x0290, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_are_measurements_in_metres = { 0x0291, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_convert_metres_to_feet = { 0x0292, "fv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mark_roads_between_levels = { 0x0293, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_avoid_level_transitions = { 0x0294, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_area_of_chars = { 0x0295, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_total_number_of_missions = { 0x0296, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_convert_metres_to_feet_int = { 0x0297, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_warp_char_into_car_as_passenger = { 0x0298, "vvi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_passenger_seat_free = { 0x0299, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_in_car_passenger_seat = { 0x029a, "viv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_is_chris_criminal = { 0x029b, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_start_credits = { 0x029c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_stop_credits = { 0x029d, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_are_credits_finished = { 0x029e, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_single_particle = { 0x029f, "ifffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_music_does_fade = { 0x02a0, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_play_end_of_game_tune = { 0x02a1, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_stop_end_of_game_tune = { 0x02a2, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_model = { 0x02a3, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_are_any_car_cheats_activated = { 0x02a4, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_suffers_critical_hits = { 0x02a5, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_sitting_in_car = { 0x02a6, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_sitting_in_any_car = { 0x02a7, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_on_foot = { 0x02a8, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_splash_screen = { 0x02a9, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_02aa = { 0x02aa, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_enable_player_control_camera = { 0x02ab, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_rotation = { 0x02ac, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_debug_camera_coordinates = { 0x02ad, "vvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_targetting_char = { 0x02ae, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_targetting_object = { 0x02af, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_terminate_all_scripts_with_this_name = { 0x02b0, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_text_with_number = { 0x02b1, "ffsi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_text_with_2_numbers = { 0x02b2, "ffsii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_all_occupants_of_car_leave_car = { 0x02b3, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_interpolation_parameters = { 0x02b4, "fi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_debug_camera_point_at = { 0x02b5, "vvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_attach_char_to_car = { 0x02b6, "vvfffifi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_detach_char_from_car = { 0x02b7, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_02b8 = { 0x02b8, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_stay_in_fast_lane = { 0x02b9, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_last_weapon_damage = { 0x02ba, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_car_last_weapon_damage = { 0x02bb, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_cop_in_area = { 0x02bc, "ffffiiiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_driver_of_car = { 0x02bd, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_followers = { 0x02be, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_give_remote_controlled_model_to_player = { 0x02bf, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_current_char_weapon = { 0x02c0, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_object_2d = { 0x02c1, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_object_2d = { 0x02c2, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_object_2d = { 0x02c3, "vvffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_any_means_object_3d = { 0x02c4, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_on_foot_object_3d = { 0x02c5, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_char_in_car_object_3d = { 0x02c6, "vvfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_temp_action = { 0x02c7, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_on_any_bike = { 0x02c8, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_can_char_see_dead_char = { 0x02c9, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_enter_car_range_multiplier = { 0x02ca, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_threat_reaction_range_multiplier = { 0x02cb, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_cease_attack_timer = { 0x02cc, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_remote_controlled_car = { 0x02cd, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_pc_version = { 0x02ce, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_model_available = { 0x02cf, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_shut_char_up = { 0x02d0, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_enable_rc_detonate = { 0x02d1, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_random_route_seed = { 0x02d2, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_any_pickup_at_coords = { 0x02d3, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_all_char_weapons = { 0x02d4, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_got_weapon = { 0x02d5, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_tank_detonate_cars = { 0x02d6, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_position_of_analogue_sticks = { 0x02d7, "ivvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_on_fire = { 0x02d8, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_tyre_burst = { 0x02d9, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_heli_goto_coords = { 0x02da, "vfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_equal_to_constant = { 0x02db, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_dead_char_pickup_coords = { 0x02dc, "vvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_protection_pickup = { 0x02dd, "fffiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_any_boat = { 0x02de, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_any_heli = { 0x02df, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_any_plane = { 0x02e0, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_water = { 0x02e1, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_var_int_to_constant = { 0x02e2, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_greater_than_constant = { 0x02e3, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_constant_greater_than_int_var = { 0x02e4, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_int_var_greater_or_equal_to_constant = { 0x02e5, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_constant_greater_or_equal_to_int_var = { 0x02e6, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_weapon_in_slot = { 0x02e7, "vivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_closest_straight_road = { 0x02e8, "fffffvvvvvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_forward_speed = { 0x02e9, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_area_visible = { 0x02ea, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_mark_car_as_convoy_car = { 0x02eb, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_reset_havoc_caused_by_player = { 0x02ec, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_havoc_caused_by_player = { 0x02ed, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_offset_from_char_in_world_coords = { 0x02ee, "vfffvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_been_photographed = { 0x02ef, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_security_camera = { 0x02f0, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_flying_vehicle = { 0x02f1, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_heli_orientation = { 0x02f2, "vf" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_heli_orientation = { 0x02f3, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_plane_goto_coords = { 0x02f4, "vfffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_nth_closest_car_node = { 0x02f5, "fffivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_nth_closest_char_node = { 0x02f6, "fffivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_enable_rc_detonate_on_contact = { 0x02f7, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_freeze_char_position = { 0x02f8, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_drowns_in_water = { 0x02f9, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_records_collisions = { 0x02fa, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_object_collided_with_anything = { 0x02fb, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_rc_buggy = { 0x02fc, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_photograph_been_taken = { 0x02fd, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_armour = { 0x02fe, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_heli_stabiliser = { 0x02ff, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_straight_line_distance = { 0x0300, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_pop_car_boot = { 0x0301, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_mood = { 0x0302, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_request_collision = { 0x0303, "ff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_object_2d = { 0x0304, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_locate_object_3d = { 0x0305, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_object_in_water = { 0x0306, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_object_in_area_2d = { 0x0307, "vffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_object_in_area_3d = { 0x0308, "vffffffi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_crouch = { 0x0309, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_zone_civilian_car_info = { 0x030a, "siiiiiiiiiiiivv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_request_animation = { 0x030b, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_animation_loaded = { 0x030c, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_animation = { 0x030d, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_shuffle_into_drivers_seat = { 0x030e, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_attach_char_to_object = { 0x030f, "vvfffifi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_as_player_friend = { 0x0310, "vvi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_nth_onscreen_counter_with_string = { 0x0311, "viis" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_set_piece = { 0x0312, "iffffffffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_extra_colours = { 0x0313, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_extra_colours = { 0x0314, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_wheelie_stats = { 0x0315, "vvvvvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_burst_car_tyre = { 0x0316, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_obj_no_obj = { 0x0317, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_wearing = { 0x0318, "vs" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_can_do_drive_by = { 0x0319, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_swat_rope = { 0x031a, "fff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_model_components = { 0x031b, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_close_all_car_doors = { 0x031c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_distance_between_coords_2d = { 0x031d, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_distance_between_coords_3d = { 0x031e, "ffffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_pop_car_boot_using_physics = { 0x031f, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_leaving_vehicle_to_die = { 0x0320, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_sort_out_object_collision_with_car = { 0x0321, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_wander_path_clear = { 0x0322, "vffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help_forever = { 0x0323, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_can_be_damaged_by_members_of_gang = { 0x0324, "vii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_freeze_car_position = { 0x0325, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_been_damaged_by_char = { 0x0326, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_been_damaged_by_car = { 0x0327, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_car_been_damaged_by_char = { 0x0328, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_car_been_damaged_by_car = { 0x0329, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_radio_channel = { 0x032a, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_drowning_in_water = { 0x032b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_glass_been_shattered_nearby = { 0x032c, "fff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_stay_in_car_when_jacked = { 0x032d, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_money_spent_on_weapons = { 0x032e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_answering_mobile = { 0x032f, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_drunkenness = { 0x0330, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_in_players_group_can_fight = { 0x0331, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_wait_state = { 0x0332, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_car_of_type_in_area_no_save = { 0x0333, "ffffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_can_burst_car_tyres = { 0x0334, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_fire_hunter_gun = { 0x0335, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_touching_vehicle = { 0x0336, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_check_for_ped_model_around_player = { 0x0337, "vfffii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_follow_path = { 0x0338, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_can_be_shot_in_vehicle = { 0x0339, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_mission_text = { 0x033a, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_last_damage_entity = { 0x033b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_car_last_damage_entity = { 0x033c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_freeze_object_position = { 0x033d, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_up_taxi_shortcut = { 0x033e, "ffffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_taxi_shortcut = { 0x033f, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_increase_player_max_health = { 0x0340, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_increase_player_max_armour = { 0x0341, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_random_char_as_driver = { 0x0342, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_random_char_as_passenger = { 0x0343, "viv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_ignore_threats_behind_objects = { 0x0344, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_make_heli_come_crashing_down = { 0x0345, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_area_visible = { 0x0346, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_never_targetted = { 0x0347, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_crouch_when_threatened = { 0x0348, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_any_police_vehicle = { 0x0349, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_does_char_exist = { 0x034a, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_does_vehicle_exist = { 0x034b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_short_range_sprite_blip_for_contact_point = { 0x034c, "fffiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_stuck = { 0x034d, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_all_taxis_have_nitro = { 0x034e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_stop_shoot_dont_seek_entity = { 0x034f, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_freeze_car_position_and_dont_load_collision = { 0x0350, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_vigilante_level = { 0x0351, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_all_char_anims = { 0x0352, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_maximum_number_of_cars_in_garage = { 0x0353, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_wanted_stars_are_flashing = { 0x0354, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_allow_hurricanes = { 0x0355, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_play_announcement = { 0x0356, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_is_in_stadium = { 0x0357, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_bus_fares_collected_by_player = { 0x0358, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_obj_buy_ice_cream = { 0x0359, "vvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_radar = { 0x035a, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_in_info_zone = { 0x035b, "vs" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_ice_cream_purchase = { 0x035c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_attempted_attractor = { 0x035d, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_load_collision_for_car_flag = { 0x035e, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_load_collision_for_char_flag = { 0x035f, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_big_gun_flash = { 0x0360, "ffffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_char_bought_ice_cream = { 0x0361, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_progress_percentage = { 0x0362, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_shortcut_pickup_point = { 0x0363, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_shortcut_dropoff_point_for_mission = { 0x0364, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_ice_cream_customer_in_area = { 0x0365, "ffffiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_unlock_all_car_doors_in_area = { 0x0366, "ffff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_gang_attack_player_with_cops = { 0x0367, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_frightened_in_jacked_car = { 0x0368, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_vehicle_to_fade_in = { 0x0369, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_oddjob_mission_passed = { 0x036a, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_in_shortcut_taxi = { 0x036b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_ducking = { 0x036c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_dust_effect_for_cutscene_heli = { 0x036d, "vfi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_fire_level = { 0x036e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_australian_game = { 0x036f, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_disarm_car_bomb = { 0x0370, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_japanese_version = { 0x0371, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_dot_product_2d = { 0x0372, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_dot_product_3d = { 0x0373, "ffffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0374 = { 0x0374, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0375 = { 0x0375, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0376 = { 0x0376, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_pad_state = { 0x0377, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_navigation_arrow = { 0x0378, "fff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_navigation_arrow = { 0x0379, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_call_not = { 0x037a, "iiiia" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_call = { 0x037b, "iiiia" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_this_vehicle_a_car = { 0x037c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_this_vehicle_a_bike = { 0x037d, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_this_vehicle_a_plane = { 0x037e, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_this_vehicle_a_heli = { 0x037f, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0390 = { 0x0390, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_return_if_true = { 0x0391, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_return_true_if_true = { 0x0392, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_only_allowed_to_sit_behind = { 0x0393, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_rc_heli_height_limit = { 0x0394, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_draw_weaponshop_corona = { 0x0395, "ffffiiiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_weaponshop_corona = { 0x0396, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_boat_in_water = { 0x0397, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_driver_being_jacked = { 0x0398, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_only_allowed_to_sit_in_front = { 0x0399, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_tilted_by_char = { 0x039a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_weapon_type_for_pickup_in_area = { 0x039b, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_using_first_person_camera = { 0x039c, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_039d = { 0x039d, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_039e = { 0x039e, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_039f = { 0x039f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_03a0 = { 0x03a0, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_hud = { 0x03a1, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_char_in_area_no_checks = { 0x03a2, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_car_in_area_no_checks = { 0x03a3, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_collided_with_no_save = { 0x03a4, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_drops_weapons_when_dead = { 0x03a5, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_crouching = { 0x03a6, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_override_car_remote_control = { 0x03a7, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_cancel_remote_mode = { 0x03a8, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_turn_speed = { 0x03a9, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_mass = { 0x03aa, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_cutscene_loaded = { 0x03ab, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_unique_jumps_found = { 0x03ac, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_03ad = { 0x03ad, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_dive_from_car = { 0x03ae, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_wreck_car = { 0x03af, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_outfit_changed = { 0x03b0, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_object_been_damaged_by_weapon = { 0x03b1, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_object_last_weapon_damage = { 0x03b2, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_turn_speed = { 0x03b3, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_move_speed = { 0x03b4, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_proofs = { 0x03b5, "viiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_camera_ped_zoom_indicator = { 0x03b6, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_camera_ped_zoom_indicator = { 0x03b7, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_rotation = { 0x03b8, "vvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_rotation = { 0x03b9, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_debug_menu_on = { 0x03ba, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_open_van_back_doors = { 0x03bb, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_threat_char = { 0x03bc, "vv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_freeze_ped_zoom_switch = { 0x03bd, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_render_object_damaged = { 0x03be, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_car_in_area_no_save = { 0x03bf, "iiiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_made_safe = { 0x03c0, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_e3_build = { 0x03c1, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_big_messages = { 0x03c2, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_area_of_objects = { 0x03c3, "iiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_non_standard_ped_anim = { 0x03c4, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_unload_non_standard_ped_anim = { 0x03c5, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_build_world_geometry = { 0x03c6, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_building_swap = { 0x03c7, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_multiplayer_active = { 0x03c8, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_multiplayer_mode = { 0x03c9, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_multiplayer_script_done = { 0x03ca, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_multiplayer_server = { 0x03cb, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_multiplayer_team_game = { 0x03cc, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_multiplayer_team_id = { 0x03cd, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_does_shortcut_taxi_exist = { 0x03ce, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_onscreen_counter_colour = { 0x03cf, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_onscreen_counter_background_colour = { 0x03d0, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_car_boot = { 0x03d1, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_point_3d_marker = { 0x03d2, "ffffiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help_always = { 0x03d3, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help_forever_always = { 0x03d4, "s" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_max_health = { 0x03d5, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_shoot_timer = { 0x03d6, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_attack_timer = { 0x03d7, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_heli_rotor_blades_fullspeed = { 0x03d8, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_crusher_reward_multiplier = { 0x03d9, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_swap_buildings = { 0x03da, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_stream_building_swaps = { 0x03db, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_world_streaming_complete = { 0x03dc, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_03dd = { 0x03dd, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_attacks_player_with_cops = { 0x03de, "vi" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_face_plant_distance = { 0x03df, "f" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_car_exported = { 0x03e0, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_export_cars_total = { 0x03e1, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_arrow_3d_marker = { 0x03e2, "vvvvvvvvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_developer = { 0x03e5, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_developer_flag = { 0x03e6, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_attach_object_to_car = { 0x03e7, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_detach_object_from_car = { 0x03e8, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_pad_sticks_sensitivity = { 0x03e9, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_subtitle_now = { 0x03ea, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_subtitle_now_override_fade = { 0x03eb, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_subtitle_now_no_brief = { 0x03ec, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_number_now_no_brief = { 0x03ed, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_angle_between_points = { 0x03ee, "iiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_override_char_move_anim = { 0x03ef, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_03f0 = { 0x03f0, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_emergency_services = { 0x03f1, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_unlock_outfit = { 0x03f2, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_multiplayer_splash_screen = { 0x03f3, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_with_2_numbers_now_no_brief = { 0x03f4, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_object_orientation = { 0x03f5, "ivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_orientation = { 0x03f6, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_onscreen_counter_prefix = { 0x03f7, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_store_player_outfit = { 0x03f8, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_onscreen_timer_with_number_and_string = { 0x03f9, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_current_weapon_ammo_in_clip = { 0x03fa, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_wait_state_repeat = { 0x03fb, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_lock_garage = { 0x03fc, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_final_game = { 0x03fd, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_allowed_collision = { 0x03fe, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_onscreen_timer_with_number_and_2_strings = { 0x03ff, "iiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_player_stored_weapon = { 0x0400, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_disable_pause_menu = { 0x0401, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_channel_playing = { 0x0402, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_clock_event_warning = { 0x0403, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_extra_colour_light_direction = { 0x0404, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_can_be_targetted_by_leader = { 0x0405, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help_no_brief = { 0x0406, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help_forever_no_brief = { 0x0407, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help_always_no_brief = { 0x0408, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_print_help_forever_always_no_brief = { 0x0409, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_is_reward = { 0x040a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_affilated_ped_unable_to_turn_flag = { 0x040b, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_calc_screen_coords_returned_screen_coords = { 0x040c, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_040d = { 0x040d, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_string_length = { 0x040f, "sv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_free_mission_audio_slot = { 0x0410, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_mission_audio_slot_busy_count = { 0x0411, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_mission_entity_audio_slot = { 0x0412, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_mission_entity_audio = { 0x0413, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_play_char_animation = { 0x0414, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0415 = { 0x0415, "iiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0416 = { 0x0416, "iiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_play_audio_stream_at_coords = { 0x0417, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_stop_audio_stream_at_coords = { 0x0418, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_any_char_in_area = { 0x0419, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_request_model_name = { 0x041a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_char_set_lock_on_priority = { 0x041b, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_char_get_lock_on_priority = { 0x041c, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_3d_coord_in_zone = { 0x041d, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_041e = { 0x041e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_041f = { 0x041f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0420 = { 0x0420, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_object_in_area_no_save = { 0x0421, "iiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_coordinates_no_offset = { 0x0422, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_coordinates_no_offset = { 0x0423, "vfff" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_car_siren_on = { 0x0424, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_char_of_specified_model_in_area_3d = { 0x0425, "iiiiiiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_name_of_zone = { 0x0426, "fffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_name_of_info_zone = { 0x0427, "fffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_zone_ped_info_time_of_day = { 0x0428, "iivvvvvvvvvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_char_is_targetting = { 0x0429, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_char_weapon_in_slot = { 0x042a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_anim_group_from_char = { 0x042b, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_armour_health_greater_than = { 0x042c, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_ped_type = { 0x042d, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_player_in_this_level = { 0x042e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_max_health = { 0x042f, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_max_health = { 0x0430, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_object_heading_vector_inverse_squared_x = { 0x0431, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_object_heading_vector_inverse_squared_y = { 0x0432, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_constraint_zone = { 0x0433, "iiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0434 = { 0x0434, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0435 = { 0x0435, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_fighting = { 0x0436, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_outside_movement_constraint_zone = { 0x0437, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_movement_constraint_zone_enabled = { 0x0438, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_blocked_by_movement_constraint_zone = { 0x0439, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_043a = { 0x043a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_043b = { 0x043b, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_043c = { 0x043c, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_043d = { 0x043d, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_fire_projectile_from_char = { 0x043e, "iiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_projectile_do_explosion = { 0x043f, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_projectile_of_type_weapon_type = { 0x0440, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_projectile_destroyed = { 0x0441, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_driveby_mode = { 0x0442, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_request_anims = { 0x0443, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_anims = { 0x0444, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_have_anims_loaded = { 0x0445, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_surrendering = { 0x0446, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_apply_visible_damage_to_car_amount_of_damage = { 0x0447, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_dead_char_coordinates = { 0x0448, "ivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_char_colour_sets = { 0x0449, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_char_colour_set_dont_updated_saved_one_set_id = { 0x044a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_044b = { 0x044b, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_can_char_be_controlled = { 0x044c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_toggleable_blip_for_coord_coords = { 0x044d, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_element_visible_state = { 0x044e, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_all_empire_hud_elements = { 0x044f, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_element_start_position = { 0x0450, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_element_size = { 0x0451, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_element_background_colour = { 0x0452, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_element_border_colour = { 0x0453, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_empire_hud_text_element = { 0x0454, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_empire_hud_text_element_with_numbers = { 0x0455, "iiiiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_empire_hud_element = { 0x0456, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_element_colour = { 0x0457, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_text_element_size = { 0x0458, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_text_element_style = { 0x0459, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_text_element_alignment = { 0x045a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_text_element_position = { 0x045b, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_empire_hud_element_first = { 0x045c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_element_background = { 0x045d, "iiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_empire = { 0x045e, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_ownership_value = { 0x045f, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_type_type = { 0x0460, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_scale_scale = { 0x0461, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_condition_condition = { 0x0462, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_visual_damage_flag = { 0x0463, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_state_state = { 0x0464, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_coords = { 0x0465, "ivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_ownership = { 0x0466, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_type = { 0x0467, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_scale = { 0x0468, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_condition = { 0x0469, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_visual_damage = { 0x046a, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_state = { 0x046b, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_heading = { 0x046c, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_046d = { 0x046d, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_046e = { 0x046e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_046f = { 0x046f, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_active_camera_coordinates = { 0x0470, "vvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_active_camera_point_at = { 0x0471, "vvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_pager_message = { 0x0472, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0473 = { 0x0473, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_pager_on = { 0x0474, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_collision_damage_multiplier = { 0x0475, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0476 = { 0x0476, "iiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_mission_script_name = { 0x0477, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0478 = { 0x0478, "iiiiiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_user_3d_marker = { 0x0479, "ffffv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_user_3d_marker = { 0x047a, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_empire_building_typed_pool_handle = { 0x047b, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_random_object_of_specified_model_in_area_2d_model = { 0x047c, "iiiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_count_interior_elements_by_type = { 0x047d, "iiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_position_heading_interior_element_by_typed_pool_handle = { 0x047e, "iiivvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_count_interior_elements_by_filter = { 0x047f, "iiiiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_position_heading_interior_element = { 0x0480, "iiiiivvvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_driveby_mode = { 0x0481, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_toggle_building_swap_state = { 0x0482, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_building_typed_pool_handle = { 0x0483, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_hash_key_hash = { 0x0484, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_playing_anim = { 0x0485, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_owner = { 0x0486, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_draw_footprints = { 0x0487, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_tunnel_vision_intensity = { 0x0488, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_load_empire_hud = { 0x0489, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_initialise_empire_hud_tex_refs = { 0x048a, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_empire_hud_icon_element = { 0x048b, "iiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_empire_hud_icon_element_size = { 0x048c, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_bit_or = { 0x048d, "iiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_bit_and = { 0x048e, "iiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_any_bit_set = { 0x048f, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_health_to = { 0x0490, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_object_health = { 0x0491, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_radar_display_mode = { 0x0492, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_interior_radius = { 0x0493, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_interior_position = { 0x0494, "ivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_car_colour_set = { 0x0495, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_car_script_colour_set = { 0x0496, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_colour_set = { 0x0497, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_script_colour_set = { 0x0498, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_car_colour_sets = { 0x0499, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_car_script_colour_sets = { 0x049a, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_days_passed = { 0x049b, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_binoculars_mode = { 0x049c, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_display_widescreen_mode = { 0x049d, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_sprite_blip_for_empire_building = { 0x049e, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_switch_dollar_particle = { 0x049f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_dollar_particle = { 0x04a0, "iiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_mission_audio_duration = { 0x04a1, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_in_angled_area = { 0x04a2, "iiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_forced_threat_to_char = { 0x04a3, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_forced_threat_to_car = { 0x04a4, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_pop_car_bonnet = { 0x04a5, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_create_rope_for_car = { 0x04a6, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_delete_rope_from_car = { 0x04a7, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_hooked_rope_object_from_car = { 0x04a8, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_hooked_rope_car_from_car = { 0x04a9, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_object_allow_hooked_rope_flag = { 0x04aa, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_allow_hooked_rope_flag = { 0x04ab, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_hooked_rope_start_offset = { 0x04ac, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_hooked_rope_hook_object_from_car = { 0x04ad, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_char_colour_set = { 0x04ae, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_change_char_script_colour_set = { 0x04af, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_colour_set = { 0x04b0, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_script_colour_set = { 0x04b1, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_char_colour_sets_2 = { 0x04b2, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_char_script_colour_sets = { 0x04b3, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_play_char_anim_with_blend = { 0x04b4, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_ped_collision = { 0x04b5, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04b6 = { 0x04b6, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04b7 = { 0x04b7, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_has_object_collided_with_car_car = { 0x04b8, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04b9 = { 0x04b9, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_reset_car_num_collided_entities = { 0x04ba, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_all_radar_blips = { 0x04bb, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_fire_rocket_projectile_from_car = { 0x04bc, "iiiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_dont_update_player_position_on_frontend_map = { 0x04bd, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_car_mass_coefficient_values = { 0x04be, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_draw_ring_checkpoint = { 0x04bf, "iiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04c0 = { 0x04c0, "iiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_detach_object_from_char = { 0x04c1, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04c2 = { 0x04c2, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_all_threats_for_ped_type = { 0x04c3, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_closest_water_node = { 0x04c4, "iiivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_toogle_player_long_distance_swimming = { 0x04c5, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_toogle_boats_spawn = { 0x04c6, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_ferris_wheel_reset = { 0x04c7, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_ferris_wheel_wait = { 0x04c8, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_ferris_wheel_stopped = { 0x04c9, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_ferris_wheel_seat = { 0x04ca, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_sprite_blip_for_empire_building_2 = { 0x04cb, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04cc = { 0x04cc, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_area_name = { 0x04cd, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_hud_item_visibility = { 0x04ce, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_attached_player_vertical_camera_angle_min_limit = { 0x04cf, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_attached_player_vertical_camera_angle_max_limit = { 0x04d0, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_trigger_car_alarm = { 0x04d1, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_bike_standing = { 0x04d2, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_leadership = { 0x04d3, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_make_player_fire_proof = { 0x04d4, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_data_for_current_save_slot = { 0x04d5, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_force_free_aiming = { 0x04d6, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_camera_look_at_entity_char_or_car_enable_look_at = { 0x04d7, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_object_still_alive = { 0x04d8, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_number_of_balloons_burst = { 0x04d9, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_total_balloons_to = { 0x04da, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04db = { 0x04db, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04dc = { 0x04dc, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_make_vehicle_invisible = { 0x04dd, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_freeze_time = { 0x04de, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_holding_sniper = { 0x04df, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_pager = { 0x04e0, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_does_game_want_to_draw_hud = { 0x04e1, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_player_status_comments = { 0x04e2, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_fire_rocket_projectile_from_char = { 0x04e3, "iiiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04e4 = { 0x04e4, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_number_of_empire_business_sites_owned = { 0x04e5, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04e6 = { 0x04e6, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_3d_coord_in_current_level = { 0x04e7, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_vehicle_performing_wheelie = { 0x04e8, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_vehicle_performing_stoppie = { 0x04e9, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_shoplifter_apprended = { 0x04ea, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_lock_release_mission_audio_slot = { 0x04eb, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_extinguish_fire_at_point_radius_use_water = { 0x04ec, "iiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_fight_ring_static_shadow_at_coords_rgb_intensity_radius = { 0x04ed, "iiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_make_char_invisible = { 0x04ee, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_tonights_event = { 0x04ef, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_can_be_damaged_flag = { 0x04f0, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04f1 = { 0x04f1, "iiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_this_script_a_mission = { 0x04f2, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_lock_the_costume = { 0x04f3, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_driving_range_stat_best_score_furthest_drive = { 0x04f4, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_radar_zoom = { 0x04f5, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_enable_empire_stats = { 0x04f6, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_display_text_without_highlighting_gxt = { 0x04f7, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04f8 = { 0x04f8, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04f9 = { 0x04f9, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04fa = { 0x04fa, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_streamed_track_position_sample_count = { 0x04fb, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04fc = { 0x04fc, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04fd = { 0x04fd, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04fe = { 0x04fe, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_04ff = { 0x04ff, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_cant_be_attacked_by_members_of_gang = { 0x0500, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_can_be_attacked_by_members_of_gang = { 0x0501, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_clear_char_gang_attacked_flags = { 0x0502, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0503 = { 0x0503, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_nop_char_vcs_0504_coords = { 0x0504, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_char_attack_entity_using_flyby = { 0x0505, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0506 = { 0x0506, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_mission_char_talk_sfx = { 0x0507, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0508 = { 0x0508, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0509 = { 0x0509, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_empire_attack_successful = { 0x050a, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_empire_attack_unsuccessful = { 0x050b, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_site_was_defended_successfully = { 0x050c, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_site_was_not_defended_successfully = { 0x050d, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_most_damage_caused_on_crash_mission = { 0x050e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_fastest_time_on_mashing_up_the_mall = { 0x050f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_fastest_time_on_harbor_hover_race = { 0x0510, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_fastest_time_on_haiti_hover_race = { 0x0511, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_crimewave_value_of_goods_saved = { 0x0512, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_crimewave_level = { 0x0513, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_air_ambulance_level = { 0x0514, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_vice_sights_level = { 0x0515, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_vice_sights_number_of_sights_viewed = { 0x0516, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_fire_copter_level = { 0x0517, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_beach_patrol_level = { 0x0518, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_crims_on_wings_time = { 0x0519, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_pcjplay_town_time = { 0x051a, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_pcjplay_point_time = { 0x051b, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_watersports_time_course_time = { 0x051c, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_watersports_best_lap_course_time = { 0x051d, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_dtrial_time_course_time = { 0x051e, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_dtrial_best_lap_course_time = { 0x051f, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_turismo_time_course_time = { 0x0520, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_turismo_best_lap_course_time = { 0x0521, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_turismo_best_position_course_time = { 0x0522, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_play_char_anim_secondary = { 0x0523, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_camera_vehicle_zoom_base = { 0x0524, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_camera_vehicle_zoom_base = { 0x0525, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_anim_blend_delta_for_all_scripted_anims = { 0x0526, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_is_char_on_fire = { 0x0527, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_anim_blend_delta = { 0x0528, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_char_anim_current_time = { 0x0529, "iiv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_anim_current_time = { 0x052a, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_mvrace_time = { 0x052b, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_skywolf_time = { 0x052c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_ped_static_shadow_cornera_cornerb_intensity_radius_unused = { 0x052d, "iiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_radio_channel_all_values = { 0x052e, "iv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_return_player_weapons = { 0x052f, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_disable_splash_screen_when_moving_between_levels = { 0x0530, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0531 = { 0x0531, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_player_infinite_oxygen_flag = { 0x0532, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_remove_car_door = { 0x0533, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_allow_planes_to_move = { 0x0534, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_dtrial_furthest_hoop = { 0x0535, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_btrial_furthest_hoop = { 0x0536, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_btrial_time_course_time = { 0x0537, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_btrial_best_lap_course_time = { 0x0538, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_qttrial_furthest_hoop = { 0x0539, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_qttrial_time_course_time = { 0x053a, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_qttrial_best_lap_course_time = { 0x053b, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_shrange_time = { 0x053c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_shrange_accuracy = { 0x053d, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_shrange_score = { 0x053e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_char_say_pickup_cash_ped_comment = { 0x053f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_streamed_track_position_sample_count = { 0x0540, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_car_path_node_position = { 0x0541, "iivvv" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0542 = { 0x0542, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0543 = { 0x0543, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_block_sniper_bullet_by_buildings = { 0x0544, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0545 = { 0x0545, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_empire_job_completed = { 0x0546, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_gang_drop_weapon_chance = { 0x0547, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0548 = { 0x0548, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_radar_blip_by_range = { 0x0549, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_text_font = { 0x054a, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_054b = { 0x054b, "iii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_game_progress = { 0x054c, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_054d = { 0x054d, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_get_number_of_weapons_to_return_to_player = { 0x054e, "v" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_photograph_has_not_been_taken = { 0x054f, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_money_spent_on_empire_development = { 0x0550, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_money_spent_on_empire_repair = { 0x0551, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_largest_earning_from_empire_building = { 0x0552, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_add_money_earnt_from_empire_building = { 0x0553, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_amounts_empire_sites_owned_vance_cholo_sharks_bikers = { 0x0554, "iiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0555 = { 0x0555, "iiiiiiiiiiii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_set_nearclip_z_limit = { 0x0556, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0557 = { 0x0557, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0558 = { 0x0558, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0559 = { 0x0559, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_055a = { 0x055a, "" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_rush_damage_value = { 0x055b, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_airrace2_time = { 0x055c, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_dock_pcjplay_time = { 0x055d, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_park_pcjplay_time = { 0x055e, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_mvrace2_time = { 0x055f, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_gtrial_best_lap = { 0x0560, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_gtrial_furthest_hoop = { 0x0561, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_register_gtrial_time = { 0x0562, "i" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_command_0563 = { 0x0563, "ii" };
static const VCSScriptCommand VCS_SCRIPT_UNUSED scm_allow_pause_in_widescreen = { 0x0564, "i" };
