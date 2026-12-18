/*
 * drawdistance.dll (release-build version) - pushes the "DISTANCE MODELES" setting
 * (CRenderer LOD distance scale) beyond the menu maximum of 1.8.
 *
 * The menu writes the scale to a global with "movss [rdi+28h],xmm0; mov rcx,rdi;
 * movss [lodScale],xmm0". The value is re-applied periodically because the menu and
 * the settings loader overwrite it.
 * The far clip (fog / end of view) comes from the timecyc (see neon_timecyc).
 *
 * Config: plugins/drawdistance.cfg
 *   [DrawDistance]
 *   scale=2.5     ; game menu range 0.925 - 1.8
 */
#include <windows.h>
#include "vcsplugin.h"

static VCSPluginFiles g_files;
static volatile float *g_lod;
static float g_scale = 2.5f;
static float g_spawn = 1.6f;

/*
 * Spawn distance. CCamera::Process stores GenerationDistMultiplier and derives
 * LODDistMultiplier from it:
 *   movss [rsi+0FCh],xmm10 ; mulss xmm10,[lodScale] ; movss [rbx],xmm10
 * Peds/cars creation and removal radii are multiplied by GenerationDistMultiplier.
 * The first 18 bytes are replaced by a jump to a stub that stores xmm10*spawn instead,
 * leaving the LOD multiplier as it was.
 */
static const char *SIG_GENDIST =
    "F3 44 0F 11 96 FC 00 00 00 F3 44 0F 59 15 ?? ?? ?? ?? F3 44 0F 11 13 48 8B 8E 78 08 00 00";

static int patch_spawn_distance(uintptr_t base, float mul)
{
    uintptr_t hit = 0;
    if (!vcs_find_pattern_image(base, SIG_GENDIST, &hit)) {
        vcs_plugin_log(g_files.log_path, "spawn distance: signature not found");
        return 0;
    }
    uintptr_t lod = vcs_resolve_rip32(hit + 9, 9, 5);
    uintptr_t back = hit + 18;
    unsigned char *st = (unsigned char *)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!st) return 0;
    unsigned char *c = st;
    /* movaps xmm0,xmm10 */
    *c++ = 0x41; *c++ = 0x0F; *c++ = 0x28; *c++ = 0xC2;
    /* mulss xmm0,[rip+disp] -> float at st+64 */
    *c++ = 0xF3; *c++ = 0x0F; *c++ = 0x59; *c++ = 0x05;
    { int32_t d = (int32_t)((st + 64) - (c + 4)); memcpy(c, &d, 4); c += 4; }
    /* movss [rsi+0FCh],xmm0 */
    *c++ = 0xF3; *c++ = 0x0F; *c++ = 0x11; *c++ = 0x86; *c++ = 0xFC; *c++ = 0; *c++ = 0; *c++ = 0;
    /* mov rax,imm64 (lodScale) ; mulss xmm10,[rax] */
    *c++ = 0x48; *c++ = 0xB8; memcpy(c, &lod, 8); c += 8;
    *c++ = 0xF3; *c++ = 0x44; *c++ = 0x0F; *c++ = 0x59; *c++ = 0x10;
    /* jmp [rip+0] ; dq back */
    *c++ = 0xFF; *c++ = 0x25; *c++ = 0; *c++ = 0; *c++ = 0; *c++ = 0;
    memcpy(c, &back, 8); c += 8;
    memcpy(st + 64, &mul, 4);
    FlushInstructionCache(GetCurrentProcess(), st, 128);

    unsigned char jmp[18];
    jmp[0] = 0xFF; jmp[1] = 0x25; jmp[2] = jmp[3] = jmp[4] = jmp[5] = 0;
    uintptr_t to = (uintptr_t)st;
    memcpy(jmp + 6, &to, 8);
    jmp[14] = jmp[15] = jmp[16] = jmp[17] = 0x90;
    if (!vcs_write_bytes(hit, jmp, sizeof(jmp))) return 0;
    vcs_plugin_log(g_files.log_path, "spawn distance x%.2f patched at +0x%llx (stub %p)",
                   mul, (unsigned long long)(hit - base), st);
    return 1;
}

/* ---- fast_fix2 (MSVC debug build, hash 0x4c051b2262126954): fixed RVAs ---- */
#define HASH_FAST_FIX2 0x4c051b2262126954ULL

/* CCamera::Process: movss xmm0,[rcx+0F8h] ; movss [rax+0FCh],xmm0 (GenerationDistMultiplier)
   -> stub stores xmm0*spawn, then returns to the LOD computation unchanged */
static int ff2_spawn_distance(uintptr_t base, float mul)
{
    uintptr_t hit = base + 0x5c7042, back = hit + 16;
    static const uint8_t expect[16] = { 0xF3, 0x0F, 0x10, 0x81, 0xF8, 0, 0, 0, 0xF3, 0x0F, 0x11, 0x80, 0xFC, 0, 0, 0 };
    if (memcmp((void *)hit, expect, 16)) { vcs_plugin_log(g_files.log_path, "spawn distance: unexpected bytes"); return 0; }
    unsigned char *st = (unsigned char *)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!st) return 0;
    unsigned char *c = st;
    memcpy(c, expect, 8); c += 8;                              /* movss xmm0,[rcx+0F8h] */
    *c++ = 0xF3; *c++ = 0x0F; *c++ = 0x59; *c++ = 0x05;        /* mulss xmm0,[rip+d] */
    { int32_t d = (int32_t)((st + 64) - (c + 4)); memcpy(c, &d, 4); c += 4; }
    memcpy(c, expect + 8, 8); c += 8;                          /* movss [rax+0FCh],xmm0 */
    *c++ = 0xFF; *c++ = 0x25; *c++ = 0; *c++ = 0; *c++ = 0; *c++ = 0;
    memcpy(c, &back, 8); c += 8;
    memcpy(st + 64, &mul, 4);
    FlushInstructionCache(GetCurrentProcess(), st, 128);
    unsigned char jmp[16];
    jmp[0] = 0xFF; jmp[1] = 0x25; jmp[2] = jmp[3] = jmp[4] = jmp[5] = 0;
    uintptr_t to = (uintptr_t)st;
    memcpy(jmp + 6, &to, 8);
    jmp[14] = jmp[15] = 0x90;
    if (!vcs_write_bytes(hit, jmp, sizeof(jmp))) return 0;
    vcs_plugin_log(g_files.log_path, "spawn distance x%.2f patched (fast_fix2)", mul);
    return 1;
}

/* renderer: every "300.0 * TheCamera.LODDistMultiplier" reads our constant instead */
static void ff2_detail_distance(uintptr_t base, float detail)
{
    static const uint32_t sites[] = { 0x6df575, 0x81e4bf, 0x81e51b, 0x81e57c, 0x81e5d8, 0x8209a3,
                                      0x8209ff, 0x820a60, 0x820abc, 0x820ea0, 0x8218b2 };
    uintptr_t c300 = base + 0xb3bfbc;
    if (*(float *)c300 != 300.0f) { vcs_plugin_log(g_files.log_path, "detail distance: constant differs"); return; }
    float *mine = (float *)vcs_alloc_near(base + sites[0], base, 0x1000);
    if (!mine) return;
    *mine = 300.0f * detail;
    int n = 0;
    for (size_t i = 0; i < sizeof(sites) / sizeof(sites[0]); i++) {
        uintptr_t at = base + sites[i];
        if (at + 4 + *(int32_t *)at != c300) continue;
        int32_t rel = (int32_t)((intptr_t)mine - (intptr_t)(at + 4));
        if (vcs_write_bytes(at, &rel, 4)) n++;
    }
    vcs_plugin_log(g_files.log_path, "detail distance x%.2f: %d/11 renderer sites patched (fast_fix2)", detail, n);
}

static DWORD WINAPI worker(LPVOID arg)
{
    (void)arg;
    int logs = 0;
    for (;;) {
        float cur = *g_lod;
        if (cur != g_scale) {
            if (logs < 10) {
                vcs_plugin_log(g_files.log_path, "lod scale %.3f -> %.3f", cur, g_scale);
                logs++;
            }
            *g_lod = g_scale;
        }
        Sleep(250);
    }
}

/* Project2DFX "DetailDistance": the renderer caps normal (non-LOD) objects at
 * 300 m x LODDistMultiplier. The 4 renderer uses of that shared 300.0 constant (the ones
 * next to a LODDistMultiplier read) are redirected to our own constant 300 x detail. */
static void patch_detail_distance(uintptr_t base, float detail)
{
    uintptr_t hit;
    if (!vcs_find_pattern_image(base, "48 83 EC 28 F3 0F 10 0D ?? ?? ?? ?? 4C 8B C9 F3 0F 59 0D ?? ?? ?? ?? 49 63 C0", &hit)) {
        vcs_plugin_log(g_files.log_path, "detail distance: signature not found");
        return;
    }
    uintptr_t lodmul = vcs_resolve_rip32(hit + 4, 8, 4);
    uintptr_t c300 = vcs_resolve_rip32(hit + 15, 8, 4);
    if (*(float *)c300 != 300.0f) { vcs_plugin_log(g_files.log_path, "detail distance: constant differs"); return; }
    float *mine = (float *)vcs_alloc_near(hit, base, 0x1000);
    if (!mine) return;
    *mine = 300.0f * detail;
    size_t size = vcs_image_size(base);
    uint8_t *img = (uint8_t *)base;
    int n = 0;
    for (size_t i = 0x1000; i + 4 < size && i < 0x400000; i++) {
        if (base + i + 4 + *(int32_t *)(img + i) != c300) continue;
        uint8_t modrm = img[i - 1], op = img[i - 2];
        if ((modrm & 0xC7) != 0x05 || img[i - 3] != 0x0F || (op != 0x10 && op != 0x59)) continue;
        int close_by = 0;
        for (size_t j = i - 0x60; j < i; j++)
            if (base + j + 4 + *(int32_t *)(img + j) == lodmul) { close_by = 1; break; }
        if (!close_by) continue;
        int32_t rel = (int32_t)((intptr_t)mine - (intptr_t)(base + i + 4));
        if (vcs_write_bytes(base + i, &rel, 4)) n++;
    }
    vcs_plugin_log(g_files.log_path, "detail distance x%.2f: %d renderer sites patched (expected 4)", detail, n);
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    if (!ctx || ctx->api_version < 3) return 0;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "drawdistance");
    DeleteFileA(g_files.log_path);
    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[DrawDistance]\r\n"
            "; distance d'affichage des modeles (menu du jeu : 0.925 a 1.8)\r\n"
            "scale=2.5\r\n"
            "; distance d'apparition des pietons / vehicules (jeu d'origine : 1.0)\r\n"
            "spawn=1.6\r\n"
            "; distance des objets detailles, non-LOD (jeu d'origine : 1.0)\r\n"
            "detail=2.0\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }
    g_scale = vcs_cfg_get_float(g_files.cfg_path, "DrawDistance", "scale", 2.5f, 0.5f, 6.0f);
    g_spawn = vcs_cfg_get_float(g_files.cfg_path, "DrawDistance", "spawn", 1.6f, 0.5f, 4.0f);
    float detail = vcs_cfg_get_float(g_files.cfg_path, "DrawDistance", "detail", 2.0f, 1.0f, 4.0f);
    int ff2 = ctx->binary_hash == HASH_FAST_FIX2;
    if (g_spawn != 1.0f) { if (ff2) ff2_spawn_distance(ctx->base, g_spawn); else patch_spawn_distance(ctx->base, g_spawn); }
    if (detail != 1.0f) { if (ff2) ff2_detail_distance(ctx->base, detail); else patch_detail_distance(ctx->base, detail); }

    uintptr_t hit = 0;
    if (ff2) g_lod = (volatile float *)(ctx->base + 0xcbafc8);
    else if (!vcs_find_pattern_image(ctx->base, "F3 0F 11 47 28 48 8B CF F3 0F 11 05 ?? ?? ?? ??", &hit)) {
        vcs_plugin_log(g_files.log_path, "ERROR: lod scale signature not found");
        return 0;
    } else g_lod = (volatile float *)vcs_resolve_rip32(hit + 8, 8, 4);
    if (!vcs_memory_readable((uintptr_t)g_lod, 4)) {
        vcs_plugin_log(g_files.log_path, "ERROR: lod scale address invalid");
        return 0;
    }
    vcs_plugin_log(g_files.log_path, "drawdistance: lod scale global at +0x%llx, current %.3f, target %.2f",
                   (unsigned long long)((uintptr_t)g_lod - ctx->base), *g_lod, g_scale);
    HANDLE th = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (!th) return 0;
    CloseHandle(th);
    return 1;
}
