/*
 * events.dll - random world events around the player (GTA VCS PC release build).
 *
 * Events (each one is a small SCM script built here and run by the game's script
 * engine, with checks so a missing car / ped never reaches a command):
 *   - crazy driver : a random car drives fast, ignores everything and swerves
 *   - police chase : a random car flees, a police car spawns behind it and rams it
 *   - street fight : a random pedestrian attacks another one (bat, knife, pistol...)
 *   - road rage    : a random car rams another random car
 * Events only start when the player is not on a mission.
 *
 * Config: plugins/events.cfg (see default below). Log: plugins/events.log
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "vcsplugin.h"
#include "vcsscripting.h"

static VCSPluginFiles g_files;
static uintptr_t g_base;

/* ---------------- game access ---------------- */
typedef void *(__fastcall *GetPedFn)(void);
static GetPedFn g_find_player_ped;
static volatile int32_t *g_mission_flag_offset; /* offset of the ONMISSION global in script space */

static const char *SIG_FIND_PLAYER_PED =
    "0F B6 05 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? 48 69 C0 B0 01 00 00 48 8B 04 08 C3";
static const char *SIG_DECLARE_MISSION_FLAG =
    "48 8D 51 14 E8 ?? ?? ?? ?? 2B 05 ?? ?? ?? ?? 89 05 ?? ?? ?? ?? 32 C0 E9";

static int player_pose(float *px, float *py, float *pz, float *fx, float *fy, int *in_car)
{
    uint8_t *ped = (uint8_t *)g_find_player_ped();
    if (!ped) return 0;
    uint8_t *ent = ped;
    *in_car = 0;
    if (*(volatile uint8_t *)(ped + 0x4E0) && *(uint8_t **)(ped + 0x4D8)) {
        ent = *(uint8_t **)(ped + 0x4D8);
        *in_car = 1;
    }
    *px = *(volatile float *)(ent + 0x38);
    *py = *(volatile float *)(ent + 0x3C);
    *pz = *(volatile float *)(ent + 0x40);
    *fx = *(volatile float *)(ent + 0x18);
    *fy = *(volatile float *)(ent + 0x1C);
    if (!(fabsf(*px) < 6000.0f && fabsf(*py) < 6000.0f && *pz > -200.0f && *pz < 1000.0f)) return 0;
    float l = sqrtf(*fx * *fx + *fy * *fy);
    if (l < 0.01f) { *fx = 0.0f; *fy = 1.0f; } else { *fx /= l; *fy /= l; }
    return 1;
}

static int on_mission(void)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    if (!g_mission_flag_offset || !rt) return 0;
    uint8_t *space = (uint8_t *)vcs_read_u64(rt->scm_block_addr);
    int32_t off = *g_mission_flag_offset;
    if (!space || off <= 0 || off >= (int32_t)VCS_SCRIPT_SPACE_SIZE - 4) return 0;
    return *(volatile int32_t *)(space + off) != 0;
}

/* ---------------- tiny SCM assembler ---------------- */
typedef struct {
    uint8_t *p, *end, *start;
    uint32_t ip0;      /* script-space offset of start */
    int overflow;
} Asm;

static void a_u8(Asm *a, uint8_t v) { if (a->p < a->end) *a->p++ = v; else a->overflow = 1; }
static void a_op(Asm *a, uint16_t op) { a_u8(a, (uint8_t)op); a_u8(a, (uint8_t)(op >> 8)); }
static void a_i(Asm *a, int32_t v) { a_u8(a, 0x06); for (int i = 0; i < 4; i++) a_u8(a, (uint8_t)((uint32_t)v >> (8 * i))); }
static void a_f(Asm *a, float f) { int32_t v; memcpy(&v, &f, 4); a_i(a, v); }
static void a_l(Asm *a, int n) { a_u8(a, (uint8_t)(0x0D + n)); }
static uint32_t a_here(Asm *a) { return a->ip0 + (uint32_t)(a->p - a->start); }
/* forward jump: returns position of the 4-byte target to patch */
static uint8_t *a_goto_if_true_fwd(Asm *a) { a_op(a, 0x0021); uint8_t *at = a->p + 1; a_i(a, 0); return at; }
static void a_patch(Asm *a, uint8_t *at, uint32_t target) { if (at + 4 <= a->end) memcpy(at, &target, 4); }

/* "if (Ln == -1) goto label" -> returns patch position */
static uint8_t *a_if_minus1(Asm *a, int n)
{
    a_op(a, 0x001B); a_l(a, n); a_i(a, -1);     /* IS_INT_VAR_EQUAL_TO_NUMBER */
    return a_goto_if_true_fwd(a);
}

#define NLOC 10
typedef struct {
    int slot;
    Asm a;
    uint32_t *out;   /* points into g_out[slot]: written by the game thread */
} Batch;
static uint32_t g_out[VCS_SCRIPT_CALL_SLOTS][NLOC];

static int batch_begin(Batch *b)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    uint8_t *space = vcs_script_space();
    if (!rt || rt->initialized != 1 || !space) return 0;
    b->slot = -1;
    for (int i = 0; i < VCS_SCRIPT_CALL_SLOTS; i++) {
        if (InterlockedCompareExchange(&rt->call_slots[i].busy, 1, 0) == 0) { b->slot = i; break; }
    }
    if (b->slot < 0) return 0;
    VCSScriptCallSlot *cs = &rt->call_slots[b->slot];
    cs->var_count = NLOC;
    b->out = g_out[b->slot];
    for (int i = 0; i < NLOC; i++) { b->out[i] = (uint32_t)-1; cs->vars[i] = (uint32_t)-1; cs->out_ptrs[i] = &b->out[i]; }
    b->a.ip0 = VCS_SCRIPT_CALL_BASE + (uint32_t)b->slot * VCS_SCRIPT_CALL_SLOT_SIZE;
    b->a.start = b->a.p = space + b->a.ip0;
    b->a.end = b->a.p + VCS_SCRIPT_CALL_SLOT_SIZE;
    b->a.overflow = 0;
    a_op(&b->a, VCS_SCRIPT_INTERNAL_SETUP); a_i(&b->a, b->slot);
    return 1;
}

/* finish, run, wait until the game ran it (scripts do not run while paused). */
static int batch_run(Batch *b, DWORD timeout_ms)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    VCSScriptCallSlot *cs = &rt->call_slots[b->slot];
    a_op(&b->a, VCS_SCRIPT_INTERNAL_DONE); a_i(&b->a, b->slot);
    a_op(&b->a, 0x0023); /* TERMINATE_THIS_SCRIPT */
    if (b->a.overflow || !vcs_script_queue_push(b->a.ip0)) {
        for (int i = 0; i < NLOC; i++) cs->out_ptrs[i] = NULL;
        InterlockedExchange(&cs->busy, 0);
        vcs_plugin_log(g_files.log_path, "batch not started (%s)", b->a.overflow ? "too long" : "queue full");
        return 0;
    }
    DWORD t0 = GetTickCount();
    int logged = 0;
    while (cs->busy) {
        if (!logged && GetTickCount() - t0 > timeout_ms) {
            vcs_plugin_log(g_files.log_path, "batch slot %d waiting (game paused?)", b->slot);
            logged = 1;
        }
        Sleep(20);
    }
    return 1;
}

/* ---------------- config ---------------- */
static int g_int_min = 45, g_int_max = 100;
static float g_dist = 70.0f;
static int g_w_crazy = 3, g_w_chase = 2, g_w_fight = 3, g_w_rage = 2;
static int g_car_model_police = 207, g_ped_model_cop = 8, g_pedtype_cop = 6;

static uint32_t g_rng = 0x12345678u;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }
static int rnd_range(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }

/* search box ahead of / around the player, not containing the player */
static void event_box(float px, float py, float fx, float fy, float *x1, float *y1, float *x2, float *y2)
{
    float ang = ((float)rnd_range(-60, 60)) * 3.14159265f / 180.0f;
    float c = cosf(ang), s = sinf(ang);
    float dx = fx * c - fy * s, dy = fx * s + fy * c;
    float cx = px + dx * g_dist, cy = py + dy * g_dist;
    float h = g_dist * 0.45f;
    *x1 = cx - h; *y1 = cy - h; *x2 = cx + h; *y2 = cy + h;
}

/* active entities to release later */
typedef struct { int kind; uint32_t h; ULONGLONG release_at; } Held; /* kind 0 car, 1 char */
#define MAX_HELD 32
static Held g_held[MAX_HELD];
static int g_nheld;
static uint32_t g_crazy_car = (uint32_t)-1;
static ULONGLONG g_crazy_until;

static void hold(int kind, uint32_t h, DWORD secs)
{
    if (h == (uint32_t)-1 || h == 0) return;
    if (g_nheld >= MAX_HELD) return;
    g_held[g_nheld].kind = kind;
    g_held[g_nheld].h = h;
    g_held[g_nheld].release_at = GetTickCount64() + (ULONGLONG)secs * 1000ull;
    g_nheld++;
}

static void release_due(int force)
{
    ULONGLONG now = GetTickCount64();
    for (int i = 0; i < g_nheld;) {
        if (force || now >= g_held[i].release_at) {
            uint32_t h = g_held[i].h;
            if (g_held[i].kind == 0) vcs_script_command(&scm_mark_car_as_no_longer_needed, &h);
            else vcs_script_command(&scm_mark_char_as_no_longer_needed, &h);
            g_held[i] = g_held[--g_nheld];
        } else {
            i++;
        }
    }
}

/* ---------------- events ---------------- */
static int ev_crazy_driver(float x1, float y1, float x2, float y2)
{
    Batch b;
    if (!batch_begin(&b)) return 0;
    Asm *a = &b.a;
    a_op(a, 0x01F6); a_f(a, x1); a_f(a, y1); a_f(a, x2); a_f(a, y2); a_i(a, -1); a_l(a, 0); /* GET_RANDOM_CAR_OF_TYPE_IN_AREA */
    uint8_t *j = a_if_minus1(a, 0);
    a_op(a, 0x0050); a_l(a, 0); a_f(a, 38.0f + (float)rnd_range(0, 14));   /* SET_CAR_CRUISE_SPEED */
    a_op(a, 0x0051); a_l(a, 0); a_i(a, 2);                                 /* SET_CAR_DRIVING_STYLE avoid cars, ignore lights */
    a_op(a, 0x0052); a_l(a, 0); a_i(a, 1);                                 /* SET_CAR_MISSION cruise */
    a_patch(a, j, a_here(a));
    if (!batch_run(&b, 3000)) return 0;
    if (b.out[0] == (uint32_t)-1) return 0;
    hold(0, b.out[0], 35);
    g_crazy_car = b.out[0];
    g_crazy_until = GetTickCount64() + 33000ull;
    vcs_plugin_log(g_files.log_path, "crazy driver: car 0x%x", b.out[0]);
    return 1;
}

static void crazy_tick(void)
{
    if (g_crazy_car == (uint32_t)-1) return;
    if (GetTickCount64() >= g_crazy_until) { g_crazy_car = (uint32_t)-1; return; }
    if ((rnd() % 3) != 0) return;
    /* temp actions: 3/4 handbrake turn, 6/7 turn, 9/10 swerve */
    static const int acts[] = { 9, 10, 9, 10, 6, 7, 3, 4 };
    int act = acts[rnd() % (sizeof(acts) / sizeof(acts[0]))];
    uint32_t h = g_crazy_car;
    vcs_script_command(&scm_set_car_temp_action, &h, act, rnd_range(400, 1200));
}

static int ev_road_rage(float x1, float y1, float x2, float y2)
{
    Batch b;
    if (!batch_begin(&b)) return 0;
    Asm *a = &b.a;
    a_op(a, 0x01F6); a_f(a, x1); a_f(a, y1); a_f(a, x2); a_f(a, y2); a_i(a, -1); a_l(a, 0);
    uint8_t *j0 = a_if_minus1(a, 0);
    a_op(a, 0x01F6); a_f(a, x1); a_f(a, y1); a_f(a, x2); a_f(a, y2); a_i(a, -1); a_l(a, 1);
    uint8_t *j1 = a_if_minus1(a, 1);
    a_op(a, 0x0050); a_l(a, 0); a_f(a, 40.0f);
    a_op(a, 0x0051); a_l(a, 0); a_i(a, 2);
    a_op(a, 0x01FA); a_l(a, 0); a_l(a, 1);       /* SET_CAR_RAM_CAR */
    a_op(a, 0x0050); a_l(a, 1); a_f(a, 32.0f);   /* victim speeds away */
    a_op(a, 0x0051); a_l(a, 1); a_i(a, 2);
    a_op(a, 0x0052); a_l(a, 1); a_i(a, 1);
    uint32_t end = 0;
    end = a_here(a);
    a_patch(a, j1, end);
    a_patch(a, j0, end);
    if (!batch_run(&b, 3000)) return 0;
    if (b.out[0] == (uint32_t)-1) return 0;
    if (b.out[1] == (uint32_t)-1) { hold(0, b.out[0], 0); return 0; }
    hold(0, b.out[0], 40);
    hold(0, b.out[1], 40);
    vcs_plugin_log(g_files.log_path, "road rage: car 0x%x rams car 0x%x", b.out[0], b.out[1]);
    return 1;
}

static int ev_police_chase(float x1, float y1, float x2, float y2)
{
    /* models (usually already in memory) */
    vcs_script_command(&scm_request_model, g_car_model_police);
    vcs_script_command(&scm_request_model, g_ped_model_cop);
    vcs_script_command(&scm_load_all_models_now);
    Sleep(300);

    Batch b;
    if (!batch_begin(&b)) return 0;
    Asm *a = &b.a;
    a_op(a, 0x01F6); a_f(a, x1); a_f(a, y1); a_f(a, x2); a_f(a, y2); a_i(a, -1); a_l(a, 0);
    uint8_t *j = a_if_minus1(a, 0);
    a_op(a, 0x0050); a_l(a, 0); a_f(a, 36.0f);
    a_op(a, 0x0051); a_l(a, 0); a_i(a, 2);
    a_op(a, 0x0052); a_l(a, 0); a_i(a, 1);
    a_op(a, 0x027F); a_l(a, 0); a_f(a, 0.0f); a_f(a, -28.0f); a_f(a, 0.0f); a_l(a, 1); a_l(a, 2); a_l(a, 3); /* GET_OFFSET_FROM_CAR_IN_WORLD_COORDS */
    a_op(a, 0x025B); a_l(a, 1); a_l(a, 2); a_l(a, 3); a_l(a, 1); a_l(a, 2); a_l(a, 3); a_l(a, 4); /* GET_CLOSEST_CAR_NODE_WITH_HEADING */
    a_op(a, 0x0048); a_i(a, g_car_model_police); a_l(a, 1); a_l(a, 2); a_l(a, 3); a_l(a, 5); /* CREATE_CAR */
    a_op(a, 0x00D1); a_l(a, 5); a_l(a, 4);                    /* SET_CAR_HEADING */
    a_op(a, 0x00A4); a_l(a, 5); a_i(a, g_pedtype_cop); a_i(a, g_ped_model_cop); a_l(a, 6); /* CREATE_CHAR_INSIDE_CAR */
    a_op(a, 0x022E); a_l(a, 5); a_i(a, 1);                    /* SWITCH_CAR_SIREN */
    a_op(a, 0x0050); a_l(a, 5); a_f(a, 45.0f);
    a_op(a, 0x0051); a_l(a, 5); a_i(a, 2);
    a_op(a, 0x01FA); a_l(a, 5); a_l(a, 0);                    /* SET_CAR_RAM_CAR */
    a_patch(a, j, a_here(a));
    a_op(a, 0x0162); a_i(a, g_car_model_police);              /* MARK_MODEL_AS_NO_LONGER_NEEDED */
    a_op(a, 0x0162); a_i(a, g_ped_model_cop);
    if (!batch_run(&b, 4000)) return 0;
    if (b.out[0] == (uint32_t)-1) return 0;
    hold(0, b.out[0], 70);
    hold(0, b.out[5], 70);
    hold(1, b.out[6], 70);
    vcs_plugin_log(g_files.log_path, "police chase: target car 0x%x, police car 0x%x, cop 0x%x",
                   b.out[0], b.out[5], b.out[6]);
    return 1;
}

static int ev_street_fight(float x1, float y1, float x2, float y2)
{
    static const int weapons[] = { 6, 6, 5, 9, 4, 19, 1 }; /* bat, bat, knife, machete, nightstick, pistol, knuckles */
    int weapon = weapons[rnd() % (sizeof(weapons) / sizeof(weapons[0]))];
    int mutual = (rnd() % 2) == 0;
    Batch b;
    if (!batch_begin(&b)) return 0;
    Asm *a = &b.a;
    a_op(a, 0x01C4); a_f(a, x1); a_f(a, y1); a_f(a, x2); a_f(a, y2); a_i(a, 1); a_i(a, 0); a_i(a, 0); a_l(a, 0); /* GET_RANDOM_CHAR_IN_AREA */
    uint8_t *j0 = a_if_minus1(a, 0);
    a_op(a, 0x01C4); a_f(a, x1); a_f(a, y1); a_f(a, x2); a_f(a, y2); a_i(a, 1); a_i(a, 0); a_i(a, 0); a_l(a, 1);
    uint8_t *j1 = a_if_minus1(a, 1);
    a_op(a, 0x0106); a_l(a, 0); a_i(a, weapon); a_i(a, weapon == 19 ? 30 : 1); /* GIVE_WEAPON_TO_CHAR */
    a_op(a, 0x00E4); a_l(a, 0); a_l(a, 1);                    /* SET_CHAR_OBJ_KILL_CHAR_ON_FOOT */
    if (mutual) {
        a_op(a, 0x00E4); a_l(a, 1); a_l(a, 0);
    } else {
        a_op(a, 0x00E6); a_l(a, 1); a_l(a, 0);                /* SET_CHAR_OBJ_FLEE_CHAR_ON_FOOT_ALWAYS */
    }
    uint32_t end = a_here(a);
    a_patch(a, j0, end);
    a_patch(a, j1, end);
    if (!batch_run(&b, 3000)) return 0;
    if (b.out[0] == (uint32_t)-1) return 0;
    if (b.out[1] == (uint32_t)-1) { hold(1, b.out[0], 0); return 0; }
    hold(1, b.out[0], 45);
    hold(1, b.out[1], 45);
    vcs_plugin_log(g_files.log_path, "street fight: ped 0x%x attacks ped 0x%x (weapon %d, %s)",
                   b.out[0], b.out[1], weapon, mutual ? "fight back" : "flees");
    return 1;
}

/* ---------------- main loop ---------------- */
static DWORD WINAPI worker(LPVOID arg)
{
    (void)arg;
    Sleep(15000);
    ULONGLONG next = GetTickCount64() + (ULONGLONG)rnd_range(g_int_min, g_int_max) * 1000ull;
    int last_mission = -1;
    for (;;) {
        Sleep(1000);
        release_due(0);
        crazy_tick();
        if (GetTickCount64() < next) continue;

        int m = on_mission();
        if (m != last_mission) {
            vcs_plugin_log(g_files.log_path, m ? "mission active: events paused" : "no mission: events enabled");
            last_mission = m;
        }
        float px, py, pz, fx, fy; int in_car;
        if (m || !player_pose(&px, &py, &pz, &fx, &fy, &in_car)) {
            next = GetTickCount64() + 10000ull;
            continue;
        }
        int total = g_w_crazy + g_w_chase + g_w_fight + g_w_rage;
        if (total <= 0) { next = GetTickCount64() + 60000ull; continue; }
        int ok = 0;
        for (int attempt = 0; attempt < 3 && !ok; attempt++) {
            float x1, y1, x2, y2;
            event_box(px, py, fx, fy, &x1, &y1, &x2, &y2);
            int r = rnd_range(1, total);
            if ((r -= g_w_crazy) <= 0) ok = ev_crazy_driver(x1, y1, x2, y2);
            else if ((r -= g_w_chase) <= 0) ok = ev_police_chase(x1, y1, x2, y2);
            else if ((r -= g_w_fight) <= 0) ok = ev_street_fight(x1, y1, x2, y2);
            else ok = ev_road_rage(x1, y1, x2, y2);
            if (!ok) Sleep(1500);
        }
        if (!ok) vcs_plugin_log(g_files.log_path, "no event possible here (nothing around)");
        next = GetTickCount64() + (ULONGLONG)(ok ? rnd_range(g_int_min, g_int_max) : 15) * 1000ull;
    }
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    if (!ctx || ctx->api_version < 3) return 0;
    g_base = ctx->base;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "events");
    DeleteFileA(g_files.log_path);
    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[Events]\r\n"
            "; delai entre deux evenements (secondes)\r\n"
            "interval_min=45\r\n"
            "interval_max=100\r\n"
            "; distance de la zone de recherche devant le joueur (metres)\r\n"
            "distance=70\r\n"
            "; frequence relative de chaque evenement (0 = desactive)\r\n"
            "crazy_driver=3\r\n"
            "police_chase=2\r\n"
            "street_fight=3\r\n"
            "road_rage=2\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }
    g_int_min = vcs_cfg_get_int(g_files.cfg_path, "Events", "interval_min", 45, 10, 3600);
    g_int_max = vcs_cfg_get_int(g_files.cfg_path, "Events", "interval_max", 100, 10, 3600);
    if (g_int_max < g_int_min) g_int_max = g_int_min;
    g_dist = vcs_cfg_get_float(g_files.cfg_path, "Events", "distance", 70.0f, 30.0f, 200.0f);
    g_w_crazy = vcs_cfg_get_int(g_files.cfg_path, "Events", "crazy_driver", 3, 0, 100);
    g_w_chase = vcs_cfg_get_int(g_files.cfg_path, "Events", "police_chase", 2, 0, 100);
    g_w_fight = vcs_cfg_get_int(g_files.cfg_path, "Events", "street_fight", 3, 0, 100);
    g_w_rage = vcs_cfg_get_int(g_files.cfg_path, "Events", "road_rage", 2, 0, 100);
    g_rng ^= GetTickCount() * 2654435761u;

    uintptr_t hit = 0;
    if (ctx->binary_hash == 0x4c051b2262126954ULL) {
        /* fast_fix2 (debug build): fixed RVAs */
        g_find_player_ped = (GetPedFn)(g_base + 0x641670);
        g_mission_flag_offset = (volatile int32_t *)(g_base + 0x192519c);
        if (memcmp((void *)g_find_player_ped, "\x40\x55\x57", 3)) {
            vcs_plugin_log(g_files.log_path, "ERROR: fast_fix2 FindPlayerPed layout differs");
            return 0;
        }
    } else if (!vcs_find_pattern_image(g_base, SIG_FIND_PLAYER_PED, &hit)) {
        vcs_plugin_log(g_files.log_path, "ERROR: FindPlayerPed not found");
        return 0;
    } else {
        g_find_player_ped = (GetPedFn)hit;
        if (vcs_find_pattern_image(g_base, SIG_DECLARE_MISSION_FLAG, &hit))
            g_mission_flag_offset = (volatile int32_t *)vcs_resolve_rip32(hit + 15, 6, 2);
        else
            vcs_plugin_log(g_files.log_path, "WARNING: mission flag not found, events also during missions");
    }

    if (!vcs_script_init(g_base)) {
        vcs_plugin_log(g_files.log_path, "ERROR: scripting init failed");
        return 0;
    }
    vcs_plugin_log(g_files.log_path, "events init: interval %d-%ds distance %.0f weights crazy=%d chase=%d fight=%d rage=%d",
                   g_int_min, g_int_max, g_dist, g_w_crazy, g_w_chase, g_w_fight, g_w_rage);
    HANDLE th = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (!th) return 0;
    CloseHandle(th);
    return 1;
}
