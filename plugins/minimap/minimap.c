/*
 * minimap.dll - rectangular radar (GTA V style) for the GTA VCS PC release build.
 *
 * What the game does (release build, RVAs for reference only, everything is found
 * by signature):
 *  - CRadar::TransformRadarPointToScreenSpace (0x11a0b0) maps radar space [-1,1]
 *    to the screen. The in-game branch is replaced by a call to radar_xform()
 *    below: isotropic scale, x range [-ratio, ratio], y range [-1, 1], with the
 *    point clamped to that rectangle (this also keeps blips on the border).
 *  - The map sections are clipped by ClipRadarPoly against 4 planes x=+-1, y=+-1
 *    (constants used only there): the x planes are moved to +-ratio.
 *  - DrawRadarMask draws 4 quarter-disc z masks to make the map round: its draw
 *    call is removed.
 *  - Blip code clamps points to the unit circle (LimitRadarPoint + 3 inlined
 *    copies): those clamps are skipped, radar_xform clamps to the rectangle.
 *  - CHud draws the "radardisc" ring sprite around the radar: that call is
 *    redirected to draw_frame(), which draws a thin border around the rectangle.
 *
 * Config: plugins/minimap.cfg
 *   [Minimap]
 *   ratio=1.6     ; width / height of the map
 *   size=1.0      ; height multiplier (1.0 = size of the original radar)
 *   border=1      ; 0 = no border
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "vcsplugin.h"

static VCSPluginFiles g_files;

static float g_ratio = 1.6f;
static float g_size = 1.0f;
static int g_border = 1;

/* game data */
static volatile int32_t *g_scr_w, *g_scr_h;
static volatile float *g_aspect;
static volatile uint8_t *g_round_flag;   /* 1: radar 82x82 units, 0: 94x76 */
static volatile uint8_t *g_scaley_flag;  /* ScaleY: 0 -> multiply by g_scaley_k */
static float g_scaley_k = 1.0f;
static float g_h_round = 82.0f, g_h_rect = 76.0f;

/* fast_fix2 build: aspect ratio and ScaleY are functions */
typedef float (__fastcall *FloatFn)(void);
typedef float (__fastcall *FloatFloatFn)(float);
static FloatFn g_aspect_fn;
static FloatFloatFn g_scaley_fn;
#define HASH_FAST_FIX2 0x4c051b2262126954ULL

typedef void (__fastcall *DrawRectFn)(const float *rect, const uint8_t *rgba);
static DrawRectFn g_draw_rect;

static const char *SIG_XF =
    "48 89 5C 24 08 57 48 83 EC 50 80 3D ?? ?? ?? ?? 00 48 8B DA 48 8B F9 0F 84 8D 00 00 00";
static const char *SIG_CLIP =
    "0F 28 05 ?? ?? ?? ?? 0F 11 44 24 28 0F 28 05 ?? ?? ?? ?? F3 0F 11 4C 24 78 0F 28 0D ?? ?? ?? ??";
static const char *SIG_MASK =
    "41 B8 08 00 00 00 48 8D 15 ?? ?? ?? ?? 41 8D 48 FD E8 ?? ?? ?? ?? 48 FF C6 48 83 FE 04";
static const char *SIG_DISC =
    "F3 0F 11 45 08 E8 ?? ?? ?? ?? 0F B6 05 ?? ?? ?? ?? 3C 02 74 05 E8";
static const char *SIG_CLAMP1 = "80 3D ?? ?? ?? ?? 00 75 21 41 0F 2F C7 76 1B";
static const char *SIG_CLAMP23 = "80 3D ?? ?? ?? ?? 00 75 25 45 0F 2F CA 76 1F";
static const char *SIG_CLAMP4 =
    "80 3D ?? ?? ?? ?? 00 75 22 F3 0F 10 0D ?? ?? ?? ?? 0F 2F C1 76 15";
/* CSprite2d::DrawRect(const CRect&, const CRGBA&) */
static const char *SIG_DRAWRECT =
    "40 53 48 83 EC 30 4C 8B CA 48 89 54 24 20 4C 8B C2 48 8B DA E8 ?? ?? ?? ?? 33 D2 8D 4A 01 E8";

static float scale_y(float v)
{
    if (g_scaley_fn) return g_scaley_fn(v);
    return (*g_scaley_flag) ? v : v * g_scaley_k;
}

/* Radar rectangle in pixels: left, top, unit (pixels per radar unit). */
static void radar_rect(float *left, float *top, float *unit)
{
    float W = (float)*g_scr_w, H = (float)*g_scr_h;
    float aspect = g_aspect_fn ? g_aspect_fn() : *g_aspect;
    if (aspect <= 0.1f) aspect = 4.0f / 3.0f;
    float hu = (*g_round_flag ? g_h_round : g_h_rect) * g_size;
    float hpx = scale_y(H * hu / 480.0f);
    *left = W * 50.0f / 640.0f * (4.0f / 3.0f) / aspect;
    *top = H - scale_y(H * (hu + 36.0f) / 480.0f);
    *unit = hpx * 0.5f;
}

/* Replacement of the in-game branch of TransformRadarPointToScreenSpace. */
static void __fastcall radar_xform(float *out, const float *in)
{
    float left, top, unit;
    float x = in[0], y = in[1];
    if (x > g_ratio) x = g_ratio;
    if (x < -g_ratio) x = -g_ratio;
    if (y > 1.0f) y = 1.0f;
    if (y < -1.0f) y = -1.0f;
    radar_rect(&left, &top, &unit);
    out[0] = left + (x + g_ratio) * unit;
    out[1] = top + (1.0f - y) * unit;
}

#include "gps.h"

/* Called instead of drawing the radardisc sprite (rcx=sprite, rdx=rect, r8=color). */
static void __fastcall draw_frame(void *sprite, float *rect, uint8_t *color)
{
    (void)sprite; (void)rect; (void)color;
    gps_draw();
    if (!g_border || !g_draw_rect) return;
    float left, top, unit;
    radar_rect(&left, &top, &unit);
    float x1 = left, x2 = left + 2.0f * g_ratio * unit;
    float y1 = top, y2 = top + 2.0f * unit;
    float t = unit * 0.035f;
    if (t < 2.0f) t = 2.0f;
    static const uint8_t black[4] = { 0, 0, 0, 255 };
    /* CRect layout as used by the game here: left, bottom(max y), right, top(min y) */
    float r[4];
    r[0] = x1 - t; r[1] = y1;     r[2] = x2 + t; r[3] = y1 - t; g_draw_rect(r, black); /* top */
    r[0] = x1 - t; r[1] = y2 + t; r[2] = x2 + t; r[3] = y2;     g_draw_rect(r, black); /* bottom */
    r[0] = x1 - t; r[1] = y2;     r[2] = x1;     r[3] = y1;     g_draw_rect(r, black); /* left */
    r[0] = x2;     r[1] = y2;     r[2] = x2 + t; r[3] = y1;     g_draw_rect(r, black); /* right */
}

static int find1(uintptr_t base, const char *sig, uintptr_t *out, const char *what)
{
    if (!vcs_find_pattern_image(base, sig, out)) {
        vcs_plugin_log(g_files.log_path, "ERROR: %s signature not found", what);
        return 0;
    }
    return 1;
}

static int patch_byte(uintptr_t addr, uint8_t expect, uint8_t value)
{
    if (*(volatile uint8_t *)addr != expect) return 0;
    return vcs_write_bytes(addr, &value, 1);
}

static int expect(uintptr_t a, const char *bytes, size_t n, const char *what)
{
    if (memcmp((const void *)a, bytes, n) == 0) return 1;
    vcs_plugin_log(g_files.log_path, "ERROR: fast_fix2 %s: unexpected bytes, nothing patched", what);
    return 0;
}

static void make_thunk(uintptr_t at, uintptr_t fn)
{
    uint8_t code[12];
    code[0] = 0x48; code[1] = 0xB8; memcpy(code + 2, &fn, 8);
    code[10] = 0xFF; code[11] = 0xE0;
    vcs_write_bytes(at, code, sizeof(code));
}

static int redirect_call(uintptr_t call, uintptr_t to)
{
    int32_t rel = (int32_t)(to - (call + 5));
    return vcs_write_bytes(call + 1, &rel, 4);
}

/* fast_fix2 (MSVC debug build, hash 0x4c051b2262126954): fixed RVAs */
static int init_fast_fix2(uintptr_t base)
{
    uintptr_t xf = base + 0x659d40, br = base + 0x659e1e, epi = base + 0x65a047;
    uintptr_t disc = base + 0x7f76df, mask = base + 0x652ced, menu = base + 0x61e17b;
    uintptr_t clamp = base + 0x655d4e, clip1 = base + 0x64c7be, clip2 = base + 0x64c7da;
    if (!expect(xf, "\x48\x89\x54\x24\x10\x48\x89\x4C\x24\x08\x55\x57\x48\x81\xEC\x08\x01\x00\x00", 19, "radar transform") ||
        !expect(br, "\x0F\xB6\x05", 3, "transform branch") ||
        !expect(epi, "\x48\x8D\xA5\xE8\x00\x00\x00\x5F\x5D\xC3", 10, "transform epilogue") ||
        !expect(disc, "\xE8", 1, "radar disc") || !expect(mask, "\xE8", 1, "radar mask") ||
        !expect(menu, "\xE8", 1, "menu blips") || !expect(clamp, "\x76", 1, "blip clamp") ||
        !expect(clip1, "\xF3\x0F\x10\x1D", 4, "clip plane 1") || !expect(clip2, "\xF3\x0F\x10\x1D", 4, "clip plane 2"))
        return 0;
    g_round_flag = (volatile uint8_t *)(base + 0xcb2851);
    g_scr_w = (volatile int32_t *)(base + 0x2549958);
    g_scr_h = (volatile int32_t *)(base + 0x254995c);
    g_aspect_fn = (FloatFn)(base + 0x4572f0);
    g_scaley_fn = (FloatFloatFn)(base + 0x7cc980);
    g_h_round = 82.0f; g_h_rect = 76.0f;
    g_draw_rect = (DrawRectFn)(base + 0x84f140);
    g_menu_flag = (volatile uint8_t *)(base + 0x19b5f31);

    int ok = 1;
    /* 1. in-game branch -> radar_xform(out=[rbp+0x100], in=[rbp+0x108]), then epilogue */
    {
        uint8_t code[40];
        int n = 0;
        uintptr_t fn = (uintptr_t)&radar_xform;
        static const uint8_t ld[] = { 0x48, 0x8B, 0x8D, 0x00, 0x01, 0x00, 0x00,   /* mov rcx,[rbp+100] */
                                      0x48, 0x8B, 0x95, 0x08, 0x01, 0x00, 0x00 }; /* mov rdx,[rbp+108] */
        memcpy(code, ld, sizeof(ld)); n = sizeof(ld);
        code[n++] = 0x48; code[n++] = 0xB8; memcpy(code + n, &fn, 8); n += 8;
        code[n++] = 0xFF; code[n++] = 0xD0;
        code[n++] = 0xE9;
        { int32_t rel = (int32_t)(epi - (br + n + 4)); memcpy(code + n, &rel, 4); n += 4; }
        ok &= vcs_write_bytes(br, code, (size_t)n);
    }
    /* dead code of the old branch now holds: thunks at +0x30/+0x40, the ratio float at +0x50 */
    uintptr_t th_disc = br + 0x30, th_menu = br + 0x40, fratio = br + 0x50;
    make_thunk(th_disc, (uintptr_t)&draw_frame);
    ok &= redirect_call(disc, th_disc);
    /* 3. clip planes x<=ratio and x>=-ratio: their c term now reads our float */
    ok &= vcs_write_bytes(fratio, &g_ratio, 4);
    {
        int32_t d1 = (int32_t)(fratio - (clip1 + 8)), d2 = (int32_t)(fratio - (clip2 + 8));
        ok &= vcs_write_bytes(clip1 + 4, &d1, 4);
        ok &= vcs_write_bytes(clip2 + 4, &d2, 4);
    }
    /* 4. round mask: nop the render call */
    {
        static const uint8_t nop5[5] = { 0x0F, 0x1F, 0x44, 0x00, 0x00 };
        ok &= vcs_write_bytes(mask, nop5, 5);
    }
    /* 5. LimitRadarPoint: no clamp to the unit circle */
    ok &= patch_byte(clamp, 0x76, 0xEB);
    vcs_plugin_log(g_files.log_path, "minimap %s (fast_fix2): ratio=%.2f size=%.2f border=%d",
                   ok ? "OK" : "PARTIAL", g_ratio, g_size, g_border);

    if (g_gps && !gps_init_ff2(base)) { g_gps = 0; vcs_plugin_log(g_files.log_path, "gps disabled"); }
    if (g_gps) {
        g_draw_blips = (VoidFn)(base + 0x64d500);
        g_xf_game = (XformFn)xf;
        make_thunk(th_menu, (uintptr_t)&menu_draw_blips);
        if (redirect_call(menu, th_menu)) vcs_plugin_log(g_files.log_path, "gps menu map OK");
    }
    return 1;
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    if (!ctx || ctx->api_version < 3) return 0;
    uintptr_t base = ctx->base;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "minimap");
    DeleteFileA(g_files.log_path);
    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[Minimap]\r\n"
            "; largeur / hauteur de la minimap (1.0 = carre, GTA V ~ 1.6)\r\n"
            "ratio=1.6\r\n"
            "; taille (hauteur) par rapport au radar d'origine\r\n"
            "size=1.0\r\n"
            "; cadre noir autour de la carte (1 = oui, 0 = non)\r\n"
            "border=1\r\n"

            "; GPS: trace l'itineraire vers le waypoint / la mission (1 = oui)\r\n"

            "gps=1\r\n"

            "; epaisseur du trait GPS\r\n"

            "gps_width=1.0\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }
    g_ratio = vcs_cfg_get_float(g_files.cfg_path, "Minimap", "ratio", 1.6f, 1.0f, 2.5f);
    g_size = vcs_cfg_get_float(g_files.cfg_path, "Minimap", "size", 1.0f, 0.5f, 2.0f);
    g_border = vcs_cfg_get_int(g_files.cfg_path, "Minimap", "border", 1, 0, 1);
    g_gps = vcs_cfg_get_int(g_files.cfg_path, "Minimap", "gps", 1, 0, 1);
    g_gps_width = vcs_cfg_get_float(g_files.cfg_path, "Minimap", "gps_width", 1.0f, 0.3f, 4.0f);

    if (ctx->binary_hash == HASH_FAST_FIX2) return init_fast_fix2(base);

    /* ---- locate everything first, patch nothing until all is found ---- */
    uintptr_t xf, clip, mask, disc, c1, c4, c2 = 0, c3 = 0, drawrect;
    if (!find1(base, SIG_XF, &xf, "radar transform")) return 0;
    if (!find1(base, SIG_CLIP, &clip, "radar clip planes")) return 0;
    if (!find1(base, SIG_MASK, &mask, "radar mask")) return 0;
    if (!find1(base, SIG_DISC, &disc, "radar disc")) return 0;
    if (!find1(base, SIG_CLAMP1, &c1, "blip clamp 1")) return 0;
    if (!find1(base, SIG_CLAMP4, &c4, "blip clamp 4")) return 0;
    if (!find1(base, SIG_DRAWRECT, &drawrect, "DrawRect")) return 0;
    {
        uintptr_t two[4];
        if (vcs_find_pattern_image_all(base, SIG_CLAMP23, two, 4) != 2) {
            vcs_plugin_log(g_files.log_path, "ERROR: blip clamps 2/3 not found exactly twice");
            return 0;
        }
        c2 = two[0]; c3 = two[1];
    }

    /* expected layout of the transform function */
    static const uint8_t branch_head[] = { 0x80, 0x3D };
    static const uint8_t epilogue[] = { 0x48, 0x8B, 0x5C, 0x24, 0x60, 0x48, 0x83, 0xC4, 0x50, 0x5F, 0xC3 };
    uintptr_t br = xf + 0xAA, epi = xf + 0x1D4, thunk = xf + 0xD0;
    if (memcmp((void *)br, branch_head, 2) || memcmp((void *)epi, epilogue, sizeof(epilogue))) {
        vcs_plugin_log(g_files.log_path, "ERROR: radar transform layout differs, nothing patched");
        return 0;
    }
    /* game variables, resolved from the in-game branch before it is replaced */
    g_round_flag = (volatile uint8_t *)vcs_resolve_rip32(xf + 0xAA, 7, 2);
    g_h_round = *(float *)vcs_resolve_rip32(xf + 0xBC, 9, 5);
    g_scr_w = (volatile int32_t *)vcs_resolve_rip32(xf + 0xE7, 8, 4);
    g_aspect = (volatile float *)vcs_resolve_rip32(xf + 0x127, 8, 4);
    g_h_rect = *(float *)vcs_resolve_rip32(xf + 0x154, 9, 5);
    g_scr_h = (volatile int32_t *)vcs_resolve_rip32(xf + 0x16C, 8, 4);
    uintptr_t scaley = vcs_resolve_rip32(xf + 0x180, 5, 1);
    if (*(uint8_t *)scaley != 0x80 || *(uint8_t *)(scaley + 9) != 0xF3) {
        vcs_plugin_log(g_files.log_path, "ERROR: ScaleY layout differs, nothing patched");
        return 0;
    }
    g_scaley_flag = (volatile uint8_t *)vcs_resolve_rip32(scaley, 7, 2);
    g_scaley_k = *(float *)vcs_resolve_rip32(scaley + 9, 8, 4);
    g_draw_rect = (DrawRectFn)drawrect;
    if (g_h_round < 40.0f || g_h_round > 200.0f || g_h_rect < 40.0f || g_h_rect > 200.0f) {
        vcs_plugin_log(g_files.log_path, "ERROR: radar size constants look wrong (%.1f / %.1f)", g_h_round, g_h_rect);
        return 0;
    }

    /* ---- patches ---- */
    int ok = 1;
    /* 1. in-game branch of the transform -> radar_xform(rdi=out, rbx=in), then epilogue */
    {
        uint8_t code[32];
        int n = 0;
        uintptr_t fn = (uintptr_t)&radar_xform;
        code[n++] = 0x48; code[n++] = 0x89; code[n++] = 0xF9;           /* mov rcx,rdi */
        code[n++] = 0x48; code[n++] = 0x89; code[n++] = 0xDA;           /* mov rdx,rbx */
        code[n++] = 0x48; code[n++] = 0xB8; memcpy(code + n, &fn, 8); n += 8; /* mov rax,fn */
        code[n++] = 0xFF; code[n++] = 0xD0;                             /* call rax */
        code[n++] = 0xE9;                                               /* jmp epilogue */
        { int32_t rel = (int32_t)(epi - (br + n + 4)); memcpy(code + n, &rel, 4); n += 4; }
        ok &= vcs_write_bytes(br, code, (size_t)n);
    }
    /* 2. thunk in the now dead code, for the disc call: mov rax,draw_frame ; jmp rax */
    {
        uint8_t code[12];
        uintptr_t fn = (uintptr_t)&draw_frame;
        code[0] = 0x48; code[1] = 0xB8; memcpy(code + 2, &fn, 8);
        code[10] = 0xFF; code[11] = 0xE0;
        ok &= vcs_write_bytes(thunk, code, sizeof(code));
        uintptr_t call = disc + 5;
        int32_t rel = (int32_t)(thunk - (call + 5));
        ok &= vcs_write_bytes(call + 1, &rel, 4);
    }
    /* 3. clip planes x = +-ratio */
    {
        float *p0 = (float *)vcs_resolve_rip32(clip, 7, 3);       /* (-1, 0, c, ...) */
        float *p1 = (float *)vcs_resolve_rip32(clip + 0x19, 7, 3); /* (0, c, 0, -1) */
        if (p0[2] == 1.0f && p1[1] == 1.0f) {
            ok &= vcs_write_bytes((uintptr_t)&p0[2], &g_ratio, 4);
            ok &= vcs_write_bytes((uintptr_t)&p1[1], &g_ratio, 4);
        } else {
            vcs_plugin_log(g_files.log_path, "clip planes: unexpected values, skipped");
        }
    }
    /* 4. remove the round mask: nop the draw call */
    {
        static const uint8_t nop5[5] = { 0x0F, 0x1F, 0x44, 0x00, 0x00 };
        ok &= vcs_write_bytes(mask + 17, nop5, 5);
    }
    /* 5. skip the unit-circle clamps (jbe -> jmp) */
    ok &= patch_byte(c1 + 13, 0x76, 0xEB);
    ok &= patch_byte(c2 + 13, 0x76, 0xEB);
    ok &= patch_byte(c3 + 13, 0x76, 0xEB);
    ok &= patch_byte(c4 + 20, 0x76, 0xEB);

    vcs_plugin_log(g_files.log_path,
                   "minimap %s: ratio=%.2f size=%.2f border=%d | xform=+0x%llx disc=+0x%llx mask=+0x%llx "
                   "radar h=%.0f/%.0f scaleY k=%.4f",
                   ok ? "OK" : "PARTIAL", g_ratio, g_size, g_border,
                   (unsigned long long)(xf - base), (unsigned long long)(disc - base),
                   (unsigned long long)(mask - base), g_h_round, g_h_rect, g_scaley_k);
    if (g_gps && !gps_init(base)) { g_gps = 0; vcs_plugin_log(g_files.log_path, "gps disabled"); }
    /* GPS on the pause-menu map: DrawBlips call of the frontend -> thunk at xf+0xE0 -> menu_draw_blips */
    if (g_gps) {
        uintptr_t mb;
        if (vcs_find_pattern_image(base, SIG_MENU_BLIPS, &mb)) {
            uintptr_t call = mb + 17;
            g_draw_blips = (VoidFn)vcs_resolve_rip32(call, 5, 1);
            g_menu_flag = (volatile uint8_t *)vcs_resolve_rip32(xf + 0x0A, 7, 2);
            g_xf_game = (XformFn)xf;
            uint8_t code[12];
            uintptr_t fn = (uintptr_t)&menu_draw_blips, th = xf + 0xE0;
            code[0] = 0x48; code[1] = 0xB8; memcpy(code + 2, &fn, 8);
            code[10] = 0xFF; code[11] = 0xE0;
            int32_t rel = (int32_t)(th - (call + 5));
            if (vcs_write_bytes(th, code, sizeof(code)) && vcs_write_bytes(call + 1, &rel, 4))
                vcs_plugin_log(g_files.log_path, "gps menu map OK: blips=+0x%llx", (unsigned long long)((uintptr_t)g_draw_blips - base));
        } else {
            vcs_plugin_log(g_files.log_path, "gps menu map: signature not found");
        }
    }
    /* stay loaded once anything was patched: the game now calls into this DLL */
    return 1;
}
