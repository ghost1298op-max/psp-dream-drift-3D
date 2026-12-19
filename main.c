/* ============================================================
   Dream Drift 3D - النسخة النهائية المصححة
   indices + dlist 2MB + ألوان أصلية + أرضية خريطة + تصادم مباني/سياج
   ============================================================ */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspaudio.h>
#include <pspaudiolib.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

PSP_MODULE_INFO("DreamDrift3D", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272
#define PI 3.14159265f
#define DLIST_WORDS 524288u /* 524288 * 4 bytes = 2 MB */
#define CITY_MAP_SCALE 1.0f /* عدّله إذا كان مقياس الخريطة صغيراً أو كبيراً */

/* شبكة تصادم للمدينة (تغطي 320x320 وحدة حول الأصل بدقة 2.0 وحدة/خلية) */
#define CITY_GRID_DIM 160
#define CITY_GRID_CELL 2.0f
#define CITY_GRID_HALF (CITY_GRID_DIM * CITY_GRID_CELL * 0.5f)

typedef enum { STATE_TITLE=0, STATE_MENU, STATE_GARAGE, STATE_SETTINGS, STATE_PLAYING, STATE_PAUSED, STATE_GAMEOVER } GameState;
typedef enum { MODE_TRAFFIC=0, MODE_RACE, MODE_OPEN_ROAM } GameMode;

typedef struct {
    const char *name; int price;
    float length_s, width_s, height_s;
    float top_speed_bonus, base_freq, turbo_pitch;
    float mass, grip;
} CarProfile;

static const CarProfile car_profiles[6] = {
    {"S15 COUPE",    0,   5.04f, 2.25f, 1.45f, 0.0f, 44.0f, 1.00f, 1.00f, 1.00f},
    {"RX DRIFT",     300, 4.89f, 2.28f, 1.40f, 1.5f, 52.0f, 1.18f, 0.95f, 1.10f},
    {"GTR TURBO",    600, 5.13f, 2.35f, 1.50f, 3.0f, 48.0f, 1.35f, 1.15f, 0.95f},
    {"V8 GT",        900, 5.27f, 2.42f, 1.45f, 4.5f, 38.0f, 0.85f, 1.25f, 0.90f},
    {"PICKUP 4X4",  1200, 5.87f, 2.47f, 2.00f, 2.5f, 36.0f, 0.80f, 1.40f, 0.85f},
    {"CLASSIC 69",  1500, 5.64f, 2.36f, 1.60f, 5.0f, 40.0f, 0.95f, 1.10f, 0.92f}
};
#define NUM_CARS 6

typedef struct {
    float x, y, z, vx, vz, speed, lateral, heading, yaw_rate, slip_angle, rpm;
    int gear; float boost_fuel, boost_psi; int score, coins; float progress;
} Car;

typedef struct { float x, z, speed; int lane, is_bot, active, style, dir; unsigned int color; } TrafficCar;
typedef struct { unsigned int color; float x, y, z; } Vertex3D;
typedef struct { unsigned int color; float x, y, z; } Vertex2D;

#include "city_map.h"
#include "car_mesh.h"
#include "suv_mesh.h"
#include "taxi_mesh.h"
#include "sportscar_mesh.h"
#include "policecar_mesh.h"

/* ✅ dlist 2MB لتفادي فشل التحميل على PSP */
static unsigned int __attribute__((aligned(16))) dlist[DLIST_WORDS];
static void *fbp0 = (void *)0x00000000, *fbp1 = (void *)0x00088000, *zbp = (void *)0x00110000;

static GameState state = STATE_TITLE;
static GameState return_state = STATE_MENU;
static GameMode mode = MODE_TRAFFIC;
static int menu_sel = 0, garage_sel = 0, settings_sel = 0, pause_sel = 0;
static int car_owned[NUM_CARS] = {1,0,0,0,0,0};
static int car_model = 0, paint_idx = 5, spoiler_on = 1, ride_height = 0;
static int engine_lvl = 1, turbo_lvl = 1, brake_lvl = 1, tire_lvl = 1;
static const unsigned int paint_colors[8] = {0xFF3A414E,0xFF2230E8,0xFFE89E1E,0xFF32BC68,0xFF00D6FF,0xFFF2F5F8,0xFFD62F2F,0xFF1A1A1A};
static int audio_vol = 3, cam_sens = 3, traffic_density = 3, road_theme = 2, show_minimap = 1;
static int smooth_font = 0;

static Car player; static TrafficCar traffic[16];
static int cam_mode = 0, drift_lock = 0, lights_on = 1, tcs_on = 1;
static float menu_cam_t = 0.0f, garage_yaw = 0.75f, combo_toast_timer = 0.0f, title_timer = 0.0f;
static char combo_toast_text[32] = "";

/* بيانات تصادم وأرضية الخريطة المستخرجة من city_map.h */
static unsigned char city_solid_grid[CITY_GRID_DIM * CITY_GRID_DIM];
static int city_collision_ready = 0;
static float city_min_x = -140.0f, city_max_x = 140.0f;
static float city_min_z = -140.0f, city_max_z = 140.0f;
static float city_ground_y = 0.0f;

static volatile float g_engine_freq = 44.0f, g_engine_amp = 0.045f, g_turbo_spool = 0.0f, g_drift_amount = 0.0f;
static float g_phase = 0.0f, g_smooth_freq = 44.0f, g_smooth_amp = 0.045f, g_lp_noise = 0.0f;
static unsigned int g_rng = 123456789u;

static unsigned int fast_rand(void) { g_rng = g_rng * 1664525u + 1013904223u; return g_rng; }
static void trigger_toast(const char *msg) { snprintf(combo_toast_text, sizeof(combo_toast_text), "%s", msg); combo_toast_timer = 1.4f; }

static void mark_city_cell_solid(float x, float z) {
    int gx = (int)floorf((x + CITY_GRID_HALF) / CITY_GRID_CELL);
    int gz = (int)floorf((z + CITY_GRID_HALF) / CITY_GRID_CELL);
    if (gx < 0 || gx >= CITY_GRID_DIM || gz < 0 || gz >= CITY_GRID_DIM) return;
    city_solid_grid[gz * CITY_GRID_DIM + gx] = 1;
}

static void init_city_collision_bounds(void) {
    if (city_collision_ready) return;
    city_collision_ready = 1;
    memset(city_solid_grid, 0, sizeof(city_solid_grid));

    if (CITY_MAP_VERT_COUNT <= 0) return;

    float min_x = 1e9f, max_x = -1e9f;
    float min_y = 1e9f, max_y = -1e9f;
    float min_z = 1e9f, max_z = -1e9f;

    for (int i = 0; i < CITY_MAP_VERT_COUNT; i++) {
        float x = city_map_verts[i].x * CITY_MAP_SCALE;
        float y = city_map_verts[i].y * CITY_MAP_SCALE;
        float z = city_map_verts[i].z * CITY_MAP_SCALE;
        if (x < min_x) min_x = x;
        if (x > max_x) max_x = x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
        if (z < min_z) min_z = z;
        if (z > max_z) max_z = z;
    }

    city_min_x = min_x; city_max_x = max_x;
    city_min_z = min_z; city_max_z = max_z;
    city_ground_y = min_y;

    /* بناء شبكة التصادم من المثلثات المرتفعة (مباني، جدران، سياج) */
    float wall_threshold = min_y + 0.65f;
    for (int i = 0; i + 2 < CITY_MAP_VERT_COUNT; i += 3) {
        const Vertex3D *a = &city_map_verts[i];
        const Vertex3D *b = &city_map_verts[i + 1];
        const Vertex3D *c = &city_map_verts[i + 2];

        float ay = a->y * CITY_MAP_SCALE;
        float by = b->y * CITY_MAP_SCALE;
        float cy = c->y * CITY_MAP_SCALE;
        float tri_max_y = fmaxf(ay, fmaxf(by, cy));
        float tri_min_y = fminf(ay, fminf(by, cy));

        if (tri_max_y > wall_threshold && (tri_max_y - tri_min_y) > 0.45f) {
            float ax = a->x * CITY_MAP_SCALE, az = a->z * CITY_MAP_SCALE;
            float bx = b->x * CITY_MAP_SCALE, bz = b->z * CITY_MAP_SCALE;
            float cx = c->x * CITY_MAP_SCALE, cz = c->z * CITY_MAP_SCALE;

            float t_min_x = fminf(ax, fminf(bx, cx));
            float t_max_x = fmaxf(ax, fmaxf(bx, cx));
            float t_min_z = fminf(az, fminf(bz, cz));
            float t_max_z = fmaxf(az, fmaxf(bz, cz));

            for (float px = t_min_x; px <= t_max_x; px += CITY_GRID_CELL * 0.5f) {
                for (float pz = t_min_z; pz <= t_max_z; pz += CITY_GRID_CELL * 0.5f) {
                    mark_city_cell_solid(px, pz);
                }
            }
            mark_city_cell_solid((ax + bx + cx) / 3.0f, (az + bz + cz) / 3.0f);
        }
    }
}

static int is_city_blocked_circle(float x, float z, float radius) {
    float offsets[5][2] = {
        {0.0f, 0.0f},
        {radius, 0.0f},
        {-radius, 0.0f},
        {0.0f, radius},
        {0.0f, -radius}
    };
    for (int k = 0; k < 5; k++) {
        int gx = (int)floorf((x + offsets[k][0] + CITY_GRID_HALF) / CITY_GRID_CELL);
        int gz = (int)floorf((z + offsets[k][1] + CITY_GRID_HALF) / CITY_GRID_CELL);
        if (gx >= 0 && gx < CITY_GRID_DIM && gz >= 0 && gz < CITY_GRID_DIM) {
            if (city_solid_grid[gz * CITY_GRID_DIM + gx]) return 1;
        }
    }
    return 0;
}

static void resolve_city_collisions(float *next_x, float *next_z) {
    init_city_collision_bounds();

    float min_x = fmaxf(-140.0f, city_min_x + 2.5f);
    float max_x = fminf( 140.0f, city_max_x - 2.5f);
    float min_z = fmaxf(-140.0f, city_min_z + 2.5f);
    float max_z = fminf( 140.0f, city_max_z - 2.5f);

    if (min_x < max_x) {
        if (*next_x < min_x) { *next_x = min_x; player.speed *= 0.70f; }
        if (*next_x > max_x) { *next_x = max_x; player.speed *= 0.70f; }
    }
    if (min_z < max_z) {
        if (*next_z < min_z) { *next_z = min_z; player.speed *= 0.70f; }
        if (*next_z > max_z) { *next_z = max_z; player.speed *= 0.70f; }
    }

    const float car_radius = 1.45f;
    if (is_city_blocked_circle(*next_x, *next_z, car_radius)) {
        int resolved = 0;
        if (!is_city_blocked_circle(player.x, *next_z, car_radius)) {
            *next_x = player.x;
            player.vx = 0.0f;
            resolved = 1;
        } else if (!is_city_blocked_circle(*next_x, player.z, car_radius)) {
            *next_z = player.z;
            player.vz = 0.0f;
            resolved = 1;
        }
        if (!resolved) {
            *next_x = player.x;
            *next_z = player.z;
            player.vx *= -0.25f;
            player.vz *= -0.25f;
        }
        player.speed *= 0.45f;
        g_drift_amount = 0.5f;
    }
}

static void audio_callback(void *buf, unsigned int reqn, void *pdata) {
    (void)pdata; short *out = (short *)buf;
    const float sr = 44100.0f, vol = ((float)audio_vol / 5.0f) * 0.25f;
    for (unsigned int i = 0; i < reqn; i++) {
        g_smooth_freq += (g_engine_freq - g_smooth_freq) * 0.003f;
        g_smooth_amp  += (g_engine_amp  - g_smooth_amp)  * 0.003f;
        g_phase += g_smooth_freq / sr; if (g_phase >= 1.0f) g_phase -= 1.0f;
        float tri = 4.0f * fabsf(g_phase - 0.5f) - 1.0f;
        float eng = tri * 0.7f + sinf(g_phase * 2.0f * PI) * 0.3f;
        float raw = ((float)(fast_rand() & 0xFFFF) / 32768.0f) - 1.0f;
        g_lp_noise += (raw - g_lp_noise) * 0.02f;
        float turbo = g_lp_noise * g_turbo_spool * 0.06f;
        float screech = g_lp_noise * g_drift_amount * 0.04f;
        float s = (eng * g_smooth_amp + turbo + screech) * vol;
        if (s > 0.6f) s = 0.6f;
        if (s < -0.6f) s = -0.6f;
        short smp = (short)(s * 32767.0f);
        out[i*2] = smp; out[i*2+1] = smp;
    }
}

static unsigned char glyph_5x7(char c, int row) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    switch (c) {
        case 'A': { static const unsigned char g[7]={0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}; return g[row]; }
        case 'B': { static const unsigned char g[7]={0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}; return g[row]; }
        case 'C': { static const unsigned char g[7]={0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}; return g[row]; }
        case 'D': { static const unsigned char g[7]={0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}; return g[row]; }
        case 'E': { static const unsigned char g[7]={0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}; return g[row]; }
        case 'F': { static const unsigned char g[7]={0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}; return g[row]; }
        case 'G': { static const unsigned char g[7]={0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}; return g[row]; }
        case 'H': { static const unsigned char g[7]={0x11,0x11,0x11,0x1F,0x11,0x11,0x11}; return g[row]; }
        case 'I': { static const unsigned char g[7]={0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}; return g[row]; }
        case 'J': { static const unsigned char g[7]={0x07,0x02,0x02,0x02,0x02,0x12,0x0C}; return g[row]; }
        case 'K': { static const unsigned char g[7]={0x11,0x12,0x14,0x18,0x14,0x12,0x11}; return g[row]; }
        case 'L': { static const unsigned char g[7]={0x10,0x10,0x10,0x10,0x10,0x10,0x1F}; return g[row]; }
        case 'M': { static const unsigned char g[7]={0x11,0x1B,0x15,0x15,0x11,0x11,0x11}; return g[row]; }
        case 'N': { static const unsigned char g[7]={0x11,0x19,0x15,0x13,0x11,0x11,0x11}; return g[row]; }
        case 'O': { static const unsigned char g[7]={0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}; return g[row]; }
        case 'P': { static const unsigned char g[7]={0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}; return g[row]; }
        case 'Q': { static const unsigned char g[7]={0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}; return g[row]; }
        case 'R': { static const unsigned char g[7]={0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}; return g[row]; }
        case 'S': { static const unsigned char g[7]={0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}; return g[row]; }
        case 'T': { static const unsigned char g[7]={0x1F,0x04,0x04,0x04,0x04,0x04,0x04}; return g[row]; }
        case 'U': { static const unsigned char g[7]={0x11,0x11,0x11,0x11,0x11,0x11,0x0E}; return g[row]; }
        case 'V': { static const unsigned char g[7]={0x11,0x11,0x11,0x11,0x11,0x0A,0x04}; return g[row]; }
        case 'W': { static const unsigned char g[7]={0x11,0x11,0x11,0x15,0x15,0x1B,0x11}; return g[row]; }
        case 'X': { static const unsigned char g[7]={0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}; return g[row]; }
        case 'Y': { static const unsigned char g[7]={0x11,0x11,0x0A,0x04,0x04,0x04,0x04}; return g[row]; }
        case 'Z': { static const unsigned char g[7]={0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}; return g[row]; }
        case '0': { static const unsigned char g[7]={0x0E,0x13,0x15,0x15,0x19,0x11,0x0E}; return g[row]; }
        case '1': { static const unsigned char g[7]={0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}; return g[row]; }
        case '2': { static const unsigned char g[7]={0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}; return g[row]; }
        case '3': { static const unsigned char g[7]={0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}; return g[row]; }
        case '4': { static const unsigned char g[7]={0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}; return g[row]; }
        case '5': { static const unsigned char g[7]={0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}; return g[row]; }
        case '6': { static const unsigned char g[7]={0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}; return g[row]; }
        case '7': { static const unsigned char g[7]={0x1F,0x01,0x02,0x04,0x08,0x08,0x08}; return g[row]; }
        case '8': { static const unsigned char g[7]={0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}; return g[row]; }
        case '9': { static const unsigned char g[7]={0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E}; return g[row]; }
        case ':': { static const unsigned char g[7]={0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}; return g[row]; }
        case '-': { static const unsigned char g[7]={0x00,0x00,0x00,0x1F,0x00,0x00,0x00}; return g[row]; }
        case '+': { static const unsigned char g[7]={0x00,0x04,0x04,0x1F,0x04,0x04,0x00}; return g[row]; }
        case '^': { static const unsigned char g[7]={0x04,0x0E,0x15,0x04,0x04,0x04,0x04}; return g[row]; }
        case '[': { static const unsigned char g[7]={0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}; return g[row]; }
        case ']': { static const unsigned char g[7]={0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}; return g[row]; }
        case '.': { static const unsigned char g[7]={0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}; return g[row]; }
        case '!': { static const unsigned char g[7]={0x04,0x04,0x04,0x04,0x04,0x00,0x04}; return g[row]; }
        case '/': { static const unsigned char g[7]={0x01,0x02,0x02,0x04,0x08,0x08,0x10}; return g[row]; }
        default: return 0x00;
    }
}

static void draw_rect_2d(float x, float y, float w, float h, unsigned int color) {
    Vertex2D *v = (Vertex2D *)sceGuGetMemory(2 * sizeof(Vertex2D));
    if (!v) return;
    v[0].color = color; v[0].x = x; v[0].y = y; v[0].z = 0;
    v[1].color = color; v[1].x = x + w; v[1].y = y + h; v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, v);
}

static void draw_text_2d(float x, float y, float scale, unsigned int color, const char *txt) {
    float cx = x; unsigned int shadow = 0xAA06080C;
    float overlap = smooth_font ? 0.25f : 0.0f;
    float step    = smooth_font ? 5.45f : 5.7f;
    for (int i = 0; txt[i]; i++) {
        for (int r = 0; r < 7; r++) {
            unsigned char bits = glyph_5x7(txt[i], r);
            for (int col = 0; col < 5; col++) if (bits & (1 << (4 - col))) {
                draw_rect_2d(cx + col * scale + 1, y + r * scale + 1, scale + overlap, scale + overlap, shadow);
                draw_rect_2d(cx + col * scale, y + r * scale, scale + overlap, scale + overlap, color);
            }
        }
        cx += step * scale;
    }
}

static void draw_bar_2d(float x, float y, int level, int max_lvl, unsigned int fill_col) {
    for (int i = 0; i < max_lvl; i++) draw_rect_2d(x + i * 12.0f, y, 10.0f, 6.0f, (i < level) ? fill_col : 0x553A404A);
}

static void draw_circular_speedo(float cx, float cy, float radius, float ratio, int kmh, int gear) {
    for (int i = 0; i <= 28; i++) {
        float t = (float)i / 28, ang = -2.35f + t * 4.70f;
        float sz = (i % 4 == 0) ? 3.5f : 2.0f;
        draw_rect_2d(cx + cosf(ang) * radius - sz * 0.5f, cy + sinf(ang) * radius - sz * 0.5f, sz, sz, t > 0.78f ? 0xFF3344FF : 0xCCFFFFFF);
    }
    float clamped = fminf(fmaxf(ratio, 0.0f), 1.0f), needle = -2.35f + clamped * 4.70f;
    for (int s = 1; s <= 12; s++) {
        float d = (radius - 3.0f) * ((float)s / 12.0f);
        draw_rect_2d(cx + cosf(needle) * d - 1.5f, cy + sinf(needle) * d - 1.5f, 3.0f, 3.0f, 0xFF2244FF);
    }
    char buf[24]; snprintf(buf, sizeof(buf), "%d", kmh);
    draw_text_2d(cx - 14.0f, cy + 8.0f, 1.8f, 0xFFFFFFFF, buf);
    char gbuf[8]; snprintf(gbuf, sizeof(gbuf), "%c", (gear == -1) ? 'R' : ('0' + gear));
    draw_rect_2d(cx + radius - 6.0f, cy - 8.0f, 14.0f, 16.0f, 0xCC12161E);
    draw_text_2d(cx + radius - 2.0f, cy - 5.0f, 1.3f, 0xFF00EEFF, gbuf);
}

static void draw_box_3d(float cx, float cy, float cz, float sx, float sy, float sz, unsigned int color) {
    float hx = sx * 0.5f, hy = sy * 0.5f, hz = sz * 0.5f;
    Vertex3D *v = (Vertex3D *)sceGuGetMemory(36 * sizeof(Vertex3D));
    if (!v) return;
    float p[8][3] = {{cx-hx,cy-hy,cz+hz},{cx+hx,cy-hy,cz+hz},{cx+hx,cy+hy,cz+hz},{cx-hx,cy+hy,cz+hz},
                     {cx-hx,cy-hy,cz-hz},{cx+hx,cy-hy,cz-hz},{cx+hx,cy+hy,cz-hz},{cx-hx,cy+hy,cz-hz}};
    int idx[36] = {0,1,2,2,3,0,5,4,7,7,6,5,4,0,3,3,7,4,1,5,6,6,2,1,3,2,6,6,7,3,4,5,1,1,0,4};
    for (int i = 0; i < 36; i++) { v[i].color = color; v[i].x = p[idx[i]][0]; v[i].y = p[idx[i]][1]; v[i].z = p[idx[i]][2]; }
    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 36, 0, v);
}

static void draw_ground_grid(float center_x, float center_z, float tile, int range, unsigned int color) {
    for (int gx = -range; gx <= range; gx++) {
        for (int gz = -range; gz <= range; gz++) {
            float tx = center_x + gx * tile;
            float tz = center_z + gz * tile;
            float h = tile * 0.5f;
            Vertex3D *v = (Vertex3D *)sceGuGetMemory(6 * sizeof(Vertex3D));
            if (!v) return;
            v[0]=(Vertex3D){color,tx-h,0,tz-h}; v[1]=(Vertex3D){color,tx+h,0,tz-h}; v[2]=(Vertex3D){color,tx+h,0,tz+h};
            v[3]=(Vertex3D){color,tx+h,0,tz+h}; v[4]=(Vertex3D){color,tx-h,0,tz+h}; v[5]=(Vertex3D){color,tx-h,0,tz-h};
            sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 6, 0, v);
        }
    }
}

static void draw_ground_plane(float center_x, float center_z, float size, float y_level, unsigned int color) {
    float S = size * 0.5f;
    Vertex3D *v = (Vertex3D *)sceGuGetMemory(6 * sizeof(Vertex3D));
    if (!v) return;
    v[0] = (Vertex3D){color, center_x - S, y_level, center_z - S};
    v[1] = (Vertex3D){color, center_x + S, y_level, center_z - S};
    v[2] = (Vertex3D){color, center_x + S, y_level, center_z + S};
    v[3] = (Vertex3D){color, center_x + S, y_level, center_z + S};
    v[4] = (Vertex3D){color, center_x - S, y_level, center_z + S};
    v[5] = (Vertex3D){color, center_x - S, y_level, center_z - S};
    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 6, 0, v);
}

static void draw_city_map(float off_x, float off_y, float off_z, float scale) {
    if (CITY_MAP_VERT_COUNT <= 0) return;
    init_city_collision_bounds();

    /* أرضية داعمة أسفل الخريطة حتى لا تظهر فراغات أو اختفاء */
    draw_ground_plane(off_x, off_z, 1200.0f, city_ground_y - 0.08f, 0xFF23272E);

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    ScePspFVector3 pos = {off_x, off_y, off_z};
    sceGumTranslate(&pos);

    const int batch = 1500;
    for (int start = 0; start < CITY_MAP_VERT_COUNT; start += batch) {
        int count = CITY_MAP_VERT_COUNT - start;
        if (count > batch) count = batch;
        Vertex3D *v = (Vertex3D *)sceGuGetMemory(count * sizeof(Vertex3D));
        if (!v) break;
        for (int i = 0; i < count; i++) {
            const Vertex3D *src = &city_map_verts[start + i];
            v[i].color = src->color;
            v[i].x = src->x * scale;
            v[i].y = src->y * scale;
            v[i].z = src->z * scale;
        }
        sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, count, 0, v);
    }
    sceGumLoadIdentity();
}

/* ✅ ألوان السيارة الأصلية بالكامل بدون أي صبغ أو تعديل */
static void draw_car_mesh(float x, float y, float z, float yaw, int style) {
    const Vertex3D *verts = car_mesh_verts;
    const unsigned short *indices = car_mesh_indices;
    int vcount = CAR_MESH_VERT_COUNT;
    int icount = CAR_MESH_TRI_COUNT * 3;

    if (style == 1) { verts = suv_mesh_verts; indices = suv_mesh_indices; vcount = SUV_MESH_VERT_COUNT; icount = SUV_MESH_TRI_COUNT * 3; }
    else if (style == 2) { verts = taxi_mesh_verts; indices = taxi_mesh_indices; vcount = TAXI_MESH_VERT_COUNT; icount = TAXI_MESH_TRI_COUNT * 3; }
    else if (style == 3) { verts = sportscar_mesh_verts; indices = sportscar_mesh_indices; vcount = SPORTSCAR_MESH_VERT_COUNT; icount = SPORTSCAR_MESH_TRI_COUNT * 3; }
    else if (style == 4) { verts = policecar_mesh_verts; indices = policecar_mesh_indices; vcount = POLICECAR_MESH_VERT_COUNT; icount = POLICECAR_MESH_TRI_COUNT * 3; }

    if (vcount <= 0 || icount <= 0) return;

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    ScePspFVector3 pos = {x, y, z};
    ScePspFVector3 rot = {0.0f, yaw, 0.0f};
    sceGumTranslate(&pos);
    sceGumRotateXYZ(&rot);

    Vertex3D *v = (Vertex3D *)sceGuGetMemory(vcount * sizeof(Vertex3D));
    unsigned short *idx_buf = (unsigned short *)sceGuGetMemory(icount * sizeof(unsigned short));
    if (!v || !idx_buf) { sceGumLoadIdentity(); return; }

    for (int i = 0; i < vcount; i++) {
        v[i].color = verts[i].color;
        v[i].x = verts[i].x * 0.3f;
        v[i].y = verts[i].y * 0.3f;
        v[i].z = verts[i].z * 0.3f;
    }
    for (int i = 0; i < icount; i++) {
        unsigned short id = indices[i];
        idx_buf[i] = (id < (unsigned short)vcount) ? id : 0;
    }

    sceGuDrawArray(GU_TRIANGLES,
                   GU_COLOR_8888 | GU_VERTEX_32BITF | GU_INDEX_16BIT | GU_TRANSFORM_3D,
                   icount, idx_buf, v);

    sceGumLoadIdentity();
}

static void draw_car_3d(float x, float y, float z, float yaw, unsigned int body_col, int brake_lights, int is_player, int style) {
    (void)body_col;
    int mesh_style = style % 5;
    float base_y = (mode == MODE_OPEN_ROAM) ? city_ground_y : 0.0f;
    float y_adj = y + base_y + (is_player ? (ride_height * 0.14f) : 0.0f);

    draw_car_mesh(x, y_adj, z, yaw, mesh_style);

    /* أضواء فرامل خلفية بسيطة للاعب عند الكبح */
    if (is_player && brake_lights) {
        sceGumMatrixMode(GU_MODEL);
        sceGumLoadIdentity();
        ScePspFVector3 pos = {x, y_adj + 0.65f, z};
        ScePspFVector3 rot = {0.0f, yaw, 0.0f};
        sceGumTranslate(&pos);
        sceGumRotateXYZ(&rot);
        draw_box_3d(-0.65f, 0.0f, -1.95f, 0.38f, 0.18f, 0.12f, 0xFF2020FF);
        draw_box_3d( 0.65f, 0.0f, -1.95f, 0.38f, 0.18f, 0.12f, 0xFF2020FF);
        sceGumLoadIdentity();
    }

    /* ظل يتبع السيارة ومرفوع قليلاً لتفادي z-fighting */
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    ScePspFVector3 spos = {x, y_adj + 0.03f, z};
    ScePspFVector3 srot = {0.0f, yaw, 0.0f};
    sceGumTranslate(&spos);
    sceGumRotateXYZ(&srot);
    draw_box_3d(0, 0, 0, 2.2f, 0.02f, 4.0f, 0x800A0C10);
    sceGumLoadIdentity();
    sceGuDisable(GU_BLEND);
}

static void init_traffic(void) {
    float fwd_lanes[3] = {-5.4f, -2.5f, 0.4f}, ret_lanes[3] = {11.6f, 14.5f, 17.4f};
    int count = (traffic_density == 1) ? 7 : (traffic_density == 3 ? 14 : 10);
    unsigned int palette[5] = {0xFF3355FF,0xFF33DD66,0xFFEEAA22,0xFFFF55AA,0xFFDDDDDD};
    for (int i = 0; i < 16; i++) {
        if (mode == MODE_RACE && i < 4) {
            traffic[i].is_bot = 1; traffic[i].active = 1; traffic[i].dir = 1;
            traffic[i].lane = i % 3; traffic[i].x = fwd_lanes[i % 3];
            traffic[i].z = player.z + 20.0f + i * 15.0f;
            traffic[i].speed = 20.0f + i * 2.0f;
            traffic[i].color = palette[i % 5];
            traffic[i].style = (i % 5);
        } else if (mode == MODE_OPEN_ROAM) {
            traffic[i].active = 0;
        } else {
            int is_ret = (i % 4 == 3); int lane = i % 3;
            traffic[i].dir = is_ret ? -1 : 1; traffic[i].lane = lane;
            traffic[i].x = is_ret ? ret_lanes[lane] : fwd_lanes[lane];
            traffic[i].z = player.z + (is_ret ? 95.0f : 48.0f) + i * 38.0f;
            traffic[i].is_bot = 0;
            traffic[i].speed = is_ret ? -11.0f : (8.5f + (i % 3) * 1.8f);
            traffic[i].active = (i < count) ? 1 : 0;
            traffic[i].color = palette[i % 5];
            traffic[i].style = (i % 5);
        }
    }
}

static void reset_player(GameMode selected_mode) {
    int saved_coins = player.coins; mode = selected_mode;
    memset(&player, 0, sizeof(Car));
    player.x = -2.5f; player.coins = saved_coins; player.gear = 1; player.rpm = 1000.0f; player.boost_fuel = 100.0f;
    if (mode == MODE_OPEN_ROAM) {
        init_city_collision_bounds();
        player.x = 0.0f; player.z = 0.0f;
        if (is_city_blocked_circle(player.x, player.z, 1.45f)) {
            player.x = (city_min_x + city_max_x) * 0.5f;
            player.z = (city_min_z + city_max_z) * 0.5f;
        }
    }
    init_traffic();
}

static void handle_combos(SceCtrlData *pad, SceCtrlData *prev) {
    unsigned int p = pad->Buttons & ~prev->Buttons;
    if ((pad->Buttons & PSP_CTRL_RTRIGGER) && (p & PSP_CTRL_TRIANGLE)) { cam_mode = (cam_mode + 1) % 3; trigger_toast("CAM SWITCHED"); }
    if ((pad->Buttons & PSP_CTRL_LTRIGGER) && (p & PSP_CTRL_SQUARE)) { drift_lock = !drift_lock; trigger_toast(drift_lock ? "DRF LOCK ON" : "DRF LOCK OFF"); }
    if ((pad->Buttons & PSP_CTRL_CIRCLE) && (p & PSP_CTRL_TRIANGLE)) { lights_on = !lights_on; trigger_toast(lights_on ? "LIGHTS ON" : "LIGHTS OFF"); }
    if ((pad->Buttons & PSP_CTRL_LTRIGGER) && (p & PSP_CTRL_CROSS)) { tcs_on = !tcs_on; trigger_toast(tcs_on ? "TCS ON" : "TCS OFF"); }
}

static void update_car(SceCtrlData *pad, float dt) {
    int l_combo_held = (pad->Buttons & PSP_CTRL_LTRIGGER) && (pad->Buttons & (PSP_CTRL_CROSS | PSP_CTRL_SQUARE));
    int accel = ((pad->Buttons & PSP_CTRL_CROSS) != 0) && !l_combo_held;
    int brake = (pad->Buttons & PSP_CTRL_SQUARE) != 0;
    int drift_btn = ((pad->Buttons & PSP_CTRL_LTRIGGER) != 0) && !(pad->Buttons & (PSP_CTRL_CROSS | PSP_CTRL_SQUARE));
    int turbo_btn = ((pad->Buttons & PSP_CTRL_RTRIGGER) != 0) && !(pad->Buttons & PSP_CTRL_TRIANGLE);

    float steer = 0.0f, ana_x = ((float)pad->Lx - 128.0f) / 128.0f;
    if (fabsf(ana_x) > 0.14f) steer = -ana_x;
    if (pad->Buttons & PSP_CTRL_LEFT) steer += 1.0f;
    if (pad->Buttons & PSP_CTRL_RIGHT) steer -= 1.0f;
    if (steer > 1.0f) steer = 1.0f;
    if (steer < -1.0f) steer = -1.0f;

    float mass = car_profiles[car_model].mass, grip = car_profiles[car_model].grip;
    float max_speed = 22.0f + engine_lvl * 2.2f + car_profiles[car_model].top_speed_bonus;
    float accel_force = (10.0f + engine_lvl * 1.4f + car_model * 0.6f) / mass;
    float brake_force = (30.0f + brake_lvl * 4.5f) / mass;

    int boosting = 0;
    if (turbo_btn && player.boost_fuel > 2.0f && player.speed > 3.0f) {
        boosting = 1; max_speed += 7.0f + turbo_lvl * 1.3f;
        accel_force += (7.5f + turbo_lvl * 1.3f) / mass;
        player.boost_fuel -= (21.0f - turbo_lvl * 1.8f) * dt;
        if (player.boost_fuel < 0) player.boost_fuel = 0;
        player.boost_psi = fminf(player.boost_psi + 2.8f * dt, 1.4f + turbo_lvl * 0.25f);
    } else {
        player.boost_fuel += (14.0f + turbo_lvl * 1.7f) * dt;
        if (player.boost_fuel > 100.0f) player.boost_fuel = 100.0f;
        player.boost_psi = fmaxf(player.boost_psi - 2.4f * dt, 0.0f);
    }

    if (accel) player.speed += accel_force * dt;
    else if (brake) { if (player.speed > 0.6f) player.speed -= brake_force * dt; else { player.speed -= 9.5f * dt; if (player.speed < -8.0f) player.speed = -8.0f; } }
    else { player.speed *= powf(0.45f, dt); if (fabsf(player.speed) < 0.1f) player.speed = 0.0f; }
    if (player.speed > max_speed) player.speed = max_speed;

    int drifting_now = drift_btn || drift_lock;
    float speed_ratio = fminf(fabsf(player.speed) / max_speed, 1.0f);
    float turn_rate = (1.6f - speed_ratio * 0.8f) * (drifting_now ? 1.4f : 1.0f);
    float speed_factor = fminf(fabsf(player.speed) / 5.0f, 1.0f);
    float dir_sign = (player.speed >= -0.2f) ? 1.0f : -1.0f;
    float grip_factor = 1.0f + tire_lvl * 0.06f;
    float turn_rate_mod = turn_rate * (tcs_on ? 1.0f : 1.15f) * grip_factor;

    float target_yaw = steer * turn_rate_mod * speed_factor * dir_sign;
    player.yaw_rate += (target_yaw - player.yaw_rate) * fminf(6.0f * dt, 1.0f);
    player.heading += player.yaw_rate * dt;

    float slip_target = 0.0f;
    if (drifting_now && fabsf(player.speed) > 5.0f) slip_target = steer * 0.25f;
    else if (!tcs_on && fabsf(player.speed) > 8.0f) slip_target = steer * 0.10f;
    player.slip_angle += (slip_target - player.slip_angle) * fminf(5.0f * dt * grip, 1.0f);

    float move_heading = player.heading - player.slip_angle * 0.4f;
    float target_vx = sinf(move_heading) * player.speed, target_vz = cosf(move_heading) * player.speed;
    float inertia = 4.0f * (1.0f - grip * 0.2f);
    player.vx += (target_vx - player.vx) * fminf(inertia * dt, 1.0f);
    player.vz += (target_vz - player.vz) * fminf(inertia * dt, 1.0f);

    float next_x = player.x + player.vx * dt, next_z = player.z + player.vz * dt;

    if (mode == MODE_OPEN_ROAM) {
        resolve_city_collisions(&next_x, &next_z);
    } else {
        if (next_x < -8.2f) { next_x = -8.2f; player.speed *= 0.90f; }
        if (next_x >  3.2f) { next_x =  3.2f; player.speed *= 0.90f; }
        player.score += (int)(player.speed * 1.1f * dt);
        if (mode == MODE_RACE) {
            player.progress = next_z / 950.0f;
            if (player.progress >= 1.0f) { player.progress = 1.0f; player.coins += 200; state = STATE_GAMEOVER; }
        }
    }
    player.x = next_x; player.z = next_z;

    float abs_spd = fabsf(player.speed);
    if (player.speed < -0.5f) { player.gear = -1; player.rpm = 1600.0f + (abs_spd / 8.0f) * 3000.0f; }
    else { player.gear = 1 + (int)(abs_spd / 7.0f); if (player.gear > 6) player.gear = 6;
           float ratio = fmodf(abs_spd, 7.0f) / 7.0f; if (accel || boosting) ratio = fminf(ratio + 0.22f, 1.0f);
           player.rpm = 1050.0f + ratio * 5200.0f; }

    float base_f = car_profiles[car_model].base_freq;
    g_engine_freq = base_f + (player.rpm / 6500.0f) * 85.0f + (player.gear * 3.5f);
    g_engine_amp = (accel || boosting) ? 0.075f : (abs_spd > 1.0f ? 0.05f : 0.03f);
    float target_spool = boosting ? 1.0f : ((accel && player.rpm > 3600.0f) ? 0.35f : 0.0f);
    g_turbo_spool += (target_spool - g_turbo_spool) * fminf(5.0f * dt, 1.0f);
    g_drift_amount = fminf(fabsf(player.slip_angle) * 2.0f, 1.0f);

    if (mode != MODE_OPEN_ROAM) {
        float fwd_lanes[3] = {-5.4f, -2.5f, 0.4f}, ret_lanes[3] = {11.6f, 14.5f, 17.4f};
        for (int i = 0; i < 16; i++) {
            if (!traffic[i].active) continue;
            traffic[i].z += traffic[i].speed * dt;
            if (traffic[i].dir == 1 && traffic[i].z < player.z - 45.0f) {
                traffic[i].z = player.z + 150.0f + (fast_rand() % 70);
                int nl = fast_rand() % 3; traffic[i].lane = nl; traffic[i].x = fwd_lanes[nl];
                player.score += 40; player.coins += 10;
            } else if (traffic[i].dir == -1 && traffic[i].z < player.z - 65.0f) {
                traffic[i].z = player.z + 185.0f + (fast_rand() % 80);
                int nl = fast_rand() % 3; traffic[i].lane = nl; traffic[i].x = ret_lanes[nl];
            }
            if (traffic[i].dir == 1) {
                float dx = player.x - traffic[i].x, dz = player.z - traffic[i].z;
                if (fabsf(dx) < 1.85f && fabsf(dz) < 3.6f) {
                    player.speed *= 0.65f; player.x += (dx >= 0 ? 0.7f : -0.7f); g_drift_amount = 0.6f;
                }
            }
        }
    }
}

static unsigned int get_sky_color(int in_tunnel) {
    if (in_tunnel) return 0xFF1A1E24;
    if (road_theme == 0) return 0xFFE6B46A;
    if (road_theme == 1) return 0xFFCC7A38;
    return 0xFF231812;
}

static void render_world_3d(SceCtrlData *pad, int mode_bg) {
    int in_tunnel = (!mode_bg && mode != MODE_OPEN_ROAM) && (fmodf(fabsf(player.z), 620.0f) > 550.0f);
    int night = (road_theme == 2) || in_tunnel;
    unsigned int sky_col = get_sky_color(in_tunnel);

    sceGuDisable(GU_TEXTURE_2D); sceGuDisable(GU_LIGHTING); sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_DEPTH_TEST); sceGuDepthFunc(GU_LEQUAL); sceGuDepthMask(GU_FALSE);
    sceGuEnable(GU_FOG); sceGuFog(200.0f, 800.0f, sky_col);
    sceGuClearColor(sky_col); sceGuClearDepth(0xFFFF);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    sceGumMatrixMode(GU_PROJECTION); sceGumLoadIdentity();
    float fov = 60.0f + fminf(fabsf(player.speed) * 0.14f, 8.0f);
    sceGumPerspective(fov, (float)SCR_WIDTH / (float)SCR_HEIGHT, 0.1f, 2000.0f);
    sceGumMatrixMode(GU_VIEW); sceGumLoadIdentity();

    float base_y = (!mode_bg && mode == MODE_OPEN_ROAM) ? city_ground_y : 0.0f;
    float sens_scale = 0.7f + cam_sens * 0.14f, cam_x, cam_y, cam_z, look_x, look_y, look_z;
    if (mode_bg == 1) { cam_x = 1.6f + sinf(menu_cam_t * 0.35f) * 0.6f; cam_y = 4.0f; cam_z = menu_cam_t * 10.0f - 8.5f; look_x = -2.5f; look_y = 1.1f; look_z = menu_cam_t * 10.0f + 5.0f; }
    else if (mode_bg == 2) { cam_x = cosf(garage_yaw) * 8.4f; cam_y = 3.8f; cam_z = sinf(garage_yaw) * 8.4f; look_x = 0; look_y = 1.0f; look_z = 0; }
    else if (cam_mode == 2) { cam_x = player.x + sinf(player.heading) * 0.25f; cam_y = base_y + player.y + 1.65f; cam_z = player.z + cosf(player.heading) * 0.25f; look_x = cam_x + sinf(player.heading) * 18.0f; look_y = cam_y - 0.1f; look_z = cam_z + cosf(player.heading) * 18.0f; }
    else {
        float dist = (cam_mode == 1) ? 11.4f : 8.2f, height = (cam_mode == 1) ? 5.0f : 3.6f;
        float cam_yaw = player.heading + player.slip_angle * 0.10f * sens_scale;
        cam_x = player.x - sinf(cam_yaw) * dist; cam_y = base_y + player.y + height; cam_z = player.z - cosf(cam_yaw) * dist;
        look_x = player.x + sinf(player.heading) * 14.0f; look_y = base_y + player.y + 1.0f; look_z = player.z + cosf(player.heading) * 14.0f;
    }

    ScePspFVector3 eye = {cam_x, cam_y, cam_z}, center = {look_x, look_y, look_z}, up = {0, 1, 0};
    sceGumLookAt(&eye, &center, &up);
    sceGumMatrixMode(GU_MODEL); sceGumLoadIdentity();

    if (mode_bg == 2) {
        draw_ground_grid(0, 0, 16.0f, 3, 0xFF282D37);
        draw_car_3d(0, 0, 0, 0.45f, 0xFFFFFFFF, 0, 1, car_model);
        sceGuDisable(GU_FOG); return;
    }

    if (mode_bg == 0 && mode == MODE_OPEN_ROAM) {
        draw_city_map(0.0f, 0.0f, 0.0f, CITY_MAP_SCALE);
    } else {
        unsigned int ground_col = in_tunnel ? 0xFF1A1D22 : (night ? 0xFF1F3B24 : 0xFF2E6434);
        draw_ground_grid(cam_x, cam_z, 32.0f, 8, ground_col);
        draw_ground_plane(cam_x, cam_z, 2000.0f, -0.1f, ground_col);

        float ref_z = (mode_bg == 1) ? (menu_cam_t * 10.0f) : player.z;
        float base_z = floorf(ref_z / 24.0f) * 24.0f;
        for (int seg = -12; seg < 16; seg++) {
            float sz = base_z + seg * 24.0f;
            draw_box_3d(-2.5f,0.06f,sz,12.6f,0.12f,24, in_tunnel?0xFF202226:0xFF2B2E33);
            draw_box_3d(-4.5f,0.14f,sz,0.16f,0.03f,8,0xFFF4F4F4);
            draw_box_3d(-0.5f,0.14f,sz,0.16f,0.03f,8,0xFFF4F4F4);
            draw_box_3d(6.1f,0.18f,sz,3.8f,0.36f,24, 0xFF367C3E);
            draw_box_3d(14.5f,0.06f,sz,12.6f,0.12f,24, in_tunnel?0xFF202226:0xFF2B2E33);
            draw_box_3d(12.5f,0.14f,sz,0.16f,0.03f,8,0xFFE8C85A);
            draw_box_3d(16.5f,0.14f,sz,0.16f,0.03f,8,0xFFE8C85A);
        }
    }

    if (mode_bg == 0) {
        for (int i = 0; i < 16; i++) {
            if (!traffic[i].active) continue;
            if (fabsf(traffic[i].z - player.z) < 250.0f)
                draw_car_3d(traffic[i].x, 0, traffic[i].z, (traffic[i].dir == -1) ? PI : 0.0f, traffic[i].color, 0, 0, traffic[i].style);
        }
        int braking = (pad->Buttons & PSP_CTRL_SQUARE) != 0;
        draw_car_3d(player.x, player.y, player.z, player.heading + player.slip_angle, 0xFFFFFFFF, braking, 1, car_model);
    } else {
        float ref_z = (mode_bg == 1) ? (menu_cam_t * 10.0f) : player.z;
        draw_car_3d(-2.5f, 0, ref_z + 2.0f, 0.0f, 0xFFFFFFFF, 0, 1, car_model);
    }
    sceGuDisable(GU_FOG);
}

static void draw_icon_button(float x, float y, const char *label, int active) {
    draw_rect_2d(x, y, 54, 20, active ? 0xFF00AAFF : 0x883A404A);
    draw_rect_2d(x+1, y+1, 52, 18, active ? 0xFF00EEFF : 0x882A303A);
    draw_text_2d(x+6, y+6, 1.1f, active ? 0xFF000000 : 0xFFFFFFFF, label);
}
static void draw_hint_icon(float x, float y, const char *key, const char *action) {
    draw_rect_2d(x, y, 18, 14, 0xFF222831); draw_rect_2d(x+1, y+1, 16, 12, 0xFF3A4452);
    draw_text_2d(x+4, y+3, 0.9f, 0xFF00EEFF, key); draw_text_2d(x+22, y+3, 0.95f, 0xFFFFFFFF, action);
}
static void render_hud_2d(void) {
    sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE);
    draw_rect_2d(8,8,174,22,0xAA10141C); draw_rect_2d(8,8,4,22,0xFF00EEFF);
    char buf[64]; snprintf(buf, sizeof(buf), "PTS:%d  C:%d", player.score, player.coins);
    draw_text_2d(18,14,1.45f,0xFFFFFFFF,buf);
    draw_circular_speedo(436,48,28, fminf(fabsf(player.speed)/50.0f,1.0f), (int)(fabsf(player.speed)*4.0f), player.gear);
    draw_rect_2d(391,84,90,5,0x88222222); draw_rect_2d(391,84,(player.boost_fuel/100.0f)*90.0f,5,0xFF00EEFF);
    if (combo_toast_timer > 0) { draw_rect_2d(182,12,116,18,0xCC00AAFF); draw_text_2d(190,17,1.25f,0xFFFFFFFF,combo_toast_text); }
    draw_icon_button(10,214,"DRF",drift_lock || fabsf(player.slip_angle)>0.10f);
    draw_icon_button(66,214,"CAM",cam_mode==2);
    draw_icon_button(122,214,"TCS",tcs_on);
    draw_icon_button(178,214,"LGT",lights_on);
    if (show_minimap && mode == MODE_RACE) { draw_rect_2d(436,112,34,96,0xAA0D1118); draw_rect_2d(451,120,4,80,0x77FFFFFF); draw_rect_2d(445,192.0f-player.progress*70.0f,16,6,0xFF00EEFF); }
    draw_rect_2d(8,240,300,18,0xB80E1117);
    draw_hint_icon(12,242,"X","ACCEL"); draw_hint_icon(72,242,"[]","BRAKE");
    draw_hint_icon(132,242,"L","DRF"); draw_hint_icon(192,242,"R","TURBO"); draw_hint_icon(252,242,"ST","PAUSE");
    sceGuDepthMask(GU_FALSE); sceGuEnable(GU_DEPTH_TEST);
}

static void render_title(SceCtrlData *pad) {
    render_world_3d(pad,1); sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE);
    draw_rect_2d(0,0,SCR_WIDTH,SCR_HEIGHT,0x88000000);
    draw_text_2d(112,78,4.0f,0xFF00EEFF,"DREAM"); draw_text_2d(96,118,4.0f,0xFFFFFFFF,"DRIFT 3D");
    float pulse = 0.5f + 0.5f * sinf(title_timer * 4.0f);
    unsigned int pc = 0xFF000000 | ((int)(pulse*255)<<16) | ((int)(pulse*255)<<8) | 0xFF;
    draw_text_2d(152,190,1.8f,pc,"PRESS X");
    draw_text_2d(140,226,1.15f,0xAAFFFFFF,"PSP DREAM DRIFT 3D"); draw_text_2d(160,246,1.05f,0xAAFFFFFF,"BY GHOST1298");
    sceGuDepthMask(GU_FALSE); sceGuEnable(GU_DEPTH_TEST);
}
static void render_menu(SceCtrlData *pad) {
    render_world_3d(pad,1); sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE);
    draw_rect_2d(10,30,180,160,0xD810141C); draw_rect_2d(10,30,3,160,0xFF00EEFF);
    draw_text_2d(18,36,1.5f,0xFF00EEFF,"APEX DRIFT"); draw_text_2d(18,52,0.95f,0xAAFFFFFF,"SELECT MODE");
    const char *items[5] = {"1. HIGHWAY","2. RACE","3. CITY MAP","4. GARAGE","5. SETTINGS"};
    for (int i=0;i<5;i++) { float y=68.0f+i*22.0f; if (menu_sel==i) draw_rect_2d(14,y-2,172,18,0xCC00AAFF); draw_text_2d(18,y+2,1.15f,0xFFFFFFFF,items[i]); }
    const char *th[3]={"DAY","SUNSET","NIGHT"}; char info[64]; snprintf(info,sizeof(info),"%s  C:%d",th[road_theme],player.coins);
    draw_rect_2d(366,12,104,22,0xB810141C); draw_text_2d(374,18,1.35f,0xFF00EEFF,info);
    draw_rect_2d(360,220,110,42,0xB810141C); draw_text_2d(368,226,1.05f,0xAAFFFFFF,"UP/DOWN"); draw_text_2d(368,240,1.05f,0xAAFFFFFF,"X: SELECT");
    sceGuDepthMask(GU_FALSE); sceGuEnable(GU_DEPTH_TEST);
}
static void render_garage(SceCtrlData *pad) {
    render_world_3d(pad,2); sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE);
    draw_rect_2d(8,14,180,224,0xD810141C); draw_rect_2d(8,14,3,224,0xFF00EEFF);
    draw_text_2d(16,20,1.45f,0xFF00EEFF,"GARAGE");
    const char *h[3]={"LOW","MID","HIGH"}; char line[64];
    for (int i=0;i<8;i++) {
        float y=44.0f+i*22.0f; if (garage_sel==i) draw_rect_2d(12,y-2,172,19,0xCC00AAFF);
        if (i==0) { if (car_owned[car_model]) snprintf(line,sizeof(line),"%s [OK]",car_profiles[car_model].name); else snprintf(line,sizeof(line),"BUY %s %d",car_profiles[car_model].name,car_profiles[car_model].price); draw_text_2d(16,y+2,1.1f,0xFFFFFFFF,line); }
        if (i==1) { draw_text_2d(16,y+2,1.15f,0xFFFFFFFF,"COL:"); draw_rect_2d(58,y,22,12,paint_colors[paint_idx]); }
        if (i==2) { snprintf(line,sizeof(line),"WING: %s",spoiler_on?"ON":"OFF"); draw_text_2d(16,y+2,1.15f,0xFFFFFFFF,line); }
        if (i==3) { snprintf(line,sizeof(line),"RIDE: %s",h[ride_height+1]); draw_text_2d(16,y+2,1.15f,0xFFFFFFFF,line); }
        if (i==4) { draw_text_2d(16,y+2,1.1f,0xFFFFFFFF,"ENG"); draw_bar_2d(58,y+3,engine_lvl,5,0xFF00EEFF); }
        if (i==5) { draw_text_2d(16,y+2,1.1f,0xFFFFFFFF,"TRB"); draw_bar_2d(58,y+3,turbo_lvl,5,0xFFFFAA22); }
        if (i==6) { draw_text_2d(16,y+2,1.1f,0xFFFFFFFF,"BRK"); draw_bar_2d(58,y+3,brake_lvl,5,0xFF44DD66); }
        if (i==7) { draw_text_2d(16,y+2,1.1f,0xFFFFFFFF,"TIR"); draw_bar_2d(58,y+3,tire_lvl,5,0xFF3388FF); }
    }
    snprintf(line,sizeof(line),"C:%d  X:BUY/SET  O:BACK",player.coins);
    draw_rect_2d(8,244,464,22,0xD810141C); draw_text_2d(16,249,1.2f,0xFF00EEFF,line);
    sceGuDepthMask(GU_FALSE); sceGuEnable(GU_DEPTH_TEST);
}
static void render_settings(SceCtrlData *pad) {
    render_world_3d(pad,1); sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE);
    draw_rect_2d(10,20,240,224,0xD810141C); draw_rect_2d(10,20,3,224,0xFF00EEFF);
    draw_text_2d(18,26,1.5f,0xFF00EEFF,"SETTINGS");
    const char *th[3]={"DAY","SUNSET","NIGHT"}; char line[48];
    for (int i=0;i<6;i++) {
        float y=54.0f+i*28.0f; if (settings_sel==i) draw_rect_2d(14,y-3,232,22,0xCC00AAFF);
        if (i==0) { snprintf(line,sizeof(line),"LIGHTS: %s",lights_on?"ON":"OFF"); draw_text_2d(20,y+3,1.25f,0xFFFFFFFF,line); }
        if (i==1) { draw_text_2d(20,y+3,1.2f,0xFFFFFFFF,"SOUND"); draw_bar_2d(100,y+4,audio_vol,5,0xFF00EEFF); }
        if (i==2) { draw_text_2d(20,y+3,1.2f,0xFFFFFFFF,"CAM"); draw_bar_2d(100,y+4,cam_sens,5,0xFFFFAA22); }
        if (i==3) { draw_text_2d(20,y+3,1.2f,0xFFFFFFFF,"TRAFFIC"); draw_bar_2d(100,y+4,traffic_density,3,0xFF44DD66); }
        if (i==4) { snprintf(line,sizeof(line),"MAP: %s",th[road_theme]); draw_text_2d(20,y+3,1.25f,0xFFFFFFFF,line); }
        if (i==5) { snprintf(line,sizeof(line),"FONT: %s",smooth_font?"SMOOTH":"BLOCK"); draw_text_2d(20,y+3,1.25f,0xFFFFFFFF,line); }
    }
    draw_rect_2d(10,246,240,22,0xD810141C); draw_text_2d(18,251,1.2f,0xFF00EEFF,"X:CHANGE   O:BACK");
    sceGuDepthMask(GU_FALSE); sceGuEnable(GU_DEPTH_TEST);
}

static void init_gu(void) {
    sceGuInit(); sceGuStart(GU_DIRECT, dlist);
    sceGuDrawBuffer(GU_PSM_8888, fbp0, BUF_WIDTH);
    sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, fbp1, BUF_WIDTH);
    sceGuDepthBuffer(zbp, BUF_WIDTH);
    sceGuOffset(2048 - (SCR_WIDTH/2), 2048 - (SCR_HEIGHT/2));
    sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
    sceGuDepthRange(0x0000, 0xFFFF);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT); sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_LEQUAL); sceGuEnable(GU_DEPTH_TEST); sceGuDepthMask(GU_FALSE);
    sceGuDisable(GU_TEXTURE_2D); sceGuDisable(GU_LIGHTING); sceGuDisable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH); sceGuFinish(); sceGuSync(0,0);
    sceDisplayWaitVblankStart(); sceGuDisplay(GU_TRUE);
}

int main(void) {
    init_gu(); pspAudioInit(); pspAudioSetChannelCallback(0, audio_callback, NULL);
    init_city_collision_bounds();
    player.coins = 500; player.x = -2.5f;
    SceCtrlData pad, prev; memset(&prev, 0, sizeof(prev));
    sceCtrlSetSamplingCycle(0); sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    unsigned int last_tick = sceKernelGetSystemTimeLow();

    while (1) {
        unsigned int now_tick = sceKernelGetSystemTimeLow();
        float dt = (float)(now_tick - last_tick) / 1000000.0f; last_tick = now_tick;
        if (dt > 0.05f) dt = 0.05f;
        if (dt <= 0.0001f) dt = 0.016f;
        if (combo_toast_timer > 0) combo_toast_timer -= dt;
        sceCtrlReadBufferPositive(&pad, 1);
        unsigned int pressed = pad.Buttons & ~prev.Buttons;
        sceGuStart(GU_DIRECT, dlist);

        if (state == STATE_TITLE) {
            title_timer += dt; g_engine_freq = car_profiles[car_model].base_freq + 6.0f;
            g_engine_amp = 0.03f; g_turbo_spool = 0; g_drift_amount = 0;
            render_title(&pad); if (pressed & PSP_CTRL_CROSS) { state = STATE_MENU; menu_sel = 0; }
        } else if (state == STATE_MENU) {
            menu_cam_t += dt; g_engine_freq = car_profiles[car_model].base_freq + 6.0f;
            g_engine_amp = 0.03f; g_turbo_spool = 0; g_drift_amount = 0;
            if (pressed & PSP_CTRL_UP) menu_sel = (menu_sel + 4) % 5;
            if (pressed & PSP_CTRL_DOWN) menu_sel = (menu_sel + 1) % 5;
            if (pressed & PSP_CTRL_CROSS) {
                if (menu_sel == 0) { reset_player(MODE_TRAFFIC); state = STATE_PLAYING; }
                if (menu_sel == 1) { reset_player(MODE_RACE); state = STATE_PLAYING; }
                if (menu_sel == 2) { reset_player(MODE_OPEN_ROAM); state = STATE_PLAYING; }
                if (menu_sel == 3) { return_state = STATE_MENU; state = STATE_GARAGE; }
                if (menu_sel == 4) { return_state = STATE_MENU; state = STATE_SETTINGS; }
            }
            render_menu(&pad);
        } else if (state == STATE_GARAGE) {
            if (pad.Buttons & PSP_CTRL_LTRIGGER) garage_yaw -= 1.8f * dt;
            if (pad.Buttons & PSP_CTRL_RTRIGGER) garage_yaw += 1.8f * dt;
            if (pressed & PSP_CTRL_UP) garage_sel = (garage_sel + 7) % 8;
            if (pressed & PSP_CTRL_DOWN) garage_sel = (garage_sel + 1) % 8;
            if (pressed & PSP_CTRL_CROSS) {
                if (garage_sel == 0) { int nx = (car_model+1)%NUM_CARS;
                    if (car_owned[nx]) car_model=nx;
                    else if (player.coins >= car_profiles[nx].price) { player.coins-=car_profiles[nx].price; car_owned[nx]=1; car_model=nx; }
                    else car_model=nx; }
                if (garage_sel == 1) paint_idx = (paint_idx + 1) % 8;
                if (garage_sel == 2) spoiler_on = !spoiler_on;
                if (garage_sel == 3) ride_height = (ride_height >= 1) ? -1 : (ride_height + 1);
                if (garage_sel == 4 && engine_lvl < 5 && player.coins >= 100) { player.coins -= 100; engine_lvl++; }
                if (garage_sel == 5 && turbo_lvl  < 5 && player.coins >= 100) { player.coins -= 100; turbo_lvl++; }
                if (garage_sel == 6 && brake_lvl  < 5 && player.coins >= 100) { player.coins -= 100; brake_lvl++; }
                if (garage_sel == 7 && tire_lvl   < 5 && player.coins >= 100) { player.coins -= 100; tire_lvl++; }
            }
            if (pressed & PSP_CTRL_CIRCLE) state = return_state;
            render_garage(&pad);
        } else if (state == STATE_SETTINGS) {
            menu_cam_t += dt;
            if (pressed & PSP_CTRL_UP) settings_sel = (settings_sel + 5) % 6;
            if (pressed & PSP_CTRL_DOWN) settings_sel = (settings_sel + 1) % 6;
            if (pressed & PSP_CTRL_CROSS) {
                if (settings_sel == 0) lights_on = !lights_on;
                if (settings_sel == 1) audio_vol = (audio_vol + 1) % 6;
                if (settings_sel == 2) cam_sens = (cam_sens % 5) + 1;
                if (settings_sel == 3) traffic_density = (traffic_density % 3) + 1;
                if (settings_sel == 4) road_theme = (road_theme + 1) % 3;
                if (settings_sel == 5) smooth_font = !smooth_font;
            }
            if (pressed & PSP_CTRL_CIRCLE) state = return_state;
            render_settings(&pad);
        } else if (state == STATE_PLAYING) {
            handle_combos(&pad, &prev); update_car(&pad, dt);
            render_world_3d(&pad, 0); render_hud_2d();
            if (pressed & PSP_CTRL_START) { pause_sel = 0; state = STATE_PAUSED; }
        } else if (state == STATE_PAUSED) {
            g_engine_amp = 0.025f; g_turbo_spool = 0; g_drift_amount = 0;
            render_world_3d(&pad, 0); render_hud_2d();
            sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE);
            draw_rect_2d(128,56,224,158,0xE610141C); draw_rect_2d(128,56,4,158,0xFF00EEFF);
            draw_text_2d(176,66,1.8f,0xFF00EEFF,"PAUSED");
            const char *pi[4]={"RESUME","GARAGE","SETTINGS","MAIN MENU"};
            for (int i=0;i<4;i++) { float y=96.0f+i*27.0f; if (pause_sel==i) draw_rect_2d(140,y-3,200,22,0xCC00AAFF); draw_text_2d(150,y+2,1.5f,0xFFFFFFFF,pi[i]); }
            sceGuDepthMask(GU_FALSE); sceGuEnable(GU_DEPTH_TEST);
            if (pressed & PSP_CTRL_UP) pause_sel = (pause_sel + 3) % 4;
            if (pressed & PSP_CTRL_DOWN) pause_sel = (pause_sel + 1) % 4;
            if (pressed & PSP_CTRL_CROSS) {
                if (pause_sel == 0) state = STATE_PLAYING;
                if (pause_sel == 1) { return_state = STATE_PAUSED; state = STATE_GARAGE; }
                if (pause_sel == 2) { return_state = STATE_PAUSED; state = STATE_SETTINGS; }
                if (pause_sel == 3) state = STATE_MENU;
            }
            if (pressed & PSP_CTRL_START) state = STATE_PLAYING;
        } else if (state == STATE_GAMEOVER) {
            g_engine_amp = 0.025f; g_turbo_spool = 0; g_drift_amount = 0;
            render_world_3d(&pad, 0); sceGuDisable(GU_DEPTH_TEST); sceGuDepthMask(GU_TRUE);
            draw_rect_2d(75,76,330,120,0xE610141C); draw_text_2d(128,94,2.0f,0xFF00EEFF,"STAGE COMPLETE");
            char out[64]; snprintf(out,sizeof(out),"PTS:%d  C:%d",player.score,player.coins);
            draw_text_2d(126,128,1.85f,0xFFFFFFFF,out); draw_text_2d(134,162,1.65f,0xFF00EEFF,"PRESS X FOR MENU");
            sceGuDepthMask(GU_FALSE); sceGuEnable(GU_DEPTH_TEST);
            if (pressed & PSP_CTRL_CROSS) state = STATE_MENU;
        }
        sceGuFinish(); sceGuSync(0,0); sceDisplayWaitVblankStart(); sceGuSwapBuffers();
        prev = pad;
    }
    return 0;
}
