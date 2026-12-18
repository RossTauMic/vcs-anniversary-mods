/*
 * density.dll - more pedestrians and traffic.
 *
 * Applies SET_PED_DENSITY_MULTIPLIER / SET_CAR_DENSITY_MULTIPLIER through the
 * scripting API (executed on the game thread). Missions are respected: when a
 * mission sets its own value (e.g. 0 during a cutscene) it is left alone; the mod
 * value comes back as soon as the game returns to the default (1.0).
 *
 * Config: plugins/density.cfg
 *   [Density]
 *   ped=3.0     ; 0.0 - 10.0, game default 1.0
 *   car=3.0
 */
#include <windows.h>
#include <math.h>
#include "vcsplugin.h"
#include "vcsopcode.h"

static VCSPluginFiles g_files;
static uintptr_t g_base;
static int g_ff2; /* fast_fix2 (debug build): fixed RVAs instead of signatures */
#define HASH_FAST_FIX2 0x4c051b2262126954ULL

typedef struct DensityChannel {
    const char *name;
    const VCSScriptCommand *cmd;
    uint16_t opcode;
    float target;
    float *global;
    int pending;
    float last_seen;
    int applied_once;
} DensityChannel;

static DensityChannel g_ch[2] = {
    { "ped", &scm_set_ped_density_multiplier, 0x0264, 3.0f, NULL, 0, -1.0f, 0 },
    { "car", &scm_set_car_density_multiplier, 0x0125, 3.0f, NULL, 0, -1.0f, 0 },
};

static int near_equal(float a, float b) { return fabsf(a - b) < 0.0005f; }

/*
 * Ped model variety. CStreaming::StreamZoneModels keeps only 8 of the 16 models of
 * the zone's ped group loaded, and swaps one every 300 frames. Raise both.
 * All patches are applied or none (the first ones are checked before writing).
 */
static void ped_variety(int models, int swap_frames)
{
    /* rva: fast_fix2 address of the immediate (the signature is used on the release build) */
    struct { const char *what, *sig; int off, size; uint32_t expect, value; uintptr_t rva; } p[] = {
        { "init loop count",   "83 FB 08 7C A0 B8 2C 01 00 00 C7 05 ?? ?? ?? ?? 08 00 00 00", 2, 1, 8, (uint32_t)models, 0x67a4a5 },
        { "init loaded count", "83 FB 08 7C A0 B8 2C 01 00 00 C7 05 ?? ?? ?? ?? 08 00 00 00", 16, 4, 8, (uint32_t)models, 0x67a533 },
        { "init swap timer",   "83 FB 08 7C A0 B8 2C 01 00 00 C7 05 ?? ?? ?? ?? 08 00 00 00", 6, 4, 300, (uint32_t)swap_frames, 0x67a53d },
        { "swap check 1",      "83 3D ?? ?? ?? ?? 08 0F 8D ?? ?? ?? ?? F3 0F 10 35", 6, 1, 8, (uint32_t)models, 0x67a61e },
        { "swap check 2",      "83 3D ?? ?? ?? ?? 08 75 15 48 63 C3", 6, 1, 8, (uint32_t)models, 0x67a64d },
        { "swap check 3",      "8B 05 ?? ?? ?? ?? 83 F8 08 0F 85", 8, 1, 8, (uint32_t)models, 0x67a711 },
        { "swap timer",        "FF C0 89 05 ?? ?? ?? ?? B8 2C 01 00 00 89 05", 9, 4, 300, (uint32_t)swap_frames, 0x67a7a1 },
        { "streaming init",    "89 2D ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 08 00 00 00", 12, 4, 8, (uint32_t)models, 0x6734bf },
    };
    const int n = (int)(sizeof(p) / sizeof(p[0]));
    uintptr_t addr[16];
    /* locate and verify everything first (several patches share one signature) */
    for (int i = 0; i < n; i++) {
        uintptr_t hit = 0;
        uint32_t cur = 0;
        if (g_ff2) hit = g_base + p[i].rva - (uintptr_t)p[i].off;
        else if (!vcs_find_pattern_image(g_base, p[i].sig, &hit)) {
            vcs_plugin_log(g_files.log_path, "ped variety: '%s' not found, nothing patched", p[i].what);
            return;
        }
        addr[i] = hit + (uintptr_t)p[i].off;
        memcpy(&cur, (const void *)addr[i], (size_t)p[i].size);
        if (cur != p[i].expect) {
            vcs_plugin_log(g_files.log_path, "ped variety: '%s' has %u (expected %u), nothing patched",
                           p[i].what, cur, p[i].expect);
            return;
        }
    }
    int ok = 0;
    for (int i = 0; i < n; i++) {
        if (vcs_write_bytes(addr[i], &p[i].value, (size_t)p[i].size)) ok++;
        else vcs_plugin_log(g_files.log_path, "  %s: write failed", p[i].what);
    }
    vcs_plugin_log(g_files.log_path, "ped variety: %d/%d patches, %d ped models loaded at once (was 8), swap every %d frames (was 300)",
                   ok, n, models, swap_frames);
}

/*
 * Population caps (constants the game only reads):
 *  - peds: CPopulation "mov edi,[MaxPeds]; cmovne edi,[MaxPedsAlt]" -> 25 / 40 by default
 *  - cars: "add ecx,edx; cmp ecx,[MaxCarsInUse]; jge" -> 16 by default
 */
static void raise_caps(int ped_max, int car_max)
{
    uintptr_t hit = 0;
    if (g_ff2) {
        int32_t *cap = (int32_t *)(g_base + 0xcb22c4), *alt = (int32_t *)(g_base + 0xcb22c8);
        int32_t *ccap = (int32_t *)(g_base + 0xc9f578);
        vcs_plugin_log(g_files.log_path, "ped cap %d (alt %d) -> %d, car cap %d -> %d", *cap, *alt, ped_max, *ccap, car_max);
        if (*cap != 25 || *alt != 40 || *ccap != 16) {
            vcs_plugin_log(g_files.log_path, "caps: unexpected values, unchanged");
            return;
        }
        *cap = ped_max; *alt = ped_max; *ccap = car_max;
        return;
    }
    if (vcs_find_pattern_image(g_base, "8B 3D ?? ?? ?? ?? 0F 45 3D ?? ?? ?? ??", &hit)) {
        int32_t *cap = (int32_t *)vcs_resolve_rip32(hit, 6, 2);
        int32_t *alt = (int32_t *)vcs_resolve_rip32(hit + 6, 7, 3);
        vcs_plugin_log(g_files.log_path, "ped cap %d (alt %d) -> %d", *cap, *alt, ped_max);
        if (ped_max > *cap) *cap = ped_max;
        if (ped_max > *alt) *alt = ped_max;
    } else {
        vcs_plugin_log(g_files.log_path, "ped cap signature not found (cap unchanged)");
    }
    if (vcs_find_pattern_image(g_base, "03 CA 3B 0D ?? ?? ?? ?? 0F 8D", &hit)) {
        int32_t *cap = (int32_t *)vcs_resolve_rip32(hit + 2, 6, 2);
        vcs_plugin_log(g_files.log_path, "car cap %d -> %d", *cap, car_max);
        if (car_max > *cap) *cap = car_max;
    } else {
        vcs_plugin_log(g_files.log_path, "car cap signature not found (cap unchanged)");
    }
}

static void tick_channel(DensityChannel *c)
{
    float cur = *c->global;
    if (!near_equal(cur, c->last_seen)) {
        vcs_plugin_log(g_files.log_path, "%s multiplier is now %.3f", c->name, cur);
        c->last_seen = cur;
    }
    if (near_equal(cur, c->target)) {
        if (c->pending && !c->applied_once) {
            vcs_plugin_log(g_files.log_path, "%s: script command executed OK (scripting API works)", c->name);
            c->applied_once = 1;
        }
        c->pending = 0;
        return;
    }
    if (c->pending) {
        /* still queued: if a mission changed the value meanwhile, our queued command
           will overwrite it once; it is re-evaluated on the next ticks. */
        return;
    }
    if (near_equal(cur, 1.0f)) {
        if (vcs_script_command(c->cmd, (double)c->target)) {
            c->pending = 1;
        } else {
            vcs_plugin_log(g_files.log_path, "%s: could not queue script command", c->name);
        }
    }
    /* any other value = set by a mission: leave it */
}

static DWORD WINAPI worker(LPVOID arg)
{
    (void)arg;
    for (;;) {
        Sleep(1000);
        if (!vcs_script_space()) continue;
        for (int i = 0; i < 2; i++) tick_channel(&g_ch[i]);
    }
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    if (!ctx || ctx->api_version < 3) return 0;
    g_base = ctx->base;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "density");
    DeleteFileA(g_files.log_path);

    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[Density]\r\n"
            "; multiplicateurs de densite (jeu d'origine = 1.0, max 10.0)\r\n"
            "ped=3.0\r\n"
            "car=3.0\r\n"
            "; nombre maximum de pietons / vehicules en meme temps (jeu d'origine : 25 / 16)\r\n"
            "ped_max=40\r\n"
            "car_max=24\r\n"
            "; variete : modeles de pietons charges en meme temps (jeu d'origine : 8, max 16)\r\n"
            "ped_models=12\r\n"
            "; changement d'un modele toutes les N images (jeu d'origine : 300)\r\n"
            "ped_swap_frames=120\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }
    g_ch[0].target = vcs_cfg_get_float(g_files.cfg_path, "Density", "ped", 3.0f, 0.0f, 10.0f);
    g_ch[1].target = vcs_cfg_get_float(g_files.cfg_path, "Density", "car", 3.0f, 0.0f, 10.0f);
    int ped_max = vcs_cfg_get_int(g_files.cfg_path, "Density", "ped_max", 40, 10, 80);
    int car_max = vcs_cfg_get_int(g_files.cfg_path, "Density", "car_max", 24, 8, 48);
    int ped_models = vcs_cfg_get_int(g_files.cfg_path, "Density", "ped_models", 12, 8, 16);
    int ped_swap = vcs_cfg_get_int(g_files.cfg_path, "Density", "ped_swap_frames", 120, 30, 600);

    vcs_plugin_log(g_files.log_path, "density plugin: base=0x%llx hash=0x%016llx ped=%.2f car=%.2f",
                   (unsigned long long)g_base, (unsigned long long)ctx->binary_hash,
                   g_ch[0].target, g_ch[1].target);

    if (!vcs_script_init(g_base)) {
        vcs_plugin_log(g_files.log_path, "ERROR: scripting runtime not found in this gta_vcs.exe");
        return 0;
    }
    VCSScriptRuntime *rt = vcs_script_rt();
    vcs_plugin_log(g_files.log_path,
                   "scripting OK: ProcessOneCommand=+0x%llx Collect=+0x%llx GetVar=+0x%llx StartNew=+0x%llx ScriptSpace ptr=+0x%llx",
                   (unsigned long long)(rt->process_cmd_addr - g_base),
                   (unsigned long long)(rt->collect_params_addr - g_base),
                   (unsigned long long)(rt->get_var_ptr_addr - g_base),
                   (unsigned long long)(rt->start_new_addr - g_base),
                   (unsigned long long)(rt->scm_block_addr - g_base));

    g_ff2 = ctx->binary_hash == HASH_FAST_FIX2;
    for (int i = 0; i < 2; i++) {
        if (g_ff2) g_ch[i].global = (float *)(g_base + (i == 0 ? 0xcb22c0 : 0xc9f574));
        else g_ch[i].global = vcs_opcode_float_global(g_base, g_ch[i].opcode);
        if (!g_ch[i].global) {
            vcs_plugin_log(g_files.log_path, "ERROR: handler of opcode 0x%04x not found", g_ch[i].opcode);
            return 0;
        }
        vcs_plugin_log(g_files.log_path, "%s multiplier global at +0x%llx (current %.3f)", g_ch[i].name,
                       (unsigned long long)((uintptr_t)g_ch[i].global - g_base), *g_ch[i].global);
    }

    raise_caps(ped_max, car_max);
    if (ped_models != 8 || ped_swap != 300) ped_variety(ped_models, ped_swap);

    HANDLE th = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (!th) return 0;
    CloseHandle(th);
    return 1;
}
