/*
 * limits.dll - limit adjuster for GTA VCS 20th Anniversary Edition (port of the idea of
 * GTAmodding's III.VC.SA.LimitAdjuster).
 *
 * 1) Pools. CPools::Initialise creates 11 pools {objs, flags, int size, int active=-1}
 *    with "mov ecx,objBytes; call new; mov [rdi],rax; mov ecx,count; call new; ..."
 *    The call to CPools::Initialise is redirected: the original runs, then every pool
 *    that is configured larger gets new (bigger, empty) arrays before anything uses them.
 *
 * 2) Render lists. CRenderer keeps 3 lists of 2000 entity pointers that are filled
 *    with no bound check (visible entities, two typed sub-lists). With a long draw
 *    distance they can overflow into the next globals. They are moved to bigger arrays
 *    allocated within 2 GB of the image (they are also addressed image-base relative).
 *
 * Config: plugins/limits.cfg
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "vcsplugin.h"

static VCSPluginFiles g_files;

typedef struct { void *objs; uint8_t *flags; int32_t size; int32_t active; } Pool;
typedef void *(__fastcall *NewFn)(size_t);
typedef void(__fastcall *VoidFn)(void);

#define NPOOLS 11
static const char *POOL_NAMES[NPOOLS] = {
    "PtrNode", "EntryInfoNode", "Peds", "Vehicles", "Buildings", "Treadables",
    "Objects", "Unknown30", "Dummys", "AudioScriptObj", "ColModel",
};
/* defaults: 0 = keep the game's size */
static const int POOL_DEFAULTS[NPOOLS] = {
    200000, 80000, 280, 220, 40000, 0, 3000, 0, 12000, 0, 0,
};

typedef struct { Pool **global; uint32_t stride; int32_t orig; int32_t want; } PoolInfo;
static PoolInfo g_pools[NPOOLS];
static int g_npools;
static NewFn g_new;
static VoidFn g_pools_init;

static const char *SIG_POOLS_INIT =
    "48 89 5C 24 10 57 48 83 EC 20 B9 18 00 00 00 E8 ?? ?? ?? ?? 48 8B F8 48 89 44 24 30 48 85 C0 74 ?? B9 ?? ?? ?? ?? E8";

/* parse CPools::Initialise: objs size, count and destination global of each pool */
static int parse_pools(uintptr_t fn)
{
    const uint8_t *p = (const uint8_t *)fn;
    int n = 0;
    for (int i = 0; i < 0x800 && n < NPOOLS; i++) {
        /* B9 objsz E8 xx xx xx xx 48 89 07 B9 count E8 */
        if (p[i] == 0xB9 && p[i + 5] == 0xE8 && p[i + 10] == 0x48 && p[i + 11] == 0x89 && p[i + 12] == 0x07 &&
            p[i + 13] == 0xB9 && p[i + 18] == 0xE8) {
            uint32_t bytes = *(const uint32_t *)(p + i + 1);
            int32_t count = *(const int32_t *)(p + i + 14);
            if (count <= 0 || bytes % (uint32_t)count) return 0;
            /* the pool pointer is stored by the next "mov [rip+X], rdi" */
            int j = i + 19;
            for (; j < i + 0x200; j++)
                if (p[j] == 0x48 && p[j + 1] == 0x89 && p[j + 2] == 0x3D) break;
            if (j >= i + 0x200) return 0;
            g_pools[n].global = (Pool **)(fn + j + 7 + *(const int32_t *)(p + j + 3));
            g_pools[n].stride = bytes / (uint32_t)count;
            g_pools[n].orig = count;
            n++;
            i = j;
        }
        if (p[i] == 0xC3 && n == NPOOLS) break;
    }
    return n;
}

static int g_grown_log;
static void grow_pools(void)
{
    char line[1024];
    int len = 0;
    for (int k = 0; k < g_npools; k++) {
        PoolInfo *pi = &g_pools[k];
        Pool *pool = *pi->global;
        if (!pool || pi->want <= pool->size) continue;
        int32_t n = pi->want;
        void *objs = g_new((size_t)n * pi->stride);
        uint8_t *flags = (uint8_t *)g_new((size_t)n);
        if (!objs || !flags) continue;
        memset(objs, 0, (size_t)n * pi->stride);
        memset(flags, 0x80, (size_t)n); /* free */
        pool->objs = objs;
        pool->flags = flags;
        pool->size = n;
        pool->active = -1;
        if (len < (int)sizeof(line) - 64)
            len += wsprintfA(line + len, " %s %d->%d", POOL_NAMES[k], pi->orig, n);
    }
    line[len] = 0;
    if (!g_grown_log++) vcs_plugin_log(g_files.log_path, "pools grown:%s", len ? line : " (none)");
}

static void __fastcall pools_init_hook(void)
{
    g_pools_init();
    grow_pools();
}

/* ---------------- render lists ---------------- */
typedef struct { uint32_t rva; int rip_refs; int abs_refs; } RList;
static RList g_rlists[3];

static int relocate_list(uintptr_t base, size_t isz, uint32_t rva, uintptr_t newarr, int want_rip, int want_abs, int apply)
{
    uint8_t *img = (uint8_t *)base;
    int nrip = 0, nabs = 0;
    size_t lim = isz < 0x400000 ? isz : 0x400000;
    for (size_t i = 0x1000; i + 4 < lim; i++) {
        int32_t d = *(int32_t *)(img + i);
        /* lea r64, [rip+X] : 48/4C 8D modrm(00 reg 101) disp32 */
        if (base + i + 4 + d == base + rva && (img[i - 3] == 0x48 || img[i - 3] == 0x4C) && img[i - 2] == 0x8D &&
            (img[i - 1] & 0xC7) == 0x05) {
            if (apply) {
                int32_t nd = (int32_t)((intptr_t)newarr - (intptr_t)(base + i + 4));
                vcs_write_bytes(base + i, &nd, 4);
            }
            nrip++;
        } else if ((uint32_t)d == rva && (img[i - 1] & 0x07) != 0x05 && (img[i - 2] & 0xC7) == 0x84) {
            /* [reg + reg*8 + disp32] with the image base in a register */
            if (apply) {
                int32_t nd = (int32_t)((intptr_t)newarr - (intptr_t)base);
                vcs_write_bytes(base + i, &nd, 4);
            }
            nabs++;
        }
    }
    return nrip == want_rip && nabs == want_abs;
}

/* AddEntityToRenderList: three "mov [r8+rcx*8+arr], rdx ; inc ecx ; mov [count], ecx" blocks */
static const char *SIG_ADDENTITY =
    "48 83 79 58 00 48 8B D1 74 ?? 80 3D ?? ?? ?? ?? 00 74 ?? 8B 49 60 83 E1 07 8D 41 FE 83 F8 01 77";

static int setup_render_lists(uintptr_t base, int entries)
{
    uintptr_t hit;
    if (!vcs_find_pattern_image(base, SIG_ADDENTITY, &hit)) return 0;
    const uint8_t *p = (const uint8_t *)hit;
    /* typed list A @+0x2F, typed list B @+0x53, main list @+0x72 (each: 4x 89 54 C8 disp32 / 49 89 94 C8 disp32) */
    static const int offs[3] = { 0x33, 0x57, 0x76 };
    for (int k = 0; k < 3; k++) {
        if (p[offs[k] - 4] != 0x49 || p[offs[k] - 3] != 0x89 || p[offs[k] - 2] != 0x94 || p[offs[k] - 1] != 0xC8) return 0;
        g_rlists[k].rva = *(const uint32_t *)(p + offs[k]);
    }
    size_t isz = vcs_image_size(base);
    static const int want_rip[3] = { 5, 3, 3 };
    for (int k = 0; k < 3; k++)
        if (!relocate_list(base, isz, g_rlists[k].rva, 0, want_rip[k], 1, 0)) {
            vcs_plugin_log(g_files.log_path, "render list %d (+0x%x): unexpected references, left alone", k, g_rlists[k].rva);
            return 0;
        }
    size_t bytes = (size_t)entries * 8;
    uint8_t *mem = (uint8_t *)vcs_alloc_near(base, base, bytes * 3);
    if (!mem) return 0;
    intptr_t rel = (intptr_t)mem + (intptr_t)bytes * 3 - (intptr_t)base;
    if (rel > INT32_MAX || (intptr_t)mem - (intptr_t)base < INT32_MIN) return 0;
    memset(mem, 0, bytes * 3);
    for (int k = 0; k < 3; k++) relocate_list(base, isz, g_rlists[k].rva, (uintptr_t)(mem + bytes * k), want_rip[k], 1, 1);
    return 1;
}

/* ---------------- fast_fix2 (MSVC debug build, hash 0x4c051b2262126954) ----------------
 * Each pool is built by CPool<T>::CPool(this, size, name) with "mov edx, size": the sizes
 * are patched before the game creates the pools. The 3 render lists are only addressed
 * with "lea reg,[rip+list]" (7 / 5 / 6 sites in .text 0x3a3000-0xb1c000). */
#define HASH_FAST_FIX2 0x4c051b2262126954ULL
static const uint32_t FF2_POOL_SIZE_IMM[NPOOLS] = {
    0x64883e, 0x6488a1, 0x648904, 0x648967, 0x6489ca, 0x648a2d, 0x648a90, 0x648af3, 0x648b56, 0x648bb9, 0x648c1c,
};
static const int32_t FF2_POOL_ORIG[NPOOLS] = { 100000, 40000, 140, 110, 20000, 1, 1280, 30, 6000, 192, 8600 };

static int ff2_lea_refs(uintptr_t base, uint32_t rva, uintptr_t newarr, int apply)
{
    uint8_t *img = (uint8_t *)base;
    int n = 0;
    for (size_t i = 0x3a3003; i + 4 < 0xb1c000; i++) {
        if ((img[i - 3] != 0x48 && img[i - 3] != 0x4C) || img[i - 2] != 0x8D || (img[i - 1] & 0xC7) != 0x05) continue;
        if (base + i + 4 + *(int32_t *)(img + i) != base + rva) continue;
        if (apply) {
            int32_t nd = (int32_t)((intptr_t)newarr - (intptr_t)(base + i + 4));
            vcs_write_bytes(base + i, &nd, 4);
        }
        n++;
    }
    return n;
}

static int init_fast_fix2(uintptr_t base)
{
    int did = 0;
    if (*(void **)(base + 0x19b9360)) {
        vcs_plugin_log(g_files.log_path, "pools already created when the plugin loaded: pool sizes unchanged");
    } else {
        char line[1024]; int len = 0;
        for (int k = 0; k < NPOOLS; k++) {
            int v = vcs_cfg_get_int(g_files.cfg_path, "Limits", POOL_NAMES[k], POOL_DEFAULTS[k], 0, 2000000);
            uintptr_t imm = base + FF2_POOL_SIZE_IMM[k];
            if (*(uint8_t *)(imm - 1) != 0xBA || *(int32_t *)imm != FF2_POOL_ORIG[k]) {
                vcs_plugin_log(g_files.log_path, "pool %s: unexpected code, skipped", POOL_NAMES[k]);
                continue;
            }
            if (v <= FF2_POOL_ORIG[k]) continue;
            int32_t nv = v;
            if (vcs_write_bytes(imm, &nv, 4)) {
                did = 1;
                if (len < (int)sizeof(line) - 64) len += wsprintfA(line + len, " %s %d->%d", POOL_NAMES[k], FF2_POOL_ORIG[k], v);
            }
        }
        line[len] = 0;
        vcs_plugin_log(g_files.log_path, "pools (fast_fix2):%s", len ? line : " unchanged");
    }
    int vis = vcs_cfg_get_int(g_files.cfg_path, "Limits", "VisibleEntityPtrs", 16000, 0, 200000);
    if (vis > 2000) {
        static const uint32_t lists[3] = { 0x24fd880, 0x2501700, 0x24f9540 };
        static const int want[3] = { 7, 5, 6 };
        int ok = 1;
        for (int k = 0; k < 3; k++) if (ff2_lea_refs(base, lists[k], 0, 0) != want[k]) ok = 0;
        size_t bytes = (size_t)vis * 8;
        uint8_t *mem = ok ? (uint8_t *)vcs_alloc_near(base, base, bytes * 3) : NULL;
        if (mem && (intptr_t)mem + (intptr_t)bytes * 3 - (intptr_t)base < INT32_MAX) {
            memset(mem, 0, bytes * 3);
            for (int k = 0; k < 3; k++) ff2_lea_refs(base, lists[k], (uintptr_t)(mem + bytes * k), 1);
            vcs_plugin_log(g_files.log_path, "render lists: 3 x 2000 -> 3 x %d (fast_fix2)", vis);
            did = 1;
        } else {
            vcs_plugin_log(g_files.log_path, "render lists: not patched (fast_fix2)");
        }
    }
    return did;
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    uintptr_t base = ctx->base;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "limits");
    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[Limits]\r\n"
            "; taille des pools (0 = valeur du jeu). Valeurs du jeu entre parentheses.\r\n"
            "PtrNode=200000        ; (100000)\r\n"
            "EntryInfoNode=80000   ; (40000)\r\n"
            "Peds=280              ; (140) pietons simultanes\r\n"
            "Vehicles=220          ; (110) vehicules simultanes\r\n"
            "Buildings=40000       ; (20000)\r\n"
            "Treadables=0          ; (1)\r\n"
            "Objects=3000          ; (1280)\r\n"
            "Unknown30=0           ; (30)\r\n"
            "Dummys=12000          ; (6000)\r\n"
            "AudioScriptObj=0      ; (192)\r\n"
            "ColModel=0            ; (8600)\r\n"
            "; listes de rendu (entites visibles par image, jeu : 2000, sans controle de depassement)\r\n"
            "VisibleEntityPtrs=16000\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }

    if (ctx->binary_hash == HASH_FAST_FIX2) return init_fast_fix2(base);

    int did = 0;
    uintptr_t init;
    if (vcs_find_pattern_image(base, SIG_POOLS_INIT, &init) && (g_npools = parse_pools(init)) == NPOOLS) {
        const uint8_t *p = (const uint8_t *)init;
        g_new = (NewFn)(init + 0x14 + *(const int32_t *)(p + 0x10));
        g_pools_init = (VoidFn)init;
        int any = 0;
        for (int k = 0; k < NPOOLS; k++) {
            int v = vcs_cfg_get_int(g_files.cfg_path, "Limits", POOL_NAMES[k], POOL_DEFAULTS[k], 0, 2000000);
            g_pools[k].want = v > g_pools[k].orig ? v : 0;
            if (g_pools[k].want) any = 1;
        }
        if (any) {
            if (*g_pools[3].global) {
                vcs_plugin_log(g_files.log_path, "pools already created when the plugin loaded: pool sizes unchanged");
            } else {
                /* redirect every "call CPools::Initialise" */
                uint8_t *img = (uint8_t *)base;
                size_t isz = vcs_image_size(base), lim = isz < 0x400000 ? isz : 0x400000;
                uint8_t *stub = NULL;
                int hooked = 0;
                for (size_t i = 0x1000; i + 5 < lim; i++) {
                    if (img[i] != 0xE8 || base + i + 5 + *(int32_t *)(img + i + 1) != init) continue;
                    if (!stub) {
                        stub = (uint8_t *)vcs_alloc_near(base + i, base, 0x1000);
                        if (!stub) break;
                        static const uint8_t jmp[6] = { 0xFF, 0x25, 0, 0, 0, 0 };
                        memcpy(stub, jmp, 6);
                        *(void **)(stub + 6) = (void *)pools_init_hook;
                    }
                    int32_t rel = (int32_t)((intptr_t)stub - (intptr_t)(base + i + 5));
                    if (vcs_write_bytes(base + i + 1, &rel, 4)) hooked++;
                }
                vcs_plugin_log(g_files.log_path, "CPools::Initialise at +0x%llx hooked at %d call site(s)",
                               (unsigned long long)(init - base), hooked);
                if (hooked) did = 1;
            }
        }
    } else {
        vcs_plugin_log(g_files.log_path, "CPools::Initialise not found / not parsed (%d pools)", g_npools);
    }

    int vis = vcs_cfg_get_int(g_files.cfg_path, "Limits", "VisibleEntityPtrs", 16000, 0, 200000);
    if (vis > 2000) {
        if (setup_render_lists(base, vis)) {
            vcs_plugin_log(g_files.log_path, "render lists: 3 x 2000 -> 3 x %d (+0x%x +0x%x +0x%x)", vis,
                           g_rlists[0].rva, g_rlists[1].rva, g_rlists[2].rva);
            did = 1;
        } else {
            vcs_plugin_log(g_files.log_path, "render lists: not patched");
        }
    }
    return did;
}
