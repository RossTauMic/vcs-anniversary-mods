/*
 * mousefix.dll - consistent mouse aiming for GTA VCS PC (fast_fix2 build).
 *
 * What the game does:
 *   - aiming camera modes (sniper, rocket launcher, M16/1st person aim...) multiply
 *     the mouse by -3 horizontally and by 4 vertically, and
 *   - the vertical mouse factor is "horizontal sensitivity + 0.0005", reset each
 *     time the menu slider moves.
 *   So vertical aim is 1.6x faster than horizontal at default sensitivity, and
 *   2x-3x faster at low sensitivity.
 *
 * What this plugin does:
 *   - the aim multipliers are read from this plugin's own floats (configurable),
 *     vertical = horizontal by default, like GTA San Andreas;
 *   - the vertical sensitivity is kept equal to the horizontal one (menu slider);
 *   - optional multiplier for the normal on-foot camera.
 *
 * Config: plugins/mousefix.cfg. Log: plugins/mousefix.log
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "vcsplugin.h"

#define HASH_FAST_FIX2 0x4c051b2262126954ULL

static VCSPluginFiles g_files;
static volatile float *g_accel_h, *g_accel_v;

typedef struct { uint32_t rva; int disp_off; int len; float orig; } Site;

/* "-3" (horizontal) and "4" (vertical) loads in the 4 aiming camera modes */
static const Site AIM_X[] = { {0x598148, 4, 8, -3.0f}, {0x5ac62f, 3, 7, -3.0f}, {0x5aed89, 3, 7, -3.0f}, {0x5aff21, 3, 7, -3.0f} };
static const Site AIM_Y[] = { {0x598160, 4, 8, 4.0f}, {0x5ac646, 4, 8, 4.0f}, {0x5aeda0, 4, 8, 4.0f}, {0x5aff38, 4, 8, 4.0f} };
/* on-foot follow camera: mouse Y * 2, mouse X * -2 (mulss) */
static const Site FOOT_Y = { 0x5a2d40, 4, 8, 2.0f };
static const Site FOOT_X = { 0x5a2d5c, 4, 8, -2.0f };

/* mouse follow camera, used on foot AND while aiming on foot: mouse X * -2.5, mouse Y * 4 */
static const Site FOLLOW_X = { 0x5a81df, 4, 8, -2.5f };
static const Site FOLLOW_Y = { 0x5a81fe, 4, 8, 4.0f };

/* same camera: while aiming, the FOV shrinks from 56 to 40 (32 when zoomed with next/previous weapon) */
static const Site FOV_AIM[3]  = { { 0x5a97e8, 3, 7, 40.0f }, { 0x5a9844, 4, 8, 40.0f }, { 0x5a998a, 4, 8, 40.0f } };
static const Site FOV_ZOOM[2] = { { 0x5a9809, 4, 8, 32.0f }, { 0x5a9823, 3, 7, 32.0f } };

/* Extra camera distance while aiming, eased in and out. Hooks the point right after the
   camera distance [rbp+0x54] is computed (collision checks come later); [rbp+4] = aiming.
   v[0] = wanted distance, v[1] = current, v[2] = easing per frame; code goes to t. */
static int patch_aim_distance(uintptr_t base, float *v, uint8_t *t)
{
    static const uint8_t old[7] = { 0x0F,0xB6,0x05,0x94,0xD3,0x3F,0x01 };
    uintptr_t at = base + 0x5a8c54;
    if (memcmp((void *)at, old, 7)) return 0;
    uint8_t *p = t;
#define B(...) do { const uint8_t x_[] = { __VA_ARGS__ }; memcpy(p, x_, sizeof x_); p += sizeof x_; } while (0)
#define REL(a) do { int32_t d_ = (int32_t)((intptr_t)(a) - (intptr_t)(p + 4)); memcpy(p, &d_, 4); p += 4; } while (0)
    B(0x0F,0x57,0xC9);                       /* xorps xmm1, xmm1        */
    B(0x80,0x7D,0x04,0x00);                  /* cmp byte [rbp+4], 0     */
    B(0x74,0x08);                            /* je +8                   */
    B(0xF3,0x0F,0x10,0x0D); REL(&v[0]);      /* movss xmm1, [wanted]    */
    B(0xF3,0x0F,0x10,0x05); REL(&v[1]);      /* movss xmm0, [current]   */
    B(0xF3,0x0F,0x5C,0xC8);                  /* subss xmm1, xmm0        */
    B(0xF3,0x0F,0x59,0x0D); REL(&v[2]);      /* mulss xmm1, [easing]    */
    B(0xF3,0x0F,0x58,0xC1);                  /* addss xmm0, xmm1        */
    B(0xF3,0x0F,0x11,0x05); REL(&v[1]);      /* movss [current], xmm0   */
    B(0xF3,0x0F,0x58,0x45,0x54);             /* addss xmm0, [rbp+0x54]  */
    B(0xF3,0x0F,0x11,0x45,0x54);             /* movss [rbp+0x54], xmm0  */
    B(0x0F,0xB6,0x05); REL(base + 0x19a5fef);/* original instruction    */
    B(0xE9); REL(at + 7);                    /* jmp back                */
#undef B
#undef REL
    uint8_t j[7] = { 0xE9, 0,0,0,0, 0x90,0x90 };
    int32_t d = (int32_t)((intptr_t)t - (intptr_t)(at + 5));
    memcpy(j + 1, &d, 4);
    return vcs_write_bytes(at, j, 7);
}

/* The port's free camera disables strafing (CPed::CanStrafeOrMouseControl returns 0) and
   PlayerControlZelda then stops the player when moving back or sideways while aiming with a
   gun flagged CANAIM_WITHARM (0x80). The patches below share one byte: 1 = strafing
   disabled (the port's default), 0 = the player is aiming or firing while moving, so
   strafing is allowed and the speed is kept. The byte goes back to 1 when he stops. */
static int patch_move_while_aiming(uintptr_t base, uint8_t *no_strafe)
{
    static const uint8_t old_ctl[11] = { 0x0F,0xB6,0x85,0x24,0x01,0x00,0x00, 0x85,0xC0, 0x74,0x32 };
    static const uint8_t old_can[11] = { 0x0F,0xB6,0x05,0x5A,0x79,0x59,0x00, 0x85,0xC0, 0x74,0x07 };
    /* "weapon has flag 0x80" test: je -> nops, so every gun counts as aiming */
    static const uint8_t old_flag[4] = { 0x85,0xC0, 0x74,0x6F };
    /* no movement key held: m_fMoveSpeed = 0 */
    static const uint8_t old_stop[18] = { 0x48,0x8B,0x85,0x80,0x02,0x00,0x00, 0x0F,0x57,0xC0,
                                          0xF3,0x0F,0x11,0x80,0xF8,0x07,0x00,0x00 };
    static const uint8_t nops[2] = { 0x90, 0x90 };
    uintptr_t ctl = base + 0x7ac793, can = base + 0x7081bf;
    uintptr_t flag = base + 0x7ac709, stop = base + 0x7ac83a;
    if (memcmp((void *)ctl, old_ctl, 11) || memcmp((void *)can, old_can, 11) ||
        memcmp((void *)flag, old_flag, 4) || memcmp((void *)stop, old_stop, 18)) return 0;
    *no_strafe = 1;
    /* al = "aiming" here: xor al,1 / mov [no_strafe],al / jmp to the normal speed code */
    uint8_t c[11] = { 0x34,0x01, 0x88,0x05,0,0,0,0, 0xEB,0x33, 0x90 };
    int32_t d = (int32_t)((intptr_t)no_strafe - (intptr_t)(ctl + 8));
    memcpy(c + 4, &d, 4);
    /* CanStrafeOrMouseControl: test our byte instead of the free camera flag */
    int32_t d2 = (int32_t)((intptr_t)no_strafe - (intptr_t)(can + 7));
    /* stop: original code + "no_strafe = 1", in the (executable) buffer after the byte */
    uint8_t *t = no_strafe + 16;
    memcpy(t, old_stop, 18);
    t[18] = 0xC6; t[19] = 0x05; t[24] = 1;                    /* mov byte [no_strafe], 1 */
    int32_t d3 = (int32_t)((intptr_t)no_strafe - (intptr_t)(t + 25));
    memcpy(t + 20, &d3, 4);
    t[25] = 0xE9;
    int32_t d4 = (int32_t)((intptr_t)(stop + 18) - (intptr_t)(t + 30));
    memcpy(t + 26, &d4, 4);
    uint8_t j[5] = { 0xE9 };
    int32_t d5 = (int32_t)((intptr_t)t - (intptr_t)(stop + 5));
    memcpy(j + 1, &d5, 4);
    if (!vcs_write_bytes(ctl, c, 11)) return 0;
    if (!vcs_write_bytes(stop, j, 5)) return 0;
    if (!vcs_write_bytes(flag + 2, nops, 2)) return 0;
    return vcs_write_bytes(can + 3, &d2, 4);
}

static int redirect(uintptr_t base, const Site *s, float *to)
{
    uintptr_t a = base + s->rva;
    int32_t d;
    memcpy(&d, (void *)(a + s->disp_off), 4);
    uintptr_t cur = a + s->len + d;
    float v;
    memcpy(&v, (void *)cur, 4);
    if (v != s->orig) {
        vcs_plugin_log(g_files.log_path, "ERROR: unexpected value at +0x%x (%g), skipped", s->rva, v);
        return 0;
    }
    intptr_t nd = (intptr_t)(uintptr_t)to - (intptr_t)(a + s->len);
    if (nd < INT32_MIN || nd > INT32_MAX) return 0;
    int32_t nd32 = (int32_t)nd;
    return vcs_write_bytes(a + s->disp_off, &nd32, 4);
}

static DWORD WINAPI sync_thread(LPVOID arg)
{
    (void)arg;
    for (;;) {
        float h = *g_accel_h;
        if (h > 0.0f && *g_accel_v != h) *g_accel_v = h;
        Sleep(100);
    }
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    if (!ctx || ctx->api_version < 3) return 0;
    uintptr_t b = ctx->base;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "mousefix");
    DeleteFileA(g_files.log_path);
    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[MouseFix]\r\n"
            "; vitesse horizontale de la visee (armes avec viseur), 1.0 = jeu d'origine\r\n"
            "aim_horizontal=1.0\r\n"
            "; vitesse verticale par rapport a l'horizontale, 1.0 = identique (comme San Andreas)\r\n"
            "; le jeu d'origine correspond a environ 1.6\r\n"
            "aim_vertical=1.0\r\n"
            "; vitesse de la camera a pied (hors visee), 1.0 = jeu d'origine\r\n"
            "on_foot=1.0\r\n"
            "; vitesse verticale a pied par rapport a l'horizontale, 1.0 = identique (jeu d'origine : 1.6)\r\n"
            "on_foot_vertical=1.0\r\n"
            "; 1 = reculer et marcher de cote en visant\r\n"
            "move_while_aiming=1\r\n"
            "; champ de vision en visant (20 a 56) : 56 = comme a pied, 40 = jeu d'origine (zoom)\r\n"
            "aim_fov=56\r\n"
            "; champ de vision en visant apres un zoom (jeu d'origine : 32)\r\n"
            "aim_fov_zoomed=40\r\n"
            "; recul supplementaire de la camera en visant, en metres (jeu d'origine : 0)\r\n"
            "aim_distance=0.5\r\n"
            "; 1 = sensibilite verticale du menu = horizontale (recommande)\r\n"
            "same_menu_sensitivity=1\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }
    float aim_h = vcs_cfg_get_float(g_files.cfg_path, "MouseFix", "aim_horizontal", 1.0f, 0.1f, 5.0f);
    float aim_v = vcs_cfg_get_float(g_files.cfg_path, "MouseFix", "aim_vertical", 1.0f, 0.1f, 5.0f);
    float foot = vcs_cfg_get_float(g_files.cfg_path, "MouseFix", "on_foot", 1.0f, 0.1f, 5.0f);
    float foot_v = vcs_cfg_get_float(g_files.cfg_path, "MouseFix", "on_foot_vertical", 1.0f, 0.1f, 5.0f);
    int move = vcs_cfg_get_int(g_files.cfg_path, "MouseFix", "move_while_aiming", 1, 0, 1);
    float fov = vcs_cfg_get_float(g_files.cfg_path, "MouseFix", "aim_fov", 56.0f, 20.0f, 56.0f);
    float fovz = vcs_cfg_get_float(g_files.cfg_path, "MouseFix", "aim_fov_zoomed", 40.0f, 10.0f, 56.0f);
    float dist = vcs_cfg_get_float(g_files.cfg_path, "MouseFix", "aim_distance", 0.5f, 0.0f, 5.0f);
    int same = vcs_cfg_get_int(g_files.cfg_path, "MouseFix", "same_menu_sensitivity", 1, 0, 1);

    if (ctx->binary_hash != HASH_FAST_FIX2) {
        vcs_plugin_log(g_files.log_path, "ERROR: this game build is not supported (fast_fix2 only)");
        return 0;
    }
    g_accel_h = (volatile float *)(b + 0x19a5f60);
    g_accel_v = (volatile float *)(b + 0x19a5f64);

    /* our multipliers, each in its own 16-byte slot (movups reads 16 bytes) */
    float *f = (float *)vcs_alloc_near(b + 0x598148, b, 512);
    if (!f) { vcs_plugin_log(g_files.log_path, "ERROR: no memory near the game"); return 0; }
    memset(f, 0, 512);
    f[0] = -3.0f * aim_h;
    f[4] = 3.0f * aim_h * aim_v;
    f[8] = 2.0f * foot * foot_v;
    f[12] = -2.0f * foot;
    f[16] = -2.5f * foot;
    f[20] = 2.5f * foot * foot_v;

    int n = 0;
    for (int i = 0; i < 4; i++) n += redirect(b, &AIM_X[i], &f[0]);
    for (int i = 0; i < 4; i++) n += redirect(b, &AIM_Y[i], &f[4]);
    n += redirect(b, &FOOT_Y, &f[8]);
    n += redirect(b, &FOOT_X, &f[12]);
    n += redirect(b, &FOLLOW_X, &f[16]);
    n += redirect(b, &FOLLOW_Y, &f[20]);
    f[40] = fov; f[41] = fovz; f[42] = dist; f[43] = 0.0f; f[44] = 0.15f;
    for (int i = 0; i < 3; i++) n += redirect(b, &FOV_AIM[i], &f[40]);
    for (int i = 0; i < 2; i++) n += redirect(b, &FOV_ZOOM[i], &f[41]);
    int far_ok = dist > 0.0f ? patch_aim_distance(b, &f[42], (uint8_t *)&f[64]) : 0;
    int moved = move ? patch_move_while_aiming(b, (uint8_t *)&f[24]) : 0;

    if (same) {
        HANDLE th = CreateThread(NULL, 0, sync_thread, NULL, 0, NULL);
        if (th) CloseHandle(th);
    }
    vcs_plugin_log(g_files.log_path,
                   "mousefix: %d/17 patches, aim x%.2f (vertical x%.2f of horizontal), on foot x%.2f (vertical x%.2f), same menu sensitivity %d, move while aiming %s, aim fov %.0f/%.0f, aim distance +%.2f %s",
                   n, aim_h, aim_v, foot, foot_v, same,
                   !move ? "off" : moved ? "OK" : "FAILED (unexpected code)",
                   fov, fovz, dist, dist <= 0.0f ? "off" : far_ok ? "OK" : "FAILED (unexpected code)");
    return n > 0;
}
