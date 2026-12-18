/*
 * lodlights.dll - Project2DFX-style LOD lights for the GTA VCS PC release build.
 *
 * Street lamps and other 2dfx lights of the map are visible as coronas from far
 * away at night, long before the lamp objects are streamed in.
 *
 * - plugins/lodlights.dat: world-space list of the map lights, generated from the
 *   game's own IDE (2dfx) and IPL files by _mods/lodlights/make_lodlights.py.
 * - The single call to CCoronas::Render is redirected to render_hook(), which draws
 *   the LOD lights with the game's sprite code (CSprite::CalcScreenCoors +
 *   CSprite::RenderOneXLUSprite, coronastar texture, additive blending, z test on)
 *   and then calls the original CCoronas::Render.
 * - The LOD corona fades in beyond the distance where the game draws the real one.
 *
 * Config: plugins/lodlights.cfg
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "vcsplugin.h"

static VCSPluginFiles g_files;

typedef struct {
    float x, y, z;
    uint8_t r, g, b, flash;
    float size, dist;
    float ground_z, pool_size, pool_int;
} LodLight;

static LodLight *g_lights;
static int g_count;

/* config */
static float g_max_dist = 1800.0f;
static float g_fade = 1.0f;
static float g_size_mult = 1.0f;
static float g_bright = 0.9f;
static int g_day = 0;
static int g_pools = 1;
static float g_pool_dist = 600.0f, g_pool_bright = 1.0f;

/* Im3D (librw) */
typedef struct { float x, y, z, nx, ny, nz; uint32_t col; float u, v; } Im3DVertex;
typedef void *(__fastcall *Im3DTransformFn)(void *verts, int n, void *mat, uint32_t flags);
typedef int(__fastcall *Im3DRenderIdxFn)(int prim, uint16_t *idx, int n);
typedef int(__fastcall *Im3DEndFn)(void);
static Im3DTransformFn g_im3d_transform;
static Im3DRenderIdxFn g_im3d_render_idx;
static Im3DEndFn g_im3d_end;
static void **g_shad_tex; /* gpShadowExplosionTex (shad_exp) */
#define POOL_BATCH 256
static Im3DVertex g_pv[POOL_BATCH * 4];
static uint16_t g_pi[POOL_BATCH * 6];


/* game */
typedef void(__fastcall *VoidFn)(void);
typedef char(__fastcall *CalcScreenFn)(const float *in, float *out, float *w, float *h, char farclip);
typedef void(__fastcall *RenderXLUFn)(float x, float y, float z, float w, float h, uint8_t r, uint8_t g,
                                      uint8_t b, int16_t intens, float recipz, uint8_t a);
typedef void(__fastcall *SetRSFn)(int state, uintptr_t value);
static VoidFn g_corona_render;
static CalcScreenFn g_calc_screen;
static RenderXLUFn g_render_xlu;
static SetRSFn g_set_rs;
static void **g_corona_tex;
static volatile uint8_t *g_hours, *g_minutes;
/* traffic lights (CTrafficLights::DisplayActualLight) */
static volatile uint32_t *g_time_ms;
static volatile float *g_wind;
static volatile uint8_t *g_all_green;
static int g_traffic = 1;

/* 0 green, 1 yellow, 2 red, 3 off - same as the game */
static int traffic_phase(int type)
{
    uint32_t t = *g_time_ms;
    if (*g_wind > 1.1f) return ((t & 0x400) | 0x200) >> 9;
    if (*g_all_green) return 0;
    t &= 0x3FFF;
    if (type == 1) return t < 5000 ? 0 : (t < 6000 ? 1 : 2);
    return t < 6000 ? 2 : (t < 11000 ? 0 : (t < 12000 ? 1 : 2));
}

static float night_factor(void)
{
    if (g_day) return 1.0f;
    float t = (float)*g_hours + (float)*g_minutes / 60.0f;
    if (t >= 20.0f || t < 6.0f) return 1.0f;
    if (t >= 19.0f) return t - 19.0f;       /* dusk: fade in */
    if (t < 7.0f) return 1.0f - (t - 6.0f);  /* dawn: fade out */
    return 0.0f;
}

static uint32_t g_rng = 12345;
static inline uint32_t rnd(void) { g_rng = g_rng * 1103515245u + 12345u; return g_rng >> 16; }

static volatile float *g_cam_pos;

static void flush_pools(int n)
{
    if (n <= 0) return;
    if (g_im3d_transform(g_pv, n * 4, NULL, 1)) {
        g_im3d_render_idx(3, g_pi, n * 6);
        g_im3d_end();
    }
}

/* light pools on the ground under distant lamps (Project2DFX DistantLightShadows) */
static void draw_pools(float nf)
{
    if (!g_pools || nf <= 0.0f || !g_shad_tex || !*g_shad_tex) return;
    g_set_rs(8, 0);
    g_set_rs(6, 1);
    g_set_rs(12, 1);
    g_set_rs(10, 2);
    g_set_rs(11, 2);
    g_set_rs(1, (uintptr_t)*(void **)*g_shad_tex);
    float cx = g_cam_pos[0], cy = g_cam_pos[1], cz = g_cam_pos[2];
    float maxd2 = g_pool_dist * g_pool_dist;
    for (int i = 0; i < g_count; i++) {
        LodLight *L = &g_lights[i];
        if (L->pool_size <= 0.0f || L->pool_int <= 0.0f || (L->flash & 0x80)) continue;
        float dx = L->x - cx, dy = L->y - cy, dz = L->ground_z - cz;
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > maxd2) continue;
        float d = sqrtf(d2);
        float fstart = 90.0f * g_fade, fend = 150.0f * g_fade; /* the game draws its own pools close by */
        if (d < fstart) continue;
        float a = nf * g_pool_bright * L->pool_int / 255.0f;
        if (d < fend) a *= (d - fstart) / (fend - fstart);
        if (d > g_pool_dist * 0.75f) a *= (g_pool_dist - d) / (g_pool_dist * 0.25f);
        if (a <= 0.004f) continue;
        if (a > 1.0f) a = 1.0f;
        /* flattened screen sprite: as wide as the pool, squashed by the viewing angle
         * (Im3D geometry was far too slow in this engine: 6 fps with ~1000 pools) */
        float h = L->pool_size * 0.7f;
        float in[3] = { L->x, L->y, L->ground_z + 0.2f }, out[3], w, hh;
        if (!g_calc_screen(in, out, &w, &hh, 0)) continue;
        float z = out[2];
        if (z <= 1.0f) continue;
        float sinp = -dz / d; /* camera above the ground -> > 0 */
        if (sinp < 0.04f) sinp = 0.04f;
        int intens = (int)(255.0f * a);
        g_render_xlu(out[0], out[1], z - 1.0f, h * w, h * hh * sinp, L->r, L->g, L->b, (int16_t)intens, 1.0f / z, 255);
    }
}

static void draw_lod_lights(void)
{
    float nf = night_factor();
    float tf = nf < 0.45f ? 0.45f : nf; /* traffic lights are lit day and night */
    int phase1 = g_traffic ? traffic_phase(1) : 3, phase2 = g_traffic ? traffic_phase(2) : 3;
    if (!g_count) return;
    draw_pools(nf);
    if (nf <= 0.0f && !g_traffic) return;
    void *tex = g_corona_tex[0];
    if (!tex) return;
    void *raster = *(void **)tex;
    g_set_rs(8, 0);          /* zwrite off */
    g_set_rs(6, 1);          /* ztest on */
    g_set_rs(12, 1);         /* vertex alpha */
    g_set_rs(10, 2);         /* src blend one */
    g_set_rs(11, 2);         /* dst blend one */
    g_set_rs(1, (uintptr_t)raster);
    for (int i = 0; i < g_count; i++) {
        LodLight *L = &g_lights[i];
        float lf = nf;
        if (L->flash & 0x80) {
            int ph = (L->flash & 4) ? phase2 : phase1;
            if ((L->flash & 3) != ph) continue;
            lf = tf;
        } else if (nf <= 0.0f) continue;
        float out[3], w, h;
        if (!g_calc_screen(&L->x, out, &w, &h, 0)) continue;
        float z = out[2];
        /* cross-fade with the game's own corona, which fades out between dist/2 and dist */
        float fstart = L->dist * 0.5f * g_fade, fend = L->dist * g_fade;
        if (z < fstart || z > g_max_dist) continue;
        float a = lf * g_bright;
        if (z < fend) a *= (z - fstart) / (fend - fstart);
        if (z > g_max_dist * 0.75f) a *= (g_max_dist - z) / (g_max_dist * 0.25f);
        if (L->flash == 3 && (rnd() & 15) == 0) continue;
        if (a <= 0.01f) continue;
        float grow = 1.0f + z / 250.0f;
        if (grow > 5.0f) grow = 5.0f;
        float base_size = L->size < 1.0f ? 1.0f : (L->size > 2.5f ? 2.5f : L->size);
        float s = base_size * g_size_mult * grow * ((L->flash & 0x80) ? 0.45f : 0.6f);
        if (s > 12.0f) s = 12.0f;
        int intens = (int)(255.0f * a);
        if (intens > 255) intens = 255;
        /* pull the sprite a bit towards the camera so it is not swallowed by its own lamp */
        float zz = z - (2.0f + z * 0.01f);
        g_render_xlu(out[0], out[1], zz, s * w, s * h, L->r, L->g, L->b, (int16_t)intens, 1.0f / z, 255);
    }
}

/* ---- Project2DFX "DistantTraffic": virtual cars with lights on the car path network ----
 * ThePaths (release build): nodes[] 20 bytes {+4 int16 x,y,z (1/8 m), +0xC int16 first link,
 * +0x10 numLinks & 0xF | 0x20 disabled, +0x11 bit0 water}, links int16 at +0x43238 (& 0x3FFF),
 * numCarNodes at +0x5C0AC. */
#define MAX_DCARS 2000
typedef struct { int16_t from, to; float t, speed, lane; } DCar;
static DCar g_dcars[MAX_DCARS];
static int g_ndcars = 0, g_dtraffic = 1, g_dtraffic_n = 600;
static float g_dtraffic_near = 180.0f, g_dtraffic_far = 1400.0f;
static uint8_t *g_paths;
static uint32_t g_last_ms;

static inline uint8_t *pnode(int i) { return g_paths + (size_t)i * 20; }
static inline float pn(int i, int k) { return (float)*(int16_t *)(pnode(i) + 4 + 2 * k) * 0.125f; }

static int pick_next(int from, int at, int ncar)
{
    uint8_t *n = pnode(at);
    int first = *(int16_t *)(n + 0xC), cnt = n[0x10] & 0x0F;
    if (cnt <= 0) return -1;
    int16_t *links = (int16_t *)(g_paths + 0x43238);
    int choice[16], m = 0;
    for (int k = 0; k < cnt && m < 16; k++) {
        int v = (uint16_t)links[first + k] & 0x3FFF;
        if (v >= ncar || v == from || (pnode(v)[0x10] & 0x20) || (pnode(v)[0x11] & 1)) continue; /* 0x11 bit0 = boat path */
        choice[m++] = v;
    }
    if (!m) return from; /* dead end: turn around */
    return choice[rnd() % (unsigned)m];
}

static void spawn_dcar(DCar *c, int ncar)
{
    for (int tries = 0; tries < 20; tries++) {
        int a = (int)(rnd() % (unsigned)ncar);
        uint8_t *n = pnode(a);
        if ((n[0x10] & 0x0F) == 0 || (n[0x10] & 0x20) || (n[0x11] & 1)) continue;
        int b = pick_next(-1, a, ncar);
        if (b < 0 || b == a) continue;
        c->from = (int16_t)a; c->to = (int16_t)b;
        c->t = (float)(rnd() % 1000) / 1000.0f;
        c->speed = 11.0f + (float)(rnd() % 100) * 0.09f; /* 40 - 72 km/h */
        c->lane = 2.2f + (float)(rnd() % 100) * 0.02f;
        return;
    }
    c->from = c->to = -1;
}

static void draw_distant_traffic(float nf)
{
    if (!g_dtraffic || !g_paths || nf <= 0.0f) return;
    int ncar = *(int32_t *)(g_paths + 0x5C0AC);
    if (ncar <= 1 || ncar > 0x3FFF) return;
    uint32_t now = *g_time_ms;
    float dt = (float)(now - g_last_ms) * 0.001f;
    g_last_ms = now;
    if (dt < 0.0f || dt > 0.5f) dt = 0.0f; /* pause / load */
    if (g_ndcars != g_dtraffic_n) {
        for (int i = g_ndcars; i < g_dtraffic_n; i++) spawn_dcar(&g_dcars[i], ncar);
        g_ndcars = g_dtraffic_n;
    }
    void *tex = g_corona_tex[0];
    if (!tex) return;
    g_set_rs(8, 0); g_set_rs(6, 1); g_set_rs(12, 1); g_set_rs(10, 2); g_set_rs(11, 2);
    g_set_rs(1, (uintptr_t)*(void **)tex);
    for (int i = 0; i < g_ndcars; i++) {
        DCar *c = &g_dcars[i];
        if (c->from < 0 || c->from >= ncar || c->to < 0 || c->to >= ncar) { spawn_dcar(c, ncar); continue; }
        float ax = pn(c->from, 0), ay = pn(c->from, 1), az = pn(c->from, 2);
        float bx = pn(c->to, 0), by = pn(c->to, 1), bz = pn(c->to, 2);
        float dx = bx - ax, dy = by - ay, dz = bz - az;
        float len = sqrtf(dx * dx + dy * dy + dz * dz);
        if (len < 0.5f) { spawn_dcar(c, ncar); continue; }
        c->t += c->speed * dt / len;
        while (c->t >= 1.0f) {
            int nx = pick_next(c->from, c->to, ncar);
            if (nx < 0) { spawn_dcar(c, ncar); break; }
            c->t -= 1.0f;
            c->from = c->to; c->to = (int16_t)nx;
            ax = bx; ay = by; az = bz;
            bx = pn(c->to, 0); by = pn(c->to, 1); bz = pn(c->to, 2);
            dx = bx - ax; dy = by - ay; dz = bz - az;
            len = sqrtf(dx * dx + dy * dy + dz * dz);
            if (len < 0.5f) { spawn_dcar(c, ncar); break; }
        }
        if (c->from < 0) continue;
        float fx = dx / len, fy = dy / len;
        float rx = fy, ry = -fx; /* right of travel direction: drive on the right */
        float px = ax + dx * c->t + rx * c->lane, py = ay + dy * c->t + ry * c->lane, pz = az + dz * c->t + 0.8f;
        float cx = px - g_cam_pos[0], cy = py - g_cam_pos[1], cz = pz - g_cam_pos[2];
        float d2 = cx * cx + cy * cy + cz * cz;
        if (d2 < g_dtraffic_near * g_dtraffic_near || d2 > g_dtraffic_far * g_dtraffic_far) continue;
        float d = sqrtf(d2);
        float a = nf * g_bright;
        float fin = g_dtraffic_near * 1.6f;
        if (d < fin) a *= (d - g_dtraffic_near) / (fin - g_dtraffic_near);
        if (d > g_dtraffic_far * 0.75f) a *= (g_dtraffic_far - d) / (g_dtraffic_far * 0.25f);
        if (a <= 0.01f) continue;
        /* towards the camera: white headlights at the front, else red tail lights at the back */
        int towards = (fx * cx + fy * cy) < 0.0f;
        float ox = towards ? fx * 2.2f : -fx * 2.2f, oy = towards ? fy * 2.2f : -fy * 2.2f;
        uint8_t r = 255, g = towards ? 245 : 20, b = towards ? 220 : 10;
        float grow = 1.0f + d / 250.0f;
        if (grow > 3.0f) grow = 3.0f;
        float sz = (towards ? 0.32f : 0.24f) * g_size_mult * grow;
        for (int side = -1; side <= 1; side += 2) {
            float lp[3] = { px + ox + rx * 0.75f * side, py + oy + ry * 0.75f * side, pz };
            float out[3], w, h;
            if (!g_calc_screen(lp, out, &w, &h, 0)) continue;
            float z = out[2];
            int intens = (int)(255.0f * a * (towards ? 0.9f : 0.75f));
            if (intens > 255) intens = 255;
            g_render_xlu(out[0], out[1], z - (2.0f + z * 0.01f), sz * w, sz * h, r, g, b, (int16_t)intens, 1.0f / z, 255);
        }
    }
}

/* ---- Project2DFX "Searchlights": light cones under police helicopters at night ----
 * car pool (release build): {objs, flags, int size @+0x10}, stride 0x768,
 * position @+0x38, int16 model index @+0x6C. */
static int g_searchlights = 1;
static uint8_t ***g_car_pool;
typedef uint8_t *(__fastcall *FindPlayerPedFn)(void);
static FindPlayerPedFn g_find_player_ped;
#define CONE_SEG 20
static Im3DVertex g_cv[CONE_SEG + 2];
static uint16_t g_ci[CONE_SEG * 3];

static void cone(const float *A, const float *T, float radius, uint32_t col_apex, uint32_t col_ring)
{
    float D[3] = { T[0] - A[0], T[1] - A[1], T[2] - A[2] };
    float L = sqrtf(D[0] * D[0] + D[1] * D[1] + D[2] * D[2]);
    if (L < 1.0f) return;
    D[0] /= L; D[1] /= L; D[2] /= L;
    float u[3] = { 1.0f, 0.0f, 0.0f };
    if (fabsf(D[0]) > 0.9f) { u[0] = 0.0f; u[1] = 1.0f; }
    float k = u[0] * D[0] + u[1] * D[1] + u[2] * D[2];
    u[0] -= k * D[0]; u[1] -= k * D[1]; u[2] -= k * D[2];
    float ul = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    u[0] /= ul; u[1] /= ul; u[2] /= ul;
    float v[3] = { D[1] * u[2] - D[2] * u[1], D[2] * u[0] - D[0] * u[2], D[0] * u[1] - D[1] * u[0] };
    Im3DVertex *a = &g_cv[0];
    memset(g_cv, 0, sizeof(g_cv));
    a->x = A[0]; a->y = A[1]; a->z = A[2]; a->col = col_apex;
    for (int i = 0; i <= CONE_SEG; i++) {
        float t = 6.2831853f * (float)i / CONE_SEG, c = cosf(t) * radius, sn = sinf(t) * radius;
        Im3DVertex *w = &g_cv[1 + i];
        w->x = T[0] + u[0] * c + v[0] * sn; w->y = T[1] + u[1] * c + v[1] * sn; w->z = T[2] + u[2] * c + v[2] * sn;
        w->col = col_ring;
    }
    if (g_im3d_transform(g_cv, CONE_SEG + 2, NULL, 0)) {
        g_im3d_render_idx(3, g_ci, CONE_SEG * 3);
        g_im3d_end();
    }
}

static uint32_t grey(float f)
{
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    uint32_t c = (uint32_t)(f * 255.0f);
    return 0xFF000000u | (c << 16) | (c << 8) | (uint32_t)(c * 0.92f);
}

static void draw_searchlights(float nf)
{
    if (!g_searchlights || nf <= 0.0f || !g_car_pool || !*g_car_pool || !g_im3d_transform) return;
    uint8_t **pool = *g_car_pool;
    uint8_t *objs = pool[0], *flags = pool[1];
    int size = *(int32_t *)((uint8_t *)pool + 0x10);
    if (!objs || !flags || size <= 0 || size > 4096) return;
    uint8_t *ped = g_find_player_ped ? g_find_player_ped() : NULL;
    float now = (float)(*g_time_ms % 100000u) * 0.001f;
    int any = 0;
    for (int i = 0; i < size; i++) {
        if ((int8_t)flags[i] < 0) continue;
        uint8_t *veh = objs + (size_t)i * 0x768;
        if (*(int16_t *)(veh + 0x6C) != 261) continue; /* polmav */
        float H[3] = { *(float *)(veh + 0x38), *(float *)(veh + 0x3C), *(float *)(veh + 0x40) - 1.2f };
        float T[3];
        int on_player = 0;
        if (ped) {
            float px = *(float *)(ped + 0x38), py = *(float *)(ped + 0x3C), pz = *(float *)(ped + 0x40);
            float dx = px - H[0], dy = py - H[1];
            if (dx * dx + dy * dy < 140.0f * 140.0f && H[2] - pz > 6.0f) {
                /* sweep a little around the player */
                T[0] = px + sinf(now * 0.9f + i) * 2.5f; T[1] = py + cosf(now * 0.7f + i) * 2.5f; T[2] = pz - 1.0f;
                on_player = 1;
            }
        }
        if (!on_player) {
            if (ped && H[2] - *(float *)(ped + 0x40) < 6.0f) continue; /* landed */
            T[0] = H[0] + sinf(now * 0.5f + i) * 18.0f; T[1] = H[1] + cosf(now * 0.4f + i) * 18.0f; T[2] = H[2] - 45.0f;
        }
        float dl = sqrtf((T[0] - H[0]) * (T[0] - H[0]) + (T[1] - H[1]) * (T[1] - H[1]) + (T[2] - H[2]) * (T[2] - H[2]));
        float radius = 1.0f + dl * 0.09f;
        if (!any) {
            g_set_rs(8, 0); g_set_rs(6, 1); g_set_rs(12, 1); g_set_rs(10, 2); g_set_rs(11, 2); g_set_rs(1, 0);
            any = 1;
        }
        cone(H, T, radius, grey(0.30f * nf), grey(0.03f * nf));
        cone(H, T, radius * 0.5f, grey(0.22f * nf), grey(0.05f * nf));
        if (on_player && g_shad_tex && *g_shad_tex) {
            g_set_rs(1, (uintptr_t)*(void **)*g_shad_tex);
            uint32_t col = grey(0.9f * nf);
            float h = radius * 1.4f, z = T[2] + 1.2f;
            static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
            static const float off[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
            for (int k = 0; k < 4; k++) {
                Im3DVertex *w = &g_pv[k];
                w->x = T[0] + off[k][0] * h; w->y = T[1] + off[k][1] * h; w->z = z;
                w->nx = 0; w->ny = 0; w->nz = 1; w->col = col; w->u = uv[k][0]; w->v = uv[k][1];
            }
            flush_pools(1);
            g_set_rs(1, 0);
        }
    }
}

/* performance probe: logs every 10 s the frame rate and the time spent in each part */
static LARGE_INTEGER g_qf, g_last_log, g_prev_frame;
static double g_t[5], g_tmax_frame;
static int g_frames;
static inline double since(LARGE_INTEGER a)
{
    LARGE_INTEGER b;
    QueryPerformanceCounter(&b);
    return (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)g_qf.QuadPart;
}

static void __fastcall render_hook(void)
{
    LARGE_INTEGER t0;
    if (!g_qf.QuadPart) { QueryPerformanceFrequency(&g_qf); QueryPerformanceCounter(&g_last_log); g_prev_frame = g_last_log; }
    double ft = since(g_prev_frame);
    QueryPerformanceCounter(&g_prev_frame);
    if (ft > g_tmax_frame) g_tmax_frame = ft;
    g_frames++;
    QueryPerformanceCounter(&t0);
    __try {
        draw_lod_lights();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_count = 0; /* never crash the game twice */
    }
    g_t[0] += since(t0); QueryPerformanceCounter(&t0);
    __try {
        draw_searchlights(night_factor());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_searchlights = 0;
    }
    g_t[1] += since(t0); QueryPerformanceCounter(&t0);
    __try {
        draw_distant_traffic(night_factor());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_dtraffic = 0;
    }
    g_t[2] += since(t0); QueryPerformanceCounter(&t0);
    g_corona_render();
    g_t[3] += since(t0);
    double el = since(g_last_log);
    if (el > 10000.0) {
        vcs_plugin_log(g_files.log_path, "perf: %.1f fps (worst frame %.0f ms) | per frame: lights+pools %.2f ms, searchlights %.2f, distant traffic %.2f, game coronas %.2f | night %.2f %02d:%02d",
                       g_frames * 1000.0 / el, g_tmax_frame, g_t[0] / g_frames, g_t[1] / g_frames, g_t[2] / g_frames, g_t[3] / g_frames,
                       night_factor(), *g_hours, *g_minutes);
        g_frames = 0; g_t[0] = g_t[1] = g_t[2] = g_t[3] = 0; g_tmax_frame = 0;
        QueryPerformanceCounter(&g_last_log);
    }
}

static int load_lights(void)
{
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\lodlights.dat", g_files.dir);
    FILE *f = fopen(path, "rb");
    if (!f) { vcs_plugin_log(g_files.log_path, "ERROR: %s missing", path); return 0; }
    char magic[4]; uint32_t n = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "VLL2", 4) || fread(&n, 4, 1, f) != 1 || n > 200000) {
        fclose(f); vcs_plugin_log(g_files.log_path, "ERROR: bad lodlights.dat"); return 0;
    }
    g_lights = (LodLight *)malloc(sizeof(LodLight) * n);
    if (!g_lights || fread(g_lights, sizeof(LodLight), n, f) != n) { fclose(f); return 0; }
    fclose(f);
    g_count = (int)n;
    return 1;
}

static const char *SIG_RENDER =
    "48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 44 8B E8 89 44 24 70 E8";
static const char *SIG_TRAFFIC =
    "F3 0F 10 05 ?? ?? ?? ?? 4C 8B F1 0F 2F 41 30 0F 87 ?? ?? ?? ?? F7 41 60 00 00 00 01 0F 85";
static const char *SIG_IM3D =
    "48 8D 1D ?? ?? ?? ?? 41 B9 01 00 00 00 45 33 C0 48 8B CB 8D 14 55 02 00 00 00 E8";
static const char *SIG_CAMPOS =
    "F3 0F 10 05 ?? ?? ?? ?? 48 8D 71 38 F3 0F 5C 46 08 F3 0F 10 0D ?? ?? ?? ?? 48 8B F9";
static const char *SIG_CORTEX = "48 8D 1D ?? ?? ?? ?? BE 09 00 00 00 48 8D 3D";
static const char *SIG_CLOCK =
    "0F B6 05 ?? ?? ?? ?? 89 05 ?? ?? ?? ?? 0F B6 05 ?? ?? ?? ?? 89 05 ?? ?? ?? ?? 41 B8 02 00 00 00 48 8D 51 14 E8";

static uintptr_t call_target(uintptr_t at)
{
    if (*(uint8_t *)at != 0xE8) return 0;
    return at + 5 + *(int32_t *)(at + 1);
}

static int hook_render_call(uintptr_t base, uintptr_t site)
{
    if (*(uint8_t *)site != 0xE8) return 0;
    uint8_t *stub = (uint8_t *)vcs_alloc_near(site, base, 0x1000);
    if (!stub) return 0;
    uintptr_t fn = (uintptr_t)&render_hook;
    stub[0] = 0xFF; stub[1] = 0x25; *(uint32_t *)(stub + 2) = 0; memcpy(stub + 6, &fn, 8);
    int32_t rel = (int32_t)((intptr_t)stub - (intptr_t)(site + 5));
    return vcs_write_bytes(site + 1, &rel, 4);
}

/* fast_fix2 (MSVC debug build, hash 0x4c051b2262126954): fixed RVAs found by hand */
static int init_fast_fix2(uintptr_t base)
{
    g_corona_render = (VoidFn)(base + 0x7c5160);
    g_calc_screen = (CalcScreenFn)(base + 0x848770);
    g_render_xlu = (RenderXLUFn)(base + 0x84bd20);
    g_set_rs = (SetRSFn)(base + 0x6cb680);
    g_corona_tex = (void **)(base + 0x1da6b10);
    g_hours = (volatile uint8_t *)(base + 0x19a7c7c);
    g_minutes = (volatile uint8_t *)(base + 0x19a7c7d);
    g_wind = (volatile float *)(base + 0x2546e90);
    g_all_green = (volatile uint8_t *)(base + 0x19a5b86);
    g_time_ms = (volatile uint32_t *)(base + 0x1a9f320);
    g_cam_pos = (volatile float *)(base + 0x19a5fb0);
    /* the two (mutually exclusive) RenderEffects paths both call CCoronas::Render */
    uintptr_t sites[2] = { base + 0x69d21a, base + 0x69d33e };
    for (int i = 0; i < 2; i++) {
        if (*(uint8_t *)sites[i] != 0xE8) { vcs_plugin_log(g_files.log_path, "ERROR: fast_fix2 render call layout differs"); return 0; }
    }
    /* sanity: CCoronas::Render, CalcScreenCoors and RenderOneXLUSprite start like debug functions */
    if (*(uint8_t *)g_corona_render != 0x40 && *(uint8_t *)g_corona_render != 0x48 && *(uint8_t *)g_corona_render != 0x55) {
        vcs_plugin_log(g_files.log_path, "ERROR: fast_fix2 CCoronas::Render differs"); return 0;
    }
    if (!load_lights()) return 0;
    if (g_pools) {
        g_im3d_transform = (Im3DTransformFn)(base + 0x6ca150);
        g_im3d_render_idx = (Im3DRenderIdxFn)(base + 0x6ca010);
        g_im3d_end = (Im3DEndFn)(base + 0x6c9fd0);
        g_shad_tex = (void **)(base + 0x2509998);
        for (int q = 0; q < POOL_BATCH; q++) {
            uint16_t b4 = (uint16_t)(q * 4); uint16_t *ix = &g_pi[q * 6];
            ix[0] = b4; ix[1] = b4 + 1; ix[2] = b4 + 2; ix[3] = b4; ix[4] = b4 + 2; ix[5] = b4 + 3;
        }
    }
    vcs_plugin_log(g_files.log_path, "pools %s", g_pools ? "OK" : "disabled");
    if (g_dtraffic) { g_paths = (uint8_t *)(base + 0x17ae6b0); g_rng = GetTickCount() | 1; }
    vcs_plugin_log(g_files.log_path, "distant traffic %s (%d cars)", g_dtraffic ? "OK" : "disabled", g_dtraffic_n);
    if (g_searchlights) {
        g_im3d_transform = (Im3DTransformFn)(base + 0x6ca150);
        g_im3d_render_idx = (Im3DRenderIdxFn)(base + 0x6ca010);
        g_im3d_end = (Im3DEndFn)(base + 0x6c9fd0);
        g_car_pool = (uint8_t ***)(base + 0x19b9360);
        g_find_player_ped = (FindPlayerPedFn)(base + 0x641670);
        for (int q = 0; q < CONE_SEG; q++) { g_ci[q * 3] = 0; g_ci[q * 3 + 1] = (uint16_t)(1 + q); g_ci[q * 3 + 2] = (uint16_t)(2 + q); }
    }
    vcs_plugin_log(g_files.log_path, "searchlights %s", g_searchlights ? "OK" : "disabled");
    int ok = 0;
    for (int i = 0; i < 2; i++) ok += hook_render_call(base, sites[i]);
    if (ok != 2) { vcs_plugin_log(g_files.log_path, "ERROR: hook failed (%d/2)", ok); return ok > 0; }
    vcs_plugin_log(g_files.log_path, "lodlights OK (fast_fix2): %d lights (traffic=%d) | max_dist=%.0f fade x%.2f size=%.2f",
                   g_count, g_traffic, g_max_dist, g_fade, g_size_mult);
    return 1;
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    if (!ctx || ctx->api_version < 3) return 0;
    uintptr_t base = ctx->base;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "lodlights");
    DeleteFileA(g_files.log_path);
    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[LodLights]\r\n"
            "; distance max d'affichage des lumieres lointaines (metres)\r\n"
            "max_dist=1800\r\n"
            "; transition avec les halos du jeu (1.0 = fondu entre la moitie et la portee du halo d'origine)\r\n"
            "fade=1.0\r\n"
            "; taille des halos (1.0 = normal)\r\n"
            "size=1.0\r\n"
            "; luminosite (0.1 - 2.0)\r\n"
            "brightness=0.9\r\n"
            "; 1 = afficher aussi de jour (test)\r\n"
            "day=0\r\n"
            "; feux tricolores lointains synchronises avec le jeu (1 = oui)\r\n"
            "traffic=1\r\n"
            "; flaques de lumiere au sol sous les lampadaires lointains (1 = oui)\r\n"
            "pools=1\r\n"
            "pool_dist=600\r\n"
            "pool_brightness=0.6\r\n"
            "; trafic lointain : phares / feux arriere de voitures au loin la nuit (1 = oui)\r\n"
            "distant_traffic=1\r\n"
            "distant_cars=600\r\n"
            "; projecteurs des helicopteres de police la nuit (1 = oui)\r\n"
            "searchlights=1\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }
    g_max_dist = vcs_cfg_get_float(g_files.cfg_path, "LodLights", "max_dist", 1800.0f, 200.0f, 4000.0f);
    g_fade = vcs_cfg_get_float(g_files.cfg_path, "LodLights", "fade", 1.0f, 0.3f, 5.0f);
    g_size_mult = vcs_cfg_get_float(g_files.cfg_path, "LodLights", "size", 1.0f, 0.1f, 5.0f);
    g_bright = vcs_cfg_get_float(g_files.cfg_path, "LodLights", "brightness", 0.9f, 0.1f, 2.0f);
    g_day = vcs_cfg_get_int(g_files.cfg_path, "LodLights", "day", 0, 0, 1);
    g_traffic = vcs_cfg_get_int(g_files.cfg_path, "LodLights", "traffic", 1, 0, 1);
    g_pools = vcs_cfg_get_int(g_files.cfg_path, "LodLights", "pools", 1, 0, 1);
    g_searchlights = vcs_cfg_get_int(g_files.cfg_path, "LodLights", "searchlights", 1, 0, 1);
    g_dtraffic = vcs_cfg_get_int(g_files.cfg_path, "LodLights", "distant_traffic", 1, 0, 1);
    g_dtraffic_n = vcs_cfg_get_int(g_files.cfg_path, "LodLights", "distant_cars", 600, 50, MAX_DCARS);
    g_pool_dist = vcs_cfg_get_float(g_files.cfg_path, "LodLights", "pool_dist", 600.0f, 100.0f, 2000.0f);
    g_pool_bright = vcs_cfg_get_float(g_files.cfg_path, "LodLights", "pool_brightness", 0.6f, 0.1f, 4.0f);

    if (ctx->binary_hash == 0x4c051b2262126954ULL) return init_fast_fix2(base);

    uintptr_t hit, render, cortex, clock;
    if (!vcs_find_pattern_image(base, SIG_RENDER, &hit)) { vcs_plugin_log(g_files.log_path, "ERROR: CCoronas::Render not found"); return 0; }
    render = hit - 0x70;
    if (*(uint32_t *)render != 0x48C48B48u) { vcs_plugin_log(g_files.log_path, "ERROR: CCoronas::Render prologue differs"); return 0; }
    uintptr_t calc = call_target(render + 0x261), xlu = call_target(render + 0x56E), setrs = call_target(render + 0xAA);
    if (!calc || !xlu || !setrs) { vcs_plugin_log(g_files.log_path, "ERROR: corona render layout differs"); return 0; }
    if (!vcs_find_pattern_image(base, SIG_CORTEX, &cortex)) { vcs_plugin_log(g_files.log_path, "ERROR: corona textures not found"); return 0; }
    if (!vcs_find_pattern_image(base, SIG_CLOCK, &clock)) { vcs_plugin_log(g_files.log_path, "ERROR: clock not found"); return 0; }
    g_corona_render = (VoidFn)render;
    g_calc_screen = (CalcScreenFn)calc;
    g_render_xlu = (RenderXLUFn)xlu;
    g_set_rs = (SetRSFn)setrs;
    g_corona_tex = (void **)vcs_resolve_rip32(cortex, 7, 3);
    g_hours = (volatile uint8_t *)vcs_resolve_rip32(clock, 7, 3);
    g_minutes = (volatile uint8_t *)vcs_resolve_rip32(clock + 13, 7, 3);
    {
        uintptr_t tl;
        if (vcs_find_pattern_image(base, SIG_TRAFFIC, &tl) && !memcmp((void *)(tl + 0x49), "\x0F\x2F\x05", 3) &&
            !memcmp((void *)(tl + 0x52), "\x44\x38\x3D", 3) && !memcmp((void *)(tl + 0x60), "\x8B\x05", 2)) {
            g_wind = (volatile float *)vcs_resolve_rip32(tl + 0x49, 7, 3);
            g_all_green = (volatile uint8_t *)vcs_resolve_rip32(tl + 0x52, 7, 3);
            g_time_ms = (volatile uint32_t *)vcs_resolve_rip32(tl + 0x60, 6, 2);
        } else {
            g_traffic = 0;
            vcs_plugin_log(g_files.log_path, "traffic lights: signature not found, disabled");
        }
    }

    /* the single caller of CCoronas::Render */
    uintptr_t site = 0;
    {
        size_t size = vcs_image_size(base);
        uint8_t *p = (uint8_t *)base;
        int found = 0;
        for (size_t i = 0x1000; i + 5 < size && i < 0x400000; i++) {
            if (p[i] == 0xE8 && base + i + 5 + *(int32_t *)(p + i + 1) == render) { site = base + i; found++; }
        }
        if (found != 1) { vcs_plugin_log(g_files.log_path, "ERROR: %d callers of CCoronas::Render", found); return 0; }
    }
    if (!load_lights()) return 0;
    /* light pools: Im3D functions, shad_exp texture, camera position */
    {
        uintptr_t h, cp;
        size_t isz = vcs_image_size(base);
        if (vcs_find_pattern_image(base, SIG_CAMPOS, &cp)) g_cam_pos = (volatile float *)(vcs_resolve_rip32(cp, 8, 4) - 8);
        if (g_pools && g_cam_pos && vcs_find_pattern_image(base, SIG_IM3D, &h)) {
            g_im3d_transform = (Im3DTransformFn)call_target(h + 0x1A);
            g_im3d_render_idx = (Im3DRenderIdxFn)call_target(h + 0x3C);
            g_im3d_end = (Im3DEndFn)call_target(h + 0x41);
            /* texture pointer: lea rcx,"shad_exp" ; call ; xor edx,edx ; mov [rip+X],rax */
            uint8_t *img = (uint8_t *)base; uintptr_t str = 0;
            for (size_t i = 0; i + 9 < isz; i++) if (!memcmp(img + i, "shad_exp", 9)) { str = base + i; break; }
            for (size_t i = 0x1000; str && i + 0x15 < isz && i < 0x400000; i++) {
                if (img[i] == 0x48 && img[i + 1] == 0x8D && img[i + 2] == 0x0D && base + i + 7 + *(int32_t *)(img + i + 3) == str &&
                    img[i + 0xE] == 0x48 && img[i + 0xF] == 0x89 && img[i + 0x10] == 0x05) {
                    g_shad_tex = (void **)vcs_resolve_rip32(base + i + 0xE, 7, 3); break;
                }
            }
            if (!g_im3d_transform || !g_im3d_render_idx || !g_im3d_end || !g_shad_tex) g_pools = 0;
            for (int q = 0; q < POOL_BATCH; q++) {
                uint16_t b4 = (uint16_t)(q * 4); uint16_t *ix = &g_pi[q * 6];
                ix[0] = b4; ix[1] = b4 + 1; ix[2] = b4 + 2; ix[3] = b4; ix[4] = b4 + 2; ix[5] = b4 + 3;
            }
        } else g_pools = 0;
        vcs_plugin_log(g_files.log_path, "pools %s", g_pools ? "OK" : "disabled (not found)");
        uintptr_t ph;
        if (g_dtraffic && g_time_ms && g_cam_pos &&
            vcs_find_pattern_image(base, "48 8D 0D ?? ?? ?? ?? F3 0F 10 1D ?? ?? ?? ?? 45 33 C0 C6 44 24 38 00", &ph)) {
            g_paths = (uint8_t *)vcs_resolve_rip32(ph, 7, 3);
            g_rng = GetTickCount() | 1;
        } else g_dtraffic = 0;
        vcs_plugin_log(g_files.log_path, "distant traffic %s (%d cars)", g_dtraffic ? "OK" : "disabled", g_dtraffic_n);
        uintptr_t vh, fp;
        if (g_searchlights && g_im3d_transform && g_time_ms &&
            vcs_find_pattern_image(base, "4C 8B 05 ?? ?? ?? ?? 49 8B 40 08 38 14 01 75 ?? 48 69 F1 68 07 00 00 49 03 30 EB 02 33 F6 E8 ?? ?? ?? ?? 0F BF 46 6C", &vh) &&
            vcs_find_pattern_image(base, "0F B6 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? 48 69 C0 B0 01 00 00 48 8B 04 08 C3", &fp) &&
            !memcmp((void *)(vh + 0x23), "\x0F\xBF\x46\x6C", 4)) {
            g_car_pool = (uint8_t ***)vcs_resolve_rip32(vh, 7, 3);
            g_find_player_ped = (FindPlayerPedFn)fp;
            for (int q = 0; q < CONE_SEG; q++) { g_ci[q * 3] = 0; g_ci[q * 3 + 1] = (uint16_t)(1 + q); g_ci[q * 3 + 2] = (uint16_t)(2 + q); }
        } else g_searchlights = 0;
        vcs_plugin_log(g_files.log_path, "searchlights %s", g_searchlights ? "OK" : "disabled");
    }

    uint8_t *stub = (uint8_t *)vcs_alloc_near(site, base, 0x1000);
    if (!stub) { vcs_plugin_log(g_files.log_path, "ERROR: no memory near the image"); return 0; }
    uintptr_t fn = (uintptr_t)&render_hook;
    stub[0] = 0xFF; stub[1] = 0x25; *(uint32_t *)(stub + 2) = 0; memcpy(stub + 6, &fn, 8);
    int32_t rel = (int32_t)((intptr_t)stub - (intptr_t)(site + 5));
    if (!vcs_write_bytes(site + 1, &rel, 4)) { vcs_plugin_log(g_files.log_path, "ERROR: patch failed"); return 0; }
    vcs_plugin_log(g_files.log_path,
                   "lodlights OK: %d lights (traffic=%d) | render=+0x%llx call=+0x%llx clock=+0x%llx | max_dist=%.0f fade x%.2f size=%.2f",
                   g_count, g_traffic, (unsigned long long)(render - base), (unsigned long long)(site - base),
                   (unsigned long long)((uintptr_t)g_hours - base), g_max_dist, g_fade, g_size_mult);
    return 1;
}
