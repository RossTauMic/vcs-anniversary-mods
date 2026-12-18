/*
 * GPS route on the radar (part of minimap.dll, included by minimap.c).
 *
 * - Target: the map waypoint (CRadar::TargetMarkerId) if set, otherwise the
 *   nearest mission blip (blip without icon, shown on the radar, not red).
 * - Route: Dijkstra over the car path nodes of the game (ThePaths), computed in a
 *   worker thread, published as a list of world points.
 * - Drawing: called from draw_frame() (HUD, after the map, before the blips):
 *   world -> radar space with the game's radar origin / range / rotation, clipped
 *   to the rectangle, then drawn as thick quads with CSprite2d::DrawAnyRect.
 *
 * Game layout (release build):
 *   ThePaths: nodes[] 20 bytes {.. +4 int16 x,y,z (1/8 m), +0xC int16 firstLink,
 *             +0x10 numLinks (low 4 bits) | 0x20 disabled}, connections int16 at
 *             +0x43238 (& 0x3FFF), numPathNodes +0x5C0A8, numCarPathNodes +0x5C0AC
 *   Blips: 75 x 0x38 bytes {+0 colour, +4 type (1 car,2 char,3 obj,4 coord,
 *          5 contact), +8 entity handle, +0x18 pos, +0x27 in use, +0x32 display,
 *          +0x34 sprite}
 *   Pools: {objects*, flags*}; handle = index<<8 | flag byte. car 0x768, ped 0x970, obj 0x238
 */

#define GPS_MAX_PTS 3000

typedef void (__fastcall *DrawAnyRectFn)(float x1, float y1, float x2, float y2,
                                         float x3, float y3, float x4, float y4, const uint8_t *col);

static int g_gps = 1;
static float g_gps_width = 1.0f;
static DrawAnyRectFn g_draw_any_rect;

static uint8_t *g_paths;               /* ThePaths */
static volatile int32_t *g_target_marker; /* CRadar::TargetMarkerId */
static uint8_t *g_traces;              /* CRadar::ms_RadarTrace */
static uint8_t ***g_car_pool, ***g_ped_pool, ***g_obj_pool; /* address of the pool pointer globals */
typedef void *(__fastcall *FindPlayerPedFn)(void);
static FindPlayerPedFn g_find_player_ped;
static volatile float *g_r_sin, *g_r_cos, *g_r_range, *g_r_ox, *g_r_oy;

typedef struct {
    int n;
    uint8_t col[4];
    float x[GPS_MAX_PTS], y[GPS_MAX_PTS];
} GpsRoute;
static GpsRoute g_route[2];
static volatile uint8_t *g_menu_flag;   /* menu map active */
static volatile LONG g_route_cur = -1; /* -1: nothing to draw */

#define PATHS_CONNECTIONS 0x43238
#define PATHS_NUM_NODES 0x5C0A8
#define PATHS_NUM_CAR_NODES 0x5C0AC

static inline uint8_t *node_ptr(int i) { return g_paths + (size_t)i * 20; }
static inline float node_x(int i) { return (float)*(int16_t *)(node_ptr(i) + 4) * 0.125f; }
static inline float node_y(int i) { return (float)*(int16_t *)(node_ptr(i) + 6) * 0.125f; }

static uint8_t *pool_get(uint8_t ***ref, int32_t handle, size_t stride)
{
    if (!ref || handle < 0) return NULL;
    uint8_t **pool = *ref;
    if (!pool) return NULL;
    uint8_t *objs = pool[0], *flags = pool[1];
    if (!objs || !flags) return NULL;
    int idx = handle >> 8;
    if (idx < 0 || idx > 0x10000) return NULL;
    if (flags[idx] != (uint8_t)(handle & 0xFF)) return NULL;
    if ((int8_t)flags[idx] < 0) return NULL; /* free slot */
    return objs + (size_t)idx * stride;
}

/* world position of blip i, 0 if not usable */
static int blip_pos(int i, float *x, float *y)
{
    uint8_t *b = g_traces + (size_t)i * 0x38;
    int type = *(int32_t *)(b + 4);
    int32_t h = *(int32_t *)(b + 8);
    uint8_t *e = NULL;
    switch (type) {
    case 1: e = pool_get(g_car_pool, h, 0x768); break;
    case 2: e = pool_get(g_ped_pool, h, 0x970); break;
    case 3: e = pool_get(g_obj_pool, h, 0x238); break;
    case 4: case 5:
        *x = *(float *)(b + 0x18); *y = *(float *)(b + 0x1C);
        return 1;
    default: return 0;
    }
    if (!e) return 0;
    *x = *(float *)(e + 0x38); *y = *(float *)(e + 0x3C);
    return 1;
}

/* target: 1 = waypoint, 2 = mission, 0 = none */
static int gps_target(float px, float py, float *tx, float *ty)
{
    int32_t tm = *g_target_marker;
    if (tm != -1) {
        int idx = tm & 0xFFFF;
        if (idx >= 0 && idx < 75 && g_traces[(size_t)idx * 0x38 + 0x27] && blip_pos(idx, tx, ty)) return 1;
    }
    float best = 1e30f; int found = 0, best_class = 99;
    for (int i = 0; i < 75; i++) {
        uint8_t *b = g_traces + (size_t)i * 0x38;
        if (!b[0x27]) continue;
        if (tm != -1 && i == (tm & 0xFFFF)) continue;
        uint16_t display = *(uint16_t *)(b + 0x32);
        uint16_t sprite = *(uint16_t *)(b + 0x34);
        int type = *(int32_t *)(b + 4);
        uint32_t colour = *(uint32_t *)b;
        if (display < 2 || sprite != 0) continue;
        int cls = (type == 4 || type == 5) ? 0 : (colour != 0 ? 1 : 2); /* coord, non red entity, red */
        float x, y;
        if (!blip_pos(i, &x, &y)) continue;
        float d = (x - px) * (x - px) + (y - py) * (y - py);
        if (cls < best_class || (cls == best_class && d < best)) {
            best_class = cls; best = d; *tx = x; *ty = y; found = 1;
        }
    }
    return found ? 2 : 0;
}

/* ---- Dijkstra ---- */
static float *g_dist;
static int32_t *g_prev, *g_heap, *g_hpos;
static int g_hn, g_cap;

static void heap_up(int i)
{
    while (i > 0) {
        int p = (i - 1) / 2;
        if (g_dist[g_heap[p]] <= g_dist[g_heap[i]]) break;
        int t = g_heap[p]; g_heap[p] = g_heap[i]; g_heap[i] = t;
        g_hpos[g_heap[p]] = p; g_hpos[g_heap[i]] = i;
        i = p;
    }
}
static void heap_down(int i)
{
    for (;;) {
        int l = 2 * i + 1, r = l + 1, m = i;
        if (l < g_hn && g_dist[g_heap[l]] < g_dist[g_heap[m]]) m = l;
        if (r < g_hn && g_dist[g_heap[r]] < g_dist[g_heap[m]]) m = r;
        if (m == i) break;
        int t = g_heap[m]; g_heap[m] = g_heap[i]; g_heap[i] = t;
        g_hpos[g_heap[m]] = m; g_hpos[g_heap[i]] = i;
        i = m;
    }
}

static int closest_node(int ncar, float x, float y, int allow_disabled)
{
    int best = -1; float bd = 1e30f;
    for (int i = 0; i < ncar; i++) {
        uint8_t *n = node_ptr(i);
        if ((n[0x10] & 0x0F) == 0) continue;
        if (!allow_disabled && (n[0x10] & 0x20)) continue;
        float dx = node_x(i) - x, dy = node_y(i) - y;
        float d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

/* returns number of nodes written into out (from start to goal), 0 if no route */
static int find_route(int ncar, int start, int goal, int allow_disabled, int32_t *out, int max_out)
{
    for (int i = 0; i < ncar; i++) { g_dist[i] = 1e30f; g_prev[i] = -1; g_hpos[i] = -1; }
    g_hn = 0;
    g_dist[start] = 0.0f;
    g_heap[g_hn] = start; g_hpos[start] = g_hn; g_hn++;
    int16_t *conn = (int16_t *)(g_paths + PATHS_CONNECTIONS);
    while (g_hn > 0) {
        int u = g_heap[0];
        g_hn--;
        if (g_hn > 0) { g_heap[0] = g_heap[g_hn]; g_hpos[g_heap[0]] = 0; heap_down(0); }
        g_hpos[u] = -2; /* done */
        if (u == goal) break;
        uint8_t *nu = node_ptr(u);
        int first = *(int16_t *)(nu + 0xC), cnt = nu[0x10] & 0x0F;
        float ux = node_x(u), uy = node_y(u);
        for (int k = 0; k < cnt; k++) {
            int v = (uint16_t)conn[first + k] & 0x3FFF;
            if (v >= ncar || g_hpos[v] == -2) continue;
            if (!allow_disabled && (node_ptr(v)[0x10] & 0x20) && v != goal) continue;
            float dx = node_x(v) - ux, dy = node_y(v) - uy;
            float nd = g_dist[u] + sqrtf(dx * dx + dy * dy);
            if (nd < g_dist[v]) {
                g_dist[v] = nd; g_prev[v] = u;
                if (g_hpos[v] < 0) { g_heap[g_hn] = v; g_hpos[v] = g_hn; g_hn++; }
                heap_up(g_hpos[v]);
            }
        }
    }
    if (g_prev[goal] == -1 && goal != start) return 0;
    int n = 0;
    for (int v = goal; v != -1 && n < max_out; v = g_prev[v]) out[n++] = v;
    for (int i = 0; i < n / 2; i++) { int32_t t = out[i]; out[i] = out[n - 1 - i]; out[n - 1 - i] = t; }
    return n;
}

static DWORD WINAPI gps_worker(LPVOID arg)
{
    (void)arg;
    static int32_t nodes[GPS_MAX_PTS];
    float last_px = 1e9f, last_py = 1e9f, last_tx = 1e9f, last_ty = 1e9f;
    int last_kind = -1;
    DWORD last_calc = 0;
    int logs = 0;
    for (;;) {
        Sleep(250);
        int ncar = *(int32_t *)(g_paths + PATHS_NUM_CAR_NODES);
        int nall = *(int32_t *)(g_paths + PATHS_NUM_NODES);
        if (ncar <= 0 || ncar > nall || ncar > g_cap) { InterlockedExchange(&g_route_cur, -1); continue; }
        uint8_t *ped = g_find_player_ped ? (uint8_t *)g_find_player_ped() : NULL;
        if (!ped) { InterlockedExchange(&g_route_cur, -1); continue; }
        uint8_t *ent = ped;
        if (ped[0x4E0] && *(uint8_t **)(ped + 0x4D8)) ent = *(uint8_t **)(ped + 0x4D8);
        float px = *(float *)(ent + 0x38), py = *(float *)(ent + 0x3C);
        float tx = 0, ty = 0;
        int kind = gps_target(px, py, &tx, &ty);
        if (!kind) { InterlockedExchange(&g_route_cur, -1); last_kind = 0; continue; }
        float dtx = tx - px, dty = ty - py;
        if (dtx * dtx + dty * dty < 30.0f * 30.0f) { InterlockedExchange(&g_route_cur, -1); continue; }

        float mv = (px - last_px) * (px - last_px) + (py - last_py) * (py - last_py);
        float tmv = (tx - last_tx) * (tx - last_tx) + (ty - last_ty) * (ty - last_ty);
        DWORD now = GetTickCount();
        if (kind == last_kind && mv < 12.0f * 12.0f && tmv < 4.0f && now - last_calc < 3000) continue;
        last_px = px; last_py = py; last_tx = tx; last_ty = ty; last_kind = kind; last_calc = now;

        int s = closest_node(ncar, px, py, 0), g = closest_node(ncar, tx, ty, 0);
        int n = 0;
        if (s >= 0 && g >= 0) n = find_route(ncar, s, g, 0, nodes, GPS_MAX_PTS - 2);
        if (n == 0) {
            s = closest_node(ncar, px, py, 1); g = closest_node(ncar, tx, ty, 1);
            if (s >= 0 && g >= 0) n = find_route(ncar, s, g, 1, nodes, GPS_MAX_PTS - 2);
        }
        int w = (g_route_cur == 0) ? 1 : 0;
        GpsRoute *r = &g_route[w];
        int k = 0;
        r->x[k] = px; r->y[k] = py; k++;
        for (int i = 0; i < n; i++) { r->x[k] = node_x(nodes[i]); r->y[k] = node_y(nodes[i]); k++; }
        r->x[k] = tx; r->y[k] = ty; k++;
        r->n = k;
        if (kind == 1) { r->col[0] = 170; r->col[1] = 70; r->col[2] = 240; }
        else { r->col[0] = 245; r->col[1] = 200; r->col[2] = 40; }
        r->col[3] = 255;
        InterlockedExchange(&g_route_cur, w);
        if (logs < 20) {
            vcs_plugin_log(g_files.log_path, "gps: %s target (%.0f, %.0f), %d road nodes (car nodes %d)",
                           kind == 1 ? "waypoint" : "mission", tx, ty, n, ncar);
            logs++;
        }
    }
}

/* ---- drawing ---- */
static void world_to_radar(float wx, float wy, float *rx, float *ry)
{
    float inv = 1.0f / *g_r_range;
    float dx = (wx - *g_r_ox) * inv, dy = (wy - *g_r_oy) * inv;
    float c = *g_r_cos, s = *g_r_sin;
    *rx = dx * c + dy * s;
    *ry = dy * c - dx * s;
}

/* Liang-Barsky clip of a segment to [-ratio,ratio] x [-1,1] */
static int clip_seg(float *x0, float *y0, float *x1, float *y1)
{
    float t0 = 0.0f, t1 = 1.0f, dx = *x1 - *x0, dy = *y1 - *y0;
    float p[4] = { -dx, dx, -dy, dy };
    float q[4] = { *x0 + g_ratio, g_ratio - *x0, *y0 + 1.0f, 1.0f - *y0 };
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0.0f) { if (q[i] < 0.0f) return 0; continue; }
        float t = q[i] / p[i];
        if (p[i] < 0.0f) { if (t > t1) return 0; if (t > t0) t0 = t; }
        else { if (t < t0) return 0; if (t < t1) t1 = t; }
    }
    float ax = *x0 + t0 * dx, ay = *y0 + t0 * dy, bx = *x0 + t1 * dx, by = *y0 + t1 * dy;
    *x0 = ax; *y0 = ay; *x1 = bx; *y1 = by;
    return 1;
}

typedef void (__fastcall *XformFn)(float *out, const float *in);
static XformFn g_xf_game;      /* original TransformRadarPointToScreenSpace (menu branch intact) */
typedef void (__fastcall *VoidFn)(void);
static VoidFn g_draw_blips;    /* CRadar::DrawBlips */

/* menu: route on the pause-menu map (no rectangle clip, game transform) */
static void gps_draw_mode(int menu)
{
    if (!g_gps || !g_draw_any_rect || *g_r_range <= 1.0f) return;
    if (menu && !g_xf_game) return;
    LONG cur = g_route_cur;
    if (cur < 0) return;
    GpsRoute *r = &g_route[cur];
    float hw;
    if (menu) {
        hw = (float)*g_scr_h * 0.0028f * g_gps_width;
    } else {
        float left, top, unit;
        radar_rect(&left, &top, &unit);
        hw = unit * 0.03f * g_gps_width;
    }
    if (hw < 1.5f) hw = 1.5f;
    float pr[2];
    world_to_radar(r->x[0], r->y[0], &pr[0], &pr[1]);
    for (int i = 1; i < r->n; i++) {
        float ax = pr[0], ay = pr[1], bx, by;
        world_to_radar(r->x[i], r->y[i], &bx, &by);
        pr[0] = bx; pr[1] = by;
        if (!menu && !clip_seg(&ax, &ay, &bx, &by)) continue;
        /* radar -> screen */
        float sa[2], sb[2], ra[2] = { ax, ay }, rb[2] = { bx, by };
        if (menu) { g_xf_game(sa, ra); g_xf_game(sb, rb); }
        else { radar_xform(sa, ra); radar_xform(sb, rb); }
        float dx = sb[0] - sa[0], dy = sb[1] - sa[1];
        float l = sqrtf(dx * dx + dy * dy);
        if (l < 0.01f) continue;
        /* extend by hw at both ends so joints overlap */
        float ux = dx / l, uy = dy / l;
        float nx = -uy * hw, ny = ux * hw;
        float ax2 = sa[0] - ux * hw, ay2 = sa[1] - uy * hw, bx2 = sb[0] + ux * hw, by2 = sb[1] + uy * hw;
        /* perimeter A,B,C,D -> (x3,y3)=A, (x4,y4)=B, (x2,y2)=C, (x1,y1)=D */
        float Ax = ax2 + nx, Ay = ay2 + ny, Bx = bx2 + nx, By = by2 + ny;
        float Cx = bx2 - nx, Cy = by2 - ny, Dx = ax2 - nx, Dy = ay2 - ny;
        g_draw_any_rect(Dx, Dy, Cx, Cy, Ax, Ay, Bx, By, r->col);
    }
}

static void gps_draw(void) { gps_draw_mode(0); }

/* replaces the DrawBlips call of the pause-menu map */
static void __fastcall menu_draw_blips(void)
{
    if (*g_menu_flag) gps_draw_mode(1);
    g_draw_blips();
}

static const char *SIG_MENU_BLIPS =
    "48 89 B4 24 B0 01 00 00 44 0F 29 84 24 40 01 00 00 E8 ?? ?? ?? ?? F3 0F 10 3D";

static const char *SIG_PATHS = "48 8D 0D ?? ?? ?? ?? F3 0F 10 1D ?? ?? ?? ?? 45 33 C0 C6 44 24 38 00";
static const char *SIG_TARGET_MARKER = "C7 05 ?? ?? ?? ?? FF FF FF FF 8B FE 48 8D 1D";
static const char *SIG_BLIPFN =
    "48 89 5C 24 18 55 57 41 54 41 56 41 57 48 8D 6C 24 C9 48 81 EC D0 00 00 00 48 8B 05 ?? ?? ?? ?? "
    "48 33 C4 48 89 45 DF 48 63 C1 4C 8D 25 ?? ?? ?? ?? 48 6B F8 38 45 32 FF 42 8B 8C 27 ?? ?? ?? ?? 83 E9 01 0F 84";
static const char *SIG_RADARVARS =
    "F3 0F 10 3D ?? ?? ?? ?? BA 04 00 00 00 44 0F 29 84 24 E0 01 00 00 0F 28 E7 F3 44 0F 10 05 ?? ?? ?? ?? "
    "44 0F 29 8C 24 D0 01 00 00 F3 44 0F 10 0D ?? ?? ?? ??";
static const char *SIG_FINDPLAYERPED =
    "0F B6 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? 48 69 C0 B0 01 00 00 48 8B 04 08 C3";
static const char *SIG_DRAWANYRECT =
    "48 8B C4 53 48 83 EC 70 48 8B 9C 24 C0 00 00 00 F3 0F 10 A4 24 B8 00 00 00 F3 0F 10 AC 24 B0 00 00 00";

static int gps_start(uintptr_t base);

static int gps_init(uintptr_t base)
{
    uintptr_t hit;
    if (!vcs_find_pattern_image(base, SIG_PATHS, &hit)) { vcs_plugin_log(g_files.log_path, "gps: ThePaths not found"); return 0; }
    g_paths = (uint8_t *)vcs_resolve_rip32(hit, 7, 3);
    if (!vcs_find_pattern_image(base, SIG_TARGET_MARKER, &hit)) { vcs_plugin_log(g_files.log_path, "gps: target marker not found"); return 0; }
    g_target_marker = (volatile int32_t *)vcs_resolve_rip32(hit, 10, 2);
    if (!vcs_find_pattern_image(base, SIG_BLIPFN, &hit)) { vcs_plugin_log(g_files.log_path, "gps: blip function not found"); return 0; }
    g_traces = (uint8_t *)(base + *(uint32_t *)(hit + 0x3C) - 4);
    if (memcmp((void *)(hit + 0x60), "\x4C\x8B\x05", 3) || memcmp((void *)(hit + 0xC6), "\x4C\x8B\x0D", 3) ||
        memcmp((void *)(hit + 0x13F), "\x4C\x8B\x05", 3)) {
        vcs_plugin_log(g_files.log_path, "gps: pool layout differs"); return 0;
    }
    g_obj_pool = (uint8_t ***)vcs_resolve_rip32(hit + 0x60, 7, 3);
    g_ped_pool = (uint8_t ***)vcs_resolve_rip32(hit + 0xC6, 7, 3);
    g_car_pool = (uint8_t ***)vcs_resolve_rip32(hit + 0x13F, 7, 3);
    if (!vcs_find_pattern_image(base, SIG_FINDPLAYERPED, &hit)) { vcs_plugin_log(g_files.log_path, "gps: FindPlayerPed not found"); return 0; }
    g_find_player_ped = (FindPlayerPedFn)hit;
    if (!vcs_find_pattern_image(base, SIG_RADARVARS, &hit)) { vcs_plugin_log(g_files.log_path, "gps: radar vars not found"); return 0; }
    if (memcmp((void *)(hit + 0x42), "\xF3\x44\x0F\x10\x25", 5) || memcmp((void *)(hit + 0x59), "\xF3\x44\x0F\x10\x2D", 5)) {
        vcs_plugin_log(g_files.log_path, "gps: radar vars layout differs"); return 0;
    }
    g_r_sin = (volatile float *)vcs_resolve_rip32(hit, 8, 4);
    g_r_cos = (volatile float *)vcs_resolve_rip32(hit + 0x19, 9, 5);
    g_r_range = (volatile float *)vcs_resolve_rip32(hit + 0x2B, 9, 5);
    g_r_ox = (volatile float *)vcs_resolve_rip32(hit + 0x42, 9, 5);
    g_r_oy = (volatile float *)vcs_resolve_rip32(hit + 0x59, 9, 5);
    if (!vcs_find_pattern_image(base, SIG_DRAWANYRECT, &hit)) { vcs_plugin_log(g_files.log_path, "gps: DrawAnyRect not found"); return 0; }
    g_draw_any_rect = (DrawAnyRectFn)hit;
    return gps_start(base);
}

/* fast_fix2 (debug build): fixed RVAs, found by hand */
static int gps_init_ff2(uintptr_t base)
{
    g_paths = (uint8_t *)(base + 0x17ae6b0);
    g_target_marker = (volatile int32_t *)(base + 0xcacb30);
    g_traces = (uint8_t *)(base + 0x19b95f0);
    g_ped_pool = (uint8_t ***)(base + 0x19b9358);
    g_car_pool = (uint8_t ***)(base + 0x19b9360);
    g_obj_pool = (uint8_t ***)(base + 0x19b9378);
    g_find_player_ped = (FindPlayerPedFn)(base + 0x641670);
    g_r_range = (volatile float *)(base + 0x19b93c0);
    g_r_cos = (volatile float *)(base + 0x19b93c4);
    g_r_sin = (volatile float *)(base + 0x19b93c8);
    g_r_ox = (volatile float *)(base + 0x19ba6e8);
    g_r_oy = (volatile float *)(base + 0x19ba6ec);
    g_draw_any_rect = (DrawAnyRectFn)(base + 0x84e770);
    /* sanity: FindPlayerPed starts with push rbp; push rdi */
    if (memcmp((void *)g_find_player_ped, "\x40\x55\x57", 3)) {
        vcs_plugin_log(g_files.log_path, "gps: FindPlayerPed layout differs"); return 0;
    }
    return gps_start(base);
}

static int gps_start(uintptr_t base)
{
    g_cap = (int)(PATHS_CONNECTIONS / 20);
    g_dist = (float *)VirtualAlloc(NULL, (size_t)g_cap * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_prev = (int32_t *)VirtualAlloc(NULL, (size_t)g_cap * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_heap = (int32_t *)VirtualAlloc(NULL, (size_t)g_cap * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_hpos = (int32_t *)VirtualAlloc(NULL, (size_t)g_cap * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_dist || !g_prev || !g_heap || !g_hpos) return 0;
    HANDLE th = CreateThread(NULL, 0, gps_worker, NULL, 0, NULL);
    if (!th) return 0;
    CloseHandle(th);
    vcs_plugin_log(g_files.log_path, "gps OK: paths=+0x%llx marker=+0x%llx traces=+0x%llx car pool=+0x%llx",
                   (unsigned long long)((uintptr_t)g_paths - base),
                   (unsigned long long)((uintptr_t)g_target_marker - base),
                   (unsigned long long)((uintptr_t)g_traces - base),
                   (unsigned long long)((uintptr_t)g_car_pool - base));
    return 1;
}
