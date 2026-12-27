/*
 * modmenu.dll - in-game trainer menu for GTA VCS PC (fast_fix2 build).
 *
 * The menu is drawn with the game's own font right after the HUD (the call to
 * CHud::Draw inside Render2dStuff is redirected to hud_hook). Keys are read once
 * per frame on the game thread; anything that touches the game world is queued
 * to a worker thread that builds a small SCM script and lets the game's script
 * engine run it (same mechanism as events.dll), so the game stays consistent.
 *
 * Keys (default): F8 open/close, Up/Down or Num8/Num2 move, Left/Right or
 * Num4/Num6 change a value, Right/Num5/Num6 select, Left/Backspace/Num0 back.
 *
 * Config: plugins/modmenu.cfg. Log: plugins/modmenu.log
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include "vcsplugin.h"
#include "vcsscripting.h"

#define HASH_FAST_FIX2 0x4c051b2262126954ULL

static VCSPluginFiles g_files;
static uintptr_t g_base;

/* ---------------- game (fast_fix2 RVAs) ---------------- */
typedef void *(__fastcall *GetPedFn)(void);
typedef void (__fastcall *VoidFn)(void);
typedef float (__fastcall *FloatFn)(void);
typedef float (__fastcall *FloatFloatFn)(float);
typedef void (__fastcall *PrintStringFn)(float x, float y, const wchar_t *s, uint8_t unk);
typedef void (__fastcall *Set2fFn)(float, float);
typedef void (__fastcall *SetU32Fn)(uint32_t);
typedef void (__fastcall *SetI16Fn)(int16_t);
typedef void (__fastcall *SetFFn)(float);
typedef void (__fastcall *DrawRectFn)(const float *rect, const uint8_t *rgba);

static GetPedFn g_find_player_ped;
static VoidFn g_hud_draw;
static FloatFn g_aspect;
static FloatFloatFn g_scale_y;
static PrintStringFn g_print;
static Set2fFn g_set_scale;
static SetU32Fn g_set_color, g_set_drop_color;
static SetI16Fn g_set_style, g_set_drop_pos;
static VoidFn g_set_prop_on, g_set_left, g_set_centre_off, g_set_background_off;
static SetFFn g_set_wrapx;
static DrawRectFn g_draw_rect;
static volatile int32_t *g_scr_w, *g_scr_h;
static volatile float *g_font_alpha_fade;
static uint8_t ***g_ped_pool, ***g_car_pool;
static volatile int32_t *g_target_marker;
static uint8_t *g_traces;
static uint8_t *g_players;          /* CWorld::Players, 0x1b0 each */
static volatile uint8_t *g_player_idx;

#define PED_SIZE 0x970
#define CAR_SIZE 0x768
#define PED_HEALTH 0x46C
#define PED_ARMOUR 0x470
#define PED_IN_CAR 0x4E0
#define PED_CAR 0x4D8
#define PI_MAX_HEALTH 0x177

/* ---------------- config ---------------- */
static int g_key_toggle = VK_F8;

/* ---------------- menu state ---------------- */
enum { M_MAIN, M_PLAYER, M_VEHICLE, M_WEAPONS, M_WORLD, M_TELEPORT, M_COUNT };
enum { IT_SUB, IT_ACTION, IT_TOGGLE, IT_CHOICE };

enum {
    A_NONE, A_HEAL, A_GOD, A_NEVER_WANTED, A_WANTED_SET, A_MONEY, A_NEVER_TIRED, A_FAST_RELOAD,
    A_POLICE_IGNORE, A_ALL_IGNORE, A_SPAWN_CAR, A_REPAIR, A_CAR_GOD, A_FLIP, A_BOOST, A_COLOUR,
    A_GIVE_WEAPON, A_PACK_LIGHT, A_PACK_HEAVY, A_REMOVE_WEAPONS, A_TIME, A_FREEZE_TIME, A_WEATHER,
    A_SLOWMO, A_TP_MARKER, A_TP_SAVE, A_TP_LOAD
};

typedef struct {
    const wchar_t *label;
    int type;
    int action;         /* IT_ACTION / IT_TOGGLE / IT_CHOICE */
    volatile int *val;  /* IT_TOGGLE / IT_CHOICE */
    int vmin, vmax;     /* IT_CHOICE */
    int sub;            /* IT_SUB */
} Item;

static volatile int t_god, t_never_wanted, t_never_tired, t_fast_reload, t_police_ignore, t_all_ignore;
static volatile int t_car_god, t_freeze_time, t_slowmo;
static volatile int c_wanted = 0, c_car = 0, c_weapon = 0, c_hour = 12, c_weather = 0;

/* vehicles (default.ide 170..279) */
typedef struct { int id; const wchar_t *name; } Veh;
static const Veh g_vehicles[] = {
    {270,L"Infernus"},{172,L"Cheetah"},{175,L"Banshee"},{266,L"Comet"},{254,L"Stinger"},{256,L"Phoenix"},
    {187,L"Deluxo"},{274,L"Sentinel XS"},{206,L"Stallion"},{239,L"Voodoo"},{272,L"Sabre"},{273,L"Sabre Turbo"},
    {171,L"Admiral"},{192,L"Esperanto"},{195,L"Glendale"},{196,L"Greenwood"},{197,L"Hermes"},{199,L"Idaho"},
    {201,L"Manana"},{203,L"Oceanic"},{211,L"Sentinel"},{223,L"Moonbeam"},{228,L"Stretch"},{253,L"Virgo"},
    {271,L"Regina"},{276,L"Washington"},{267,L"Cuban Hermes"},{265,L"Cholo Sabre"},{269,L"Gang Burrito"},
    {200,L"Landstalker"},{209,L"Patriot"},{245,L"Sandking"},{259,L"Mesa"},{180,L"Bobcat"},{217,L"Walton"},
    {182,L"Burrito"},{210,L"Pony"},{224,L"Rumpo"},{242,L"Top Fun"},{186,L"Pimp"},{208,L"Bobo"},{170,L"6ATV"},
    {183,L"Cabbie"},{226,L"Taxi"},{177,L"Blista"},{176,L"Perennial"},{204,L"Vice Cheetah"},{207,L"Police"},
    {193,L"FBI Washington"},{268,L"FBI Rancher"},{234,L"Enforcer"},{218,L"Barracks"},{246,L"Rhino"},
    {194,L"Firetruck"},{227,L"Ambulance"},{240,L"Securicar"},{241,L"Trashmaster"},{216,L"Linerunner"},
    {220,L"Flatbed"},{221,L"Ammo Truck"},{235,L"Boxville"},{236,L"Benson"},{237,L"Coach"},{238,L"Mule"},
    {243,L"Yankee"},{244,L"Mr Whoopee"},{181,L"Dozer"},{251,L"Forklift"},{174,L"Baggage"},{184,L"Caddy"},
    {255,L"Bf Injection"},{212,L"PCJ 600"},{205,L"Sanchez"},{231,L"Angel"},{232,L"Freeway"},{252,L"Streetfighter"},
    {202,L"Moped"},{229,L"Faggio"},{190,L"Electra Glide H"},{191,L"Electra Glide V"},{230,L"Quad"},
    {178,L"BMX"},{179,L"BMX (2)"},{213,L"Maverick"},{261,L"Police Maverick"},{260,L"VCN Maverick"},
    {262,L"Sparrow"},{263,L"Sea Sparrow"},{275,L"Hunter"},{279,L"Chopper"},{188,L"Huey"},{189,L"Huey Hospital"},
    {173,L"Autogyro"},{222,L"Biplane"},{198,L"Hovercraft"},{219,L"Predator"},{215,L"Speeder"},{185,L"Speeder 2"},
    {214,L"Reefer"},{225,L"Yola"},{247,L"Dinghy"},{248,L"Marquis"},{249,L"Rio"},{250,L"Tropic"},{257,L"Squalo"},
    {258,L"Jetmax"},{264,L"Scarab"},{277,L"Coast Guard"},{278,L"Skimmer"},{233,L"Jetski"},
};
#define NVEH ((int)(sizeof(g_vehicles) / sizeof(g_vehicles[0])))

/* weapons: type, model, ammo */
typedef struct { int type, model, ammo; const wchar_t *name; } Wep;
static const Wep g_weapons[] = {
    {1,331,1,L"Poing americain"},{5,335,1,L"Couteau"},{6,336,1,L"Batte de baseball"},{3,333,1,L"Club de golf"},
    {4,334,1,L"Matraque"},{7,337,1,L"Hachette"},{9,339,1,L"Machette"},{10,340,1,L"Katana"},{11,341,1,L"Tronconneuse"},
    {19,346,300,L"Pistolet"},{20,347,200,L"Python"},{21,349,150,L"Fusil a pompe"},{22,350,150,L"Spas 12"},
    {23,351,150,L"Fusil a canon scie"},{24,353,600,L"Skorpion"},{25,354,600,L"Uzi"},{26,355,600,L"Ingram"},
    {27,356,600,L"MP5"},{28,352,600,L"M16"},{29,348,600,L"AK47"},{30,357,100,L"Fusil de precision"},
    {31,358,100,L"Fusil laser"},{32,359,50,L"Lance-roquettes"},{33,360,800,L"Lance-flammes"},{34,361,800,L"M249"},
    {35,362,1000,L"Minigun"},{12,342,30,L"Grenades"},{17,344,30,L"Cocktails Molotov"},{16,343,30,L"Gaz lacrymogene"},
    {14,368,10,L"Mines"},{38,364,100,L"Appareil photo"},{39,367,1,L"Jumelles"},
};
#define NWEP ((int)(sizeof(g_weapons) / sizeof(g_weapons[0])))
static const int g_pack_light[] = { 6, 19, 25, 21 };            /* bat, pistol, uzi, shotgun */
static const int g_pack_heavy[] = { 10, 29, 22, 30, 32, 35, 12 }; /* katana, ak, spas, sniper, rpg, minigun, grenades */

static const wchar_t *g_weather_names[] = {
    L"Normale", L"Soleil", L"Nuageux", L"Pluie", L"Brouillard", L"Grand soleil", L"Ouragan"
};

static const Item g_menu_main[] = {
    { L"Joueur", IT_SUB, 0, 0, 0, 0, M_PLAYER },
    { L"Vehicules", IT_SUB, 0, 0, 0, 0, M_VEHICLE },
    { L"Armes", IT_SUB, 0, 0, 0, 0, M_WEAPONS },
    { L"Monde", IT_SUB, 0, 0, 0, 0, M_WORLD },
    { L"Teleportation", IT_SUB, 0, 0, 0, 0, M_TELEPORT },
};
static const Item g_menu_player[] = {
    { L"Soigner (vie + armure)", IT_ACTION, A_HEAL },
    { L"Mode dieu", IT_TOGGLE, A_GOD, &t_god },
    { L"Jamais recherche", IT_TOGGLE, A_NEVER_WANTED, &t_never_wanted },
    { L"Niveau de recherche", IT_CHOICE, A_WANTED_SET, &c_wanted, 0, 6 },
    { L"+100 000 $", IT_ACTION, A_MONEY },
    { L"Jamais fatigue", IT_TOGGLE, A_NEVER_TIRED, &t_never_tired },
    { L"Rechargement rapide", IT_TOGGLE, A_FAST_RELOAD, &t_fast_reload },
    { L"Ignore par la police", IT_TOGGLE, A_POLICE_IGNORE, &t_police_ignore },
    { L"Ignore par tout le monde", IT_TOGGLE, A_ALL_IGNORE, &t_all_ignore },
};
static const Item g_menu_vehicle[] = {
    { L"Creer", IT_CHOICE, A_SPAWN_CAR, &c_car, 0, NVEH - 1 },
    { L"Reparer", IT_ACTION, A_REPAIR },
    { L"Vehicule invincible", IT_TOGGLE, A_CAR_GOD, &t_car_god },
    { L"Remettre sur les roues", IT_ACTION, A_FLIP },
    { L"Turbo", IT_ACTION, A_BOOST },
    { L"Couleur aleatoire", IT_ACTION, A_COLOUR },
};
static const Item g_menu_weapons[] = {
    { L"Donner", IT_CHOICE, A_GIVE_WEAPON, &c_weapon, 0, NWEP - 1 },
    { L"Pack de base", IT_ACTION, A_PACK_LIGHT },
    { L"Pack lourd", IT_ACTION, A_PACK_HEAVY },
    { L"Retirer toutes les armes", IT_ACTION, A_REMOVE_WEAPONS },
};
static const Item g_menu_world[] = {
    { L"Heure", IT_CHOICE, A_TIME, &c_hour, 0, 23 },
    { L"Figer l'heure", IT_TOGGLE, A_FREEZE_TIME, &t_freeze_time },
    { L"Meteo", IT_CHOICE, A_WEATHER, &c_weather, 0, 6 },
    { L"Ralenti", IT_TOGGLE, A_SLOWMO, &t_slowmo },
};
static const Item g_menu_teleport[] = {
    { L"Vers le marqueur de la carte", IT_ACTION, A_TP_MARKER },
    { L"Memoriser la position", IT_ACTION, A_TP_SAVE },
    { L"Revenir a la position memorisee", IT_ACTION, A_TP_LOAD },
};

typedef struct { const wchar_t *title; const Item *items; int count; } Menu;
static const Menu g_menus[M_COUNT] = {
    { L"MOD MENU", g_menu_main, 5 },
    { L"JOUEUR", g_menu_player, sizeof(g_menu_player) / sizeof(Item) },
    { L"VEHICULES", g_menu_vehicle, sizeof(g_menu_vehicle) / sizeof(Item) },
    { L"ARMES", g_menu_weapons, sizeof(g_menu_weapons) / sizeof(Item) },
    { L"MONDE", g_menu_world, sizeof(g_menu_world) / sizeof(Item) },
    { L"TELEPORTATION", g_menu_teleport, sizeof(g_menu_teleport) / sizeof(Item) },
};

static int g_open;
static int g_cur_menu = M_MAIN;
static int g_sel[M_COUNT];
static int g_stack[8], g_depth;

static wchar_t g_note[96];
static volatile ULONGLONG g_note_until;

static void note(const wchar_t *fmt, ...)
{
    wchar_t buf[96];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, 95, fmt, ap);
    va_end(ap);
    buf[95] = 0;
    memcpy(g_note, buf, sizeof(buf));
    g_note_until = GetTickCount64() + 3000;
}

/* ---------------- action queue (render thread -> worker) ---------------- */
#define QN 64
static volatile LONG q_head, q_tail;
static int q_act[QN], q_arg[QN];

static void push_action(int a, int arg)
{
    LONG h = q_head;
    if (h - q_tail >= QN) return;
    q_act[h % QN] = a;
    q_arg[h % QN] = arg;
    MemoryBarrier();
    InterlockedExchange(&q_head, h + 1);
}

static int pop_action(int *a, int *arg)
{
    LONG t = q_tail;
    if (t == q_head) return 0;
    MemoryBarrier();
    *a = q_act[t % QN];
    *arg = q_arg[t % QN];
    InterlockedExchange(&q_tail, t + 1);
    return 1;
}

/* ---------------- player helpers ---------------- */
static uint8_t *player_ped(void)
{
    return g_find_player_ped ? (uint8_t *)g_find_player_ped() : NULL;
}

static uint8_t *player_info(void)
{
    return g_players + (size_t)*g_player_idx * 0x1B0;
}

static int pool_handle(uint8_t ***pool_ptr, uint8_t *obj, size_t stride)
{
    uint8_t **pool = *pool_ptr;
    if (!pool || !obj) return -1;
    uint8_t *objs = pool[0], *flags = pool[1];
    if (!objs || !flags || obj < objs) return -1;
    size_t idx = (size_t)(obj - objs) / stride;
    if (idx > 0xFFFF || objs + idx * stride != obj) return -1;
    return (int)(idx << 8) | flags[idx];
}

static int player_handle(void) { return pool_handle(g_ped_pool, player_ped(), PED_SIZE); }

static uint8_t *player_car(void)
{
    uint8_t *ped = player_ped();
    if (!ped || !*(volatile uint8_t *)(ped + PED_IN_CAR)) return NULL;
    return *(uint8_t **)(ped + PED_CAR);
}

static int player_car_handle(void) { return pool_handle(g_car_pool, player_car(), CAR_SIZE); }

static float player_max_health(void)
{
    int m = player_info()[PI_MAX_HEALTH];
    return (float)(m < 100 ? 100 : m);
}

/* ---------------- tiny SCM assembler (same as events.dll) ---------------- */
typedef struct {
    uint8_t *p, *end, *start;
    uint32_t ip0;
    int overflow;
} Asm;

static void a_u8(Asm *a, uint8_t v) { if (a->p < a->end) *a->p++ = v; else a->overflow = 1; }
static void a_op(Asm *a, uint16_t op) { a_u8(a, (uint8_t)op); a_u8(a, (uint8_t)(op >> 8)); }
static void a_i(Asm *a, int32_t v) { a_u8(a, 0x06); for (int i = 0; i < 4; i++) a_u8(a, (uint8_t)((uint32_t)v >> (8 * i))); }
static void a_f(Asm *a, float f) { int32_t v; memcpy(&v, &f, 4); a_i(a, v); }
static void a_l(Asm *a, int n) { a_u8(a, (uint8_t)(0x0D + n)); }

#define NLOC 4
typedef struct { int slot; Asm a; uint32_t *out; } Batch;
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

/* run and wait until the game executed it (scripts do not run while paused) */
static int batch_run(Batch *b)
{
    VCSScriptRuntime *rt = vcs_script_rt();
    VCSScriptCallSlot *cs = &rt->call_slots[b->slot];
    a_op(&b->a, VCS_SCRIPT_INTERNAL_DONE); a_i(&b->a, b->slot);
    a_op(&b->a, 0x0023); /* TERMINATE_THIS_SCRIPT */
    if (b->a.overflow || !vcs_script_queue_push(b->a.ip0)) {
        for (int i = 0; i < NLOC; i++) cs->out_ptrs[i] = NULL;
        InterlockedExchange(&cs->busy, 0);
        vcs_plugin_log(g_files.log_path, "script not started (%s)", b->a.overflow ? "too long" : "queue full");
        return 0;
    }
    while (cs->busy) Sleep(10);
    return 1;
}

/* SCM opcodes (VCS numbering, Sanny Builder library) */
enum {
    OP_SET_CHAR_COORDINATES = 0x0044, OP_CREATE_CAR = 0x0048, OP_SET_CAR_COORDINATES = 0x004E,
    OP_SET_TIME_OF_DAY = 0x005B, OP_GET_TIME_OF_DAY = 0x005A, OP_ADD_SCORE = 0x0094,
    OP_ALTER_WANTED_LEVEL = 0x0098, OP_CLEAR_WANTED_LEVEL = 0x009B, OP_SET_TIME_SCALE = 0x00B8,
    OP_GET_CAR_HEADING = 0x00D0, OP_SET_CAR_HEADING = 0x00D1, OP_GIVE_WEAPON_TO_CHAR = 0x0106,
    OP_FORCE_WEATHER_NOW = 0x0109, OP_RELEASE_WEATHER = 0x010A, OP_MARK_CAR_AS_NO_LONGER_NEEDED = 0x0113,
    OP_SET_MAX_WANTED_LEVEL = 0x0128, OP_SET_POLICE_IGNORE_PLAYER = 0x012E, OP_SET_CAR_HEALTH = 0x014C,
    OP_CHANGE_CAR_COLOUR = 0x0150, OP_REQUEST_MODEL = 0x0160, OP_MARK_MODEL_AS_NO_LONGER_NEEDED = 0x0162,
    OP_SET_CHAR_PROOFS = 0x01B1, OP_SET_CAR_PROOFS = 0x01B2, OP_GET_GROUND_Z_FOR_3D_COORD = 0x01BB,
    OP_SET_PLAYER_NEVER_GETS_TIRED = 0x01FB, OP_SET_PLAYER_FAST_RELOAD = 0x01FC, OP_ADD_ARMOUR_TO_CHAR = 0x0213,
    OP_WARP_CHAR_FROM_CAR_TO_COORD = 0x0216, OP_WARP_CHAR_INTO_CAR = 0x021C, OP_LOAD_ALL_MODELS_NOW = 0x0228,
    OP_SET_EVERYONE_IGNORE_PLAYER = 0x024A, OP_LOAD_SCENE = 0x0253, OP_REMOVE_ALL_CHAR_WEAPONS = 0x02D4,
    OP_SET_CAR_FORWARD_SPEED = 0x02E9,
};

/* run a one-command script with integer/float args: fmt chars i = int, f = float */
static int run_cmd(uint16_t op, const char *fmt, ...)
{
    Batch b;
    if (!batch_begin(&b)) return 0;
    a_op(&b.a, op);
    va_list ap;
    va_start(ap, fmt);
    for (const char *c = fmt; *c; c++) {
        if (*c == 'i') a_i(&b.a, va_arg(ap, int));
        else a_f(&b.a, (float)va_arg(ap, double));
    }
    va_end(ap);
    return batch_run(&b);
}

/* ---------------- actions (worker thread) ---------------- */
static int g_saved_pos;
static float g_save_x, g_save_y, g_save_z;

static void entity_pos(uint8_t *e, float *x, float *y, float *z)
{
    *x = *(volatile float *)(e + 0x38);
    *y = *(volatile float *)(e + 0x3C);
    *z = *(volatile float *)(e + 0x40);
}

static int give_weapon(int ph, int wi)
{
    const Wep *w = &g_weapons[wi];
    Batch b;
    if (!batch_begin(&b)) return 0;
    a_op(&b.a, OP_REQUEST_MODEL); a_i(&b.a, w->model);
    a_op(&b.a, OP_LOAD_ALL_MODELS_NOW);
    a_op(&b.a, OP_GIVE_WEAPON_TO_CHAR); a_i(&b.a, ph); a_i(&b.a, w->type); a_i(&b.a, w->ammo);
    a_op(&b.a, OP_MARK_MODEL_AS_NO_LONGER_NEEDED); a_i(&b.a, w->model);
    return batch_run(&b);
}

static int find_weapon(int type)
{
    for (int i = 0; i < NWEP; i++) if (g_weapons[i].type == type) return i;
    return -1;
}

static void teleport(int ph, float x, float y, float z_hint)
{
    Batch b;
    if (!batch_begin(&b)) return;
    a_op(&b.a, OP_LOAD_SCENE); a_f(&b.a, x); a_f(&b.a, y); a_f(&b.a, z_hint);
    a_op(&b.a, OP_GET_GROUND_Z_FOR_3D_COORD); a_f(&b.a, x); a_f(&b.a, y); a_f(&b.a, 1000.0f); a_l(&b.a, 0);
    if (!batch_run(&b)) return;
    float gz;
    memcpy(&gz, &b.out[0], 4);
    float z = (b.out[0] != (uint32_t)-1 && gz > -100.0f && gz < 900.0f && gz != 0.0f) ? gz + 1.0f : z_hint;
    int ch = player_car_handle();
    if (ch >= 0) run_cmd(OP_SET_CAR_COORDINATES, "ifff", ch, x, y, z);
    else run_cmd(OP_SET_CHAR_COORDINATES, "ifff", ph, x, y, z);
}

static int marker_pos(float *x, float *y)
{
    int32_t tm = *g_target_marker;
    if (tm == -1) return 0;
    int idx = tm & 0xFFFF;
    if (idx < 0 || idx >= 75) return 0;
    uint8_t *bl = g_traces + (size_t)idx * 0x38;
    if (!bl[0x27]) return 0;
    *x = *(float *)(bl + 0x18);
    *y = *(float *)(bl + 0x1C);
    return 1;
}

static void do_action(int a, int arg)
{
    uint8_t *ped = player_ped();
    int ph = player_handle();
    if (!ped || ph < 0) { note(L"Pas de joueur"); return; }
    int ch = player_car_handle();
    switch (a) {
    case A_HEAL:
        *(volatile float *)(ped + PED_HEALTH) = player_max_health();
        run_cmd(OP_ADD_ARMOUR_TO_CHAR, "ii", ph, 200);
        note(L"Soigne");
        break;
    case A_GOD:
        run_cmd(OP_SET_CHAR_PROOFS, "iiiiii", ph, arg, arg, arg, arg, arg);
        note(arg ? L"Mode dieu active" : L"Mode dieu desactive");
        break;
    case A_NEVER_WANTED:
        if (arg) { run_cmd(OP_CLEAR_WANTED_LEVEL, "i", ph); run_cmd(OP_SET_MAX_WANTED_LEVEL, "i", 0); }
        else run_cmd(OP_SET_MAX_WANTED_LEVEL, "i", 6);
        note(arg ? L"Plus jamais recherche" : L"Recherche normale");
        break;
    case A_WANTED_SET:
        if (t_never_wanted) { note(L"Desactive d'abord \"Jamais recherche\""); break; }
        run_cmd(OP_CLEAR_WANTED_LEVEL, "i", ph);
        if (arg > 0) run_cmd(OP_ALTER_WANTED_LEVEL, "ii", ph, arg);
        note(L"Niveau de recherche : %d", arg);
        break;
    case A_MONEY:
        run_cmd(OP_ADD_SCORE, "ii", ph, 100000);
        note(L"+100 000 $");
        break;
    case A_NEVER_TIRED: run_cmd(OP_SET_PLAYER_NEVER_GETS_TIRED, "ii", ph, arg); break;
    case A_FAST_RELOAD: run_cmd(OP_SET_PLAYER_FAST_RELOAD, "ii", ph, arg); break;
    case A_POLICE_IGNORE: run_cmd(OP_SET_POLICE_IGNORE_PLAYER, "ii", ph, arg); break;
    case A_ALL_IGNORE: run_cmd(OP_SET_EVERYONE_IGNORE_PLAYER, "ii", ph, arg); break;
    case A_SPAWN_CAR: {
        const Veh *v = &g_vehicles[arg];
        uint8_t *src = ch >= 0 ? player_car() : ped;
        float x, y, z;
        entity_pos(src, &x, &y, &z);
        float fx = *(volatile float *)(src + 0x18), fy = *(volatile float *)(src + 0x1C);
        float l = sqrtf(fx * fx + fy * fy);
        if (l < 0.01f) { fx = 0.0f; fy = 1.0f; } else { fx /= l; fy /= l; }
        float d = ch >= 0 ? 7.0f : 4.0f;
        float cx = x + fx * d, cy = y + fy * d, cz = z + 1.0f;
        float heading = atan2f(-fx, fy) * 57.29578f;
        if (heading < 0.0f) heading += 360.0f;
        Batch b;
        if (!batch_begin(&b)) break;
        Asm *s = &b.a;
        a_op(s, OP_REQUEST_MODEL); a_i(s, v->id);
        a_op(s, OP_LOAD_ALL_MODELS_NOW);
        a_op(s, OP_CREATE_CAR); a_i(s, v->id); a_f(s, cx); a_f(s, cy); a_f(s, cz); a_l(s, 0);
        a_op(s, OP_SET_CAR_HEADING); a_l(s, 0); a_f(s, heading);
        if (ch >= 0) { a_op(s, OP_WARP_CHAR_FROM_CAR_TO_COORD); a_i(s, ph); a_f(s, cx); a_f(s, cy); a_f(s, cz + 2.0f); }
        a_op(s, OP_WARP_CHAR_INTO_CAR); a_i(s, ph); a_l(s, 0);
        a_op(s, OP_MARK_MODEL_AS_NO_LONGER_NEEDED); a_i(s, v->id);
        a_op(s, OP_MARK_CAR_AS_NO_LONGER_NEEDED); a_l(s, 0);
        if (batch_run(&b) && b.out[0] != (uint32_t)-1) note(L"%ls cree", v->name);
        else note(L"Impossible de creer %ls ici", v->name);
        vcs_plugin_log(g_files.log_path, "spawn model %d -> car 0x%x", v->id, b.out[0]);
        break;
    }
    case A_REPAIR:
        if (ch < 0) { note(L"Tu n'es pas dans un vehicule"); break; }
        run_cmd(OP_SET_CAR_HEALTH, "ii", ch, 1000);
        note(L"Vehicule repare (moteur)");
        break;
    case A_CAR_GOD:
        if (!arg && ch >= 0) run_cmd(OP_SET_CAR_PROOFS, "iiiiii", ch, 0, 0, 0, 0, 0);
        note(arg ? L"Vehicule invincible active" : L"Vehicule invincible desactive");
        break;
    case A_FLIP: {
        if (ch < 0) { note(L"Tu n'es pas dans un vehicule"); break; }
        Batch b;
        if (!batch_begin(&b)) break;
        a_op(&b.a, OP_GET_CAR_HEADING); a_i(&b.a, ch); a_l(&b.a, 0);
        a_op(&b.a, OP_SET_CAR_HEADING); a_i(&b.a, ch); a_l(&b.a, 0);
        batch_run(&b);
        note(L"Vehicule remis droit");
        break;
    }
    case A_BOOST:
        if (ch < 0) { note(L"Tu n'es pas dans un vehicule"); break; }
        run_cmd(OP_SET_CAR_FORWARD_SPEED, "if", ch, 45.0);
        break;
    case A_COLOUR:
        if (ch < 0) { note(L"Tu n'es pas dans un vehicule"); break; }
        run_cmd(OP_CHANGE_CAR_COLOUR, "iii", ch, (int)(GetTickCount() % 95), (int)((GetTickCount() / 7) % 95));
        break;
    case A_GIVE_WEAPON:
        if (give_weapon(ph, arg)) note(L"%ls", g_weapons[arg].name);
        break;
    case A_PACK_LIGHT: case A_PACK_HEAVY: {
        const int *list = a == A_PACK_LIGHT ? g_pack_light : g_pack_heavy;
        int n = a == A_PACK_LIGHT ? (int)(sizeof(g_pack_light) / sizeof(int)) : (int)(sizeof(g_pack_heavy) / sizeof(int));
        for (int i = 0; i < n; i++) { int w = find_weapon(list[i]); if (w >= 0) give_weapon(ph, w); }
        note(L"Armes donnees");
        break;
    }
    case A_REMOVE_WEAPONS:
        run_cmd(OP_REMOVE_ALL_CHAR_WEAPONS, "i", ph);
        note(L"Armes retirees");
        break;
    case A_TIME:
        run_cmd(OP_SET_TIME_OF_DAY, "ii", arg, 0);
        note(L"Il est %02d:00", arg);
        break;
    case A_FREEZE_TIME: break;
    case A_WEATHER:
        if (arg == 0) run_cmd(OP_RELEASE_WEATHER, "");
        else run_cmd(OP_FORCE_WEATHER_NOW, "i", arg - 1);
        note(L"Meteo : %ls", g_weather_names[arg]);
        break;
    case A_SLOWMO:
        run_cmd(OP_SET_TIME_SCALE, "f", arg ? 0.5 : 1.0);
        break;
    case A_TP_MARKER: {
        float x, y;
        if (!marker_pos(&x, &y)) { note(L"Place d'abord un marqueur sur la carte"); break; }
        teleport(ph, x, y, 20.0f);
        note(L"Teleporte");
        break;
    }
    case A_TP_SAVE:
        entity_pos(ch >= 0 ? player_car() : ped, &g_save_x, &g_save_y, &g_save_z);
        g_saved_pos = 1;
        note(L"Position memorisee");
        break;
    case A_TP_LOAD:
        if (!g_saved_pos) { note(L"Aucune position memorisee"); break; }
        teleport(ph, g_save_x, g_save_y, g_save_z + 1.0f);
        note(L"Teleporte");
        break;
    }
}

static DWORD WINAPI worker(LPVOID arg)
{
    (void)arg;
    ULONGLONG next_tick = 0, next_proofs = 0;
    int frozen_h = -1, frozen_m = 0;
    for (;;) {
        int a, v;
        while (pop_action(&a, &v)) do_action(a, v);
        Sleep(50);
        ULONGLONG now = GetTickCount64();
        if (now < next_tick) continue;
        next_tick = now + 1000;
        int ph = player_handle();
        if (ph < 0) continue;
        if (t_never_wanted) run_cmd(OP_CLEAR_WANTED_LEVEL, "i", ph);
        if (t_god && now >= next_proofs) {   /* missions may reset proofs */
            run_cmd(OP_SET_CHAR_PROOFS, "iiiiii", ph, 1, 1, 1, 1, 1);
            next_proofs = now + 5000;
        }
        if (t_car_god) {
            int ch = player_car_handle();
            if (ch >= 0) {
                run_cmd(OP_SET_CAR_PROOFS, "iiiiii", ch, 1, 1, 1, 1, 1);
                run_cmd(OP_SET_CAR_HEALTH, "ii", ch, 1000);
            }
        }
        if (t_freeze_time) {
            if (frozen_h < 0) {
                Batch b;
                if (batch_begin(&b)) {
                    a_op(&b.a, OP_GET_TIME_OF_DAY); a_l(&b.a, 0); a_l(&b.a, 1);
                    if (batch_run(&b)) { frozen_h = (int)b.out[0]; frozen_m = (int)b.out[1]; }
                }
            } else {
                run_cmd(OP_SET_TIME_OF_DAY, "ii", frozen_h, frozen_m);
            }
        } else {
            frozen_h = -1;
        }
    }
}

/* ---------------- input (game thread) ---------------- */
static int game_focused(void)
{
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (!w) return 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

typedef struct { int vk1, vk2, vk3; int down; ULONGLONG next; } Key;
static Key k_toggle, k_up, k_down, k_left, k_right, k_select, k_back;

/* 1 on press, then auto-repeat while held (repeat=1) */
static int key_hit(Key *k, int repeat)
{
    int d = (k->vk1 && (GetAsyncKeyState(k->vk1) & 0x8000)) ||
            (k->vk2 && (GetAsyncKeyState(k->vk2) & 0x8000)) ||
            (k->vk3 && (GetAsyncKeyState(k->vk3) & 0x8000));
    ULONGLONG now = GetTickCount64();
    if (!d) { k->down = 0; return 0; }
    if (!k->down) { k->down = 1; k->next = now + 350; return 1; }
    if (repeat && now >= k->next) { k->next = now + 70; return 1; }
    return 0;
}

static void menu_input(void)
{
    if (!game_focused()) return;
    if (key_hit(&k_toggle, 0)) {
        g_open = !g_open;
        vcs_plugin_log(g_files.log_path, "menu %s", g_open ? "open" : "closed");
        return;
    }
    if (!g_open) return;
    const Menu *m = &g_menus[g_cur_menu];
    int *sel = &g_sel[g_cur_menu];
    if (key_hit(&k_up, 1)) *sel = (*sel + m->count - 1) % m->count;
    if (key_hit(&k_down, 1)) *sel = (*sel + 1) % m->count;
    const Item *it = &m->items[*sel];
    int left = key_hit(&k_left, 1), right = key_hit(&k_right, 1);
    int select = key_hit(&k_select, 0), back = key_hit(&k_back, 0);

    if (it->type == IT_CHOICE && (left || right)) {
        int span = it->vmax - it->vmin + 1;
        int v = *it->val - it->vmin + (right ? 1 : -1);
        *it->val = it->vmin + (v % span + span) % span;
        return;
    }
    if (back || (left && it->type != IT_CHOICE)) {
        if (g_depth > 0) g_cur_menu = g_stack[--g_depth];
        else g_open = 0;
        return;
    }
    if (select || (right && it->type != IT_CHOICE)) {
        switch (it->type) {
        case IT_SUB:
            if (g_depth < 8) { g_stack[g_depth++] = g_cur_menu; g_cur_menu = it->sub; }
            break;
        case IT_ACTION:
            push_action(it->action, 0);
            break;
        case IT_TOGGLE:
            *it->val = !*it->val;
            push_action(it->action, *it->val);
            break;
        case IT_CHOICE:
            push_action(it->action, *it->val);
            break;
        }
    }
}

/* ---------------- drawing (game thread) ---------------- */
static uint32_t rgba(int r, int g, int b, int a) { return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24); }

static void rect(float x1, float y1, float x2, float y2, int r, int g, int b, int a)
{
    float rc[4] = { x1, y2, x2, y1 }; /* left, bottom(max y), right, top(min y) */
    uint8_t c[4] = { (uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a };
    g_draw_rect(rc, c);
}

static void text(float x, float y, const wchar_t *s, uint32_t col, int right_align, float wrap)
{
    g_set_color(col);
    if (right_align) {
        ((VoidFn)(g_base + 0x7e6a30))();       /* CFont::SetRightJustifyOn: x = right edge */
        ((SetFFn)(g_base + 0x7e6a80))(0.0f);   /* CFont::SetRightJustifyWrap */
        (void)wrap;
    } else {
        g_set_left();
        g_set_wrapx(wrap);
    }
    g_print(x, y, s, 0);
}

static void item_value(const Item *it, wchar_t *buf, size_t n)
{
    buf[0] = 0;
    switch (it->type) {
    case IT_SUB: wcsncpy(buf, L">", n); break;
    case IT_TOGGLE: wcsncpy(buf, *it->val ? L"ON" : L"OFF", n); break;
    case IT_CHOICE:
        switch (it->action) {
        case A_SPAWN_CAR: _snwprintf(buf, n, L"< %ls >", g_vehicles[*it->val].name); break;
        case A_GIVE_WEAPON: _snwprintf(buf, n, L"< %ls >", g_weapons[*it->val].name); break;
        case A_TIME: _snwprintf(buf, n, L"< %02d:00 >", *it->val); break;
        case A_WEATHER: _snwprintf(buf, n, L"< %ls >", g_weather_names[*it->val]); break;
        default: _snwprintf(buf, n, L"< %d >", *it->val); break;
        }
        buf[n - 1] = 0;
        break;
    }
}

static void menu_draw(void)
{
    int sw = *g_scr_w, sh = *g_scr_h;
    if (sw <= 0 || sh <= 0) return;
    float u = (float)sh / 448.0f;                       /* 1 unit = 1 px at 448 lines */
    float sx = 0.42f * ((float)sw / 640.0f) * (4.0f / 3.0f) / g_aspect();
    float sy = 0.78f * (float)sh / 448.0f;
    const Menu *m = &g_menus[g_cur_menu];
    float x0 = 24.0f * u, y0 = 128.0f * u, w = 250.0f * u, row = 16.0f * u;
    float pad = 6.0f * u;

    float saved_fade = *g_font_alpha_fade;
    *g_font_alpha_fade = 255.0f;
    g_set_background_off();
    g_set_prop_on();
    g_set_centre_off();
    g_set_style(1);
    g_set_drop_pos(1);
    g_set_drop_color(rgba(0, 0, 0, 255));

    /* panel */
    float h = row * (float)(m->count + 1) + pad * 2.0f + row * 0.4f;
    rect(x0, y0, x0 + w, y0 + h, 0, 0, 0, 175);
    rect(x0, y0, x0 + w, y0 + row + pad, 190, 40, 120, 230);   /* title bar (VCS pink) */

    g_set_scale(sx * 1.15f, sy * 1.15f);
    text(x0 + pad, y0 + pad * 0.5f, m->title, rgba(255, 255, 255, 255), 0, (float)sw);
    g_set_scale(sx, sy);

    float y = y0 + row + pad * 1.6f;
    int sel = g_sel[g_cur_menu];
    for (int i = 0; i < m->count; i++) {
        const Item *it = &m->items[i];
        int on = i == sel;
        if (on) rect(x0 + 2.0f * u, y - 1.5f * u, x0 + w - 2.0f * u, y + row - 1.5f * u, 255, 255, 255, 60);
        uint32_t col = on ? rgba(255, 200, 70, 255) : rgba(235, 235, 235, 255);
        text(x0 + pad, y, it->label, col, 0, (float)sw);
        wchar_t v[64];
        item_value(it, v, 64);
        if (v[0]) {
            uint32_t vc = col;
            if (it->type == IT_TOGGLE) vc = *it->val ? rgba(90, 230, 90, 255) : rgba(200, 90, 90, 255);
            text(x0 + w - pad, y, v, vc, 1, x0 + w - pad);
        }
        y += row;
    }
    if (GetTickCount64() < g_note_until) {
        rect(x0, y0 + h + 4.0f * u, x0 + w, y0 + h + 4.0f * u + row + pad, 0, 0, 0, 175);
        text(x0 + pad, y0 + h + 4.0f * u + pad * 0.5f, g_note, rgba(255, 255, 255, 255), 0, (float)sw);
    }
    g_set_left();
    *g_font_alpha_fade = saved_fade;
}

static void note_draw(void)
{
    int sw = *g_scr_w, sh = *g_scr_h;
    if (sw <= 0 || sh <= 0) return;
    float u = (float)sh / 448.0f;
    float sx = 0.42f * ((float)sw / 640.0f) * (4.0f / 3.0f) / g_aspect();
    float sy = 0.78f * (float)sh / 448.0f;
    float saved_fade = *g_font_alpha_fade;
    *g_font_alpha_fade = 255.0f;
    g_set_background_off();
    g_set_prop_on();
    g_set_centre_off();
    g_set_style(1);
    g_set_drop_pos(1);
    g_set_drop_color(rgba(0, 0, 0, 255));
    g_set_scale(sx, sy);
    text(24.0f * u, 128.0f * u, g_note, rgba(255, 255, 255, 255), 0, (float)sw);
    *g_font_alpha_fade = saved_fade;
}

static volatile int g_first_frame = 1;

static void __fastcall hud_hook(void)
{
    g_hud_draw();
    if (g_first_frame) {
        g_first_frame = 0;
        vcs_plugin_log(g_files.log_path, "HUD hook active (%dx%d)", *g_scr_w, *g_scr_h);
    }
    menu_input();
    if (t_god) {
        uint8_t *ped = player_ped();
        if (ped) {
            float mh = player_max_health();
            if (*(volatile float *)(ped + PED_HEALTH) < mh) *(volatile float *)(ped + PED_HEALTH) = mh;
        }
    }
    if (g_open) menu_draw();
    else if (GetTickCount64() < g_note_until) note_draw();
}

/* ---------------- crash guard ----------------
 * cTransmission::CalculateDriveAcceleration(trans, gas, gear*, ...) calls itself after
 * each gear change and trusts the gear it is given. A vehicle whose gear is above its
 * gear count reads past the table and can shift up and down forever (stack overflow).
 * The call thunk is redirected to a stub that limits *gear to trans->nNumberOfGears. */
static int install_gear_guard(uintptr_t b)
{
    uintptr_t thunk = b + 0x3ae9b9, fn = b + 0x90cbc0;
    if (*(uint8_t *)thunk != 0xE9 || thunk + 5 + *(int32_t *)(thunk + 1) != fn) return 0;
    uint8_t *t = (uint8_t *)vcs_alloc_near(thunk, b, 64);
    if (!t) return 0;
    static const uint8_t code[] = {
        0x41,0x8A,0x00,         /* mov al, [r8]        */
        0x3A,0x41,0x4A,         /* cmp al, [rcx+0x4A]  */
        0x76,0x06,              /* jbe ok              */
        0x8A,0x41,0x4A,         /* mov al, [rcx+0x4A]  */
        0x41,0x88,0x00,         /* mov [r8], al        */
        0xE9                    /* ok: jmp original    */
    };
    memcpy(t, code, sizeof(code));
    int32_t d = (int32_t)((intptr_t)fn - (intptr_t)(t + sizeof(code) + 4));
    memcpy(t + sizeof(code), &d, 4);
    FlushInstructionCache(GetCurrentProcess(), t, 64);
    int32_t rel = (int32_t)((intptr_t)t - (intptr_t)(thunk + 5));
    return vcs_write_bytes(thunk + 1, &rel, 4);
}

/* ---------------- init ---------------- */
static int expect(uintptr_t a, const char *bytes, size_t n, const char *what)
{
    if (memcmp((const void *)a, bytes, n) == 0) return 1;
    vcs_plugin_log(g_files.log_path, "ERROR: %s: unexpected bytes, nothing patched", what);
    return 0;
}

__declspec(dllexport) int VCSPLUGIN_Init(const VCSPLUGIN_Context *ctx)
{
    if (!ctx || ctx->api_version < 3) return 0;
    g_base = ctx->base;
    vcs_plugin_files_init(&g_files, (const void *)&VCSPLUGIN_Init, "modmenu");
    DeleteFileA(g_files.log_path);
    if (GetFileAttributesA(g_files.cfg_path) == INVALID_FILE_ATTRIBUTES) {
        static const char def[] =
            "[ModMenu]\r\n"
            "; touche pour ouvrir/fermer le menu (code de touche virtuelle Windows)\r\n"
            "; 0x77 = F8, 0x76 = F7, 0x75 = F6, 0x74 = F5, 0x2D = Inser\r\n"
            "toggle_key=0x77\r\n";
        vcs_cfg_write_file(g_files.cfg_path, def, sizeof(def) - 1);
    }
    char kb[32];
    vcs_cfg_get_string(g_files.cfg_path, "ModMenu", "toggle_key", "0x77", kb, sizeof(kb));
    g_key_toggle = (int)strtol(kb, NULL, 0);
    if (g_key_toggle <= 0 || g_key_toggle > 0xFE) g_key_toggle = VK_F8;

    if (ctx->binary_hash != HASH_FAST_FIX2) {
        vcs_plugin_log(g_files.log_path, "ERROR: this game build is not supported yet (fast_fix2 only)");
        return 0;
    }
    uintptr_t b = g_base;
    uintptr_t call = b + 0x69cce7;
    if (!expect(call, "\xE8", 1, "HUD draw call") ||
        (uintptr_t)(call + 5 + *(int32_t *)(call + 1)) != b + 0x3b202d ||
        !expect(b + 0x641670, "\x40\x55\x57", 3, "FindPlayerPed") ||
        !expect(b + 0x7e2710, "\x44\x88\x4C\x24\x20\x4C\x89\x44\x24\x18", 10, "CFont::PrintString") ||
        !expect(b + 0x7e6ad0, "\xF3\x0F\x11\x4C\x24\x10", 6, "CFont::SetScale"))
        return 0;

    g_find_player_ped = (GetPedFn)(b + 0x641670);
    g_hud_draw = (VoidFn)(b + 0x7eeb50);
    g_aspect = (FloatFn)(b + 0x4572f0);
    g_scale_y = (FloatFloatFn)(b + 0x7cc980);
    g_print = (PrintStringFn)(b + 0x7e2710);
    g_set_scale = (Set2fFn)(b + 0x7e6ad0);
    g_set_color = (SetU32Fn)(b + 0x7e66a0);      /* CFont::SetColor (details+0x00) */
    g_set_drop_color = (SetU32Fn)(b + 0x7e6740); /* CFont::SetDropColor (details+0x44) */
    g_set_style = (SetI16Fn)(b + 0x7e6830);
    g_set_drop_pos = (SetI16Fn)(b + 0x7e67e0);
    g_set_prop_on = (VoidFn)(b + 0x7e69a0);
    g_set_left = (VoidFn)(b + 0x7e69e0);
    g_set_centre_off = (VoidFn)(b + 0x7e65c0);
    g_set_background_off = (VoidFn)(b + 0x7e6540);
    g_set_wrapx = (SetFFn)(b + 0x7e6c00);
    g_draw_rect = (DrawRectFn)(b + 0x84f140);
    g_scr_w = (volatile int32_t *)(b + 0x2549958);
    g_scr_h = (volatile int32_t *)(b + 0x254995c);
    g_font_alpha_fade = (volatile float *)(b + 0x237bb84);
    g_ped_pool = (uint8_t ***)(b + 0x19b9358);
    g_car_pool = (uint8_t ***)(b + 0x19b9360);
    g_target_marker = (volatile int32_t *)(b + 0xcacb30);
    g_traces = (uint8_t *)(b + 0x19b95f0);
    g_players = (uint8_t *)(b + 0x1ab1310);
    g_player_idx = (volatile uint8_t *)(b + 0x1ab08f2);

    if (!vcs_script_init(g_base)) {
        vcs_plugin_log(g_files.log_path, "ERROR: scripting init failed");
        return 0;
    }

    k_toggle.vk1 = g_key_toggle;
    k_up.vk1 = VK_UP; k_up.vk2 = VK_NUMPAD8;
    k_down.vk1 = VK_DOWN; k_down.vk2 = VK_NUMPAD2;
    k_left.vk1 = VK_LEFT; k_left.vk2 = VK_NUMPAD4;
    k_right.vk1 = VK_RIGHT; k_right.vk2 = VK_NUMPAD6;
    k_select.vk1 = VK_NUMPAD5;
    k_back.vk1 = VK_BACK; k_back.vk2 = VK_NUMPAD0;

    /* redirect the CHud::Draw call to hud_hook through a stub near the game image */
    uint8_t *stub = (uint8_t *)vcs_alloc_near(call, b, 64);
    if (!stub) { vcs_plugin_log(g_files.log_path, "ERROR: no memory near the game"); return 0; }
    uintptr_t fn = (uintptr_t)&hud_hook;
    uint8_t code[12] = { 0x48, 0xB8 };
    memcpy(code + 2, &fn, 8);
    code[10] = 0xFF; code[11] = 0xE0;
    memcpy(stub, code, sizeof(code));
    FlushInstructionCache(GetCurrentProcess(), stub, sizeof(code));
    int32_t rel = (int32_t)((uintptr_t)stub - (call + 5));

    HANDLE th = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (!th) return 0;
    CloseHandle(th);
    if (!vcs_write_bytes(call + 1, &rel, 4)) {
        vcs_plugin_log(g_files.log_path, "ERROR: could not patch the HUD call");
        return 0;
    }
    int guard = install_gear_guard(b);
    vcs_plugin_log(g_files.log_path, "modmenu ready: %d vehicles, %d weapons, toggle key 0x%02X, gear crash guard %s",
                   NVEH, NWEP, g_key_toggle, guard ? "on" : "off (unexpected code)");
    return 1;
}
