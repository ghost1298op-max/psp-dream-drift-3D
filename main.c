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

/* ---------------- States & Modes ---------------- */
typedef enum {
    STATE_TITLE = 0,
    STATE_MENU,
    STATE_GARAGE,
    STATE_SETTINGS,
    STATE_PLAYING,
    STATE_PAUSED,
    STATE_GAMEOVER
} GameState;

typedef enum {
    MODE_TRAFFIC = 0,
    MODE_RACE,
    MODE_OPEN_ROAM
} GameMode;

/* ---------------- Car Profiles ---------------- */
typedef struct {
    const char *name;
    int price;
    float length_s;
    float width_s;
    float height_s;
    float top_speed_bonus;
    float base_freq;
    float turbo_pitch;
    float mass;
    float grip;
} CarProfile;

static const CarProfile car_profiles[6] = {
    {"S15 COUPE",    0,   4.38f, 1.96f, 1.30f, 0.0f, 44.0f, 1.00f, 1.00f, 1.00f},
    {"RX DRIFT",     300, 4.25f, 1.98f, 1.25f, 1.2f, 52.0f, 1.18f, 0.95f, 1.10f},
    {"GTR TURBO",    600, 4.46f, 2.04f, 1.35f, 2.6f, 48.0f, 1.35f, 1.15f, 0.95f},
    {"V8 GT",        900, 4.58f, 2.10f, 1.30f, 3.8f, 38.0f, 0.85f, 1.25f, 0.90f},
    {"PICKUP 4X4",  1200, 5.10f, 2.15f, 1.80f, 2.0f, 36.0f, 0.80f, 1.40f, 0.85f},
    {"CLASSIC 69",  1500, 4.90f, 2.05f, 1.40f, 4.2f, 40.0f, 0.95f, 1.10f, 0.92f}
};
#define NUM_CARS 6

/* ---------------- Car State ---------------- */
typedef struct {
    float x, y, z;
    float vx, vz;          // world velocity
    float speed;           // forward speed (m/s)
    float lateral;         // lateral speed (m/s)
    float heading;         // yaw angle (rad)
    float yaw_rate;        // rad/s
    float slip_angle;      // visual/dynamic slip
    float rpm;
    int gear;
    float boost_fuel;
    float boost_psi;
    int score;
    int coins;
    float progress;
} Car;

typedef struct {
    float x, z;
    float speed;
    int lane;
    int is_bot;
    int active;
    unsigned int color;
    int style;
    int dir;
} TrafficCar;

typedef struct { unsigned int color; float x, y, z; } Vertex3D;
typedef struct { unsigned int color; float x, y, z; } Vertex2D;

static unsigned int __attribute__((aligned(16))) dlist[524288];
static void *fbp0 = (void *)0x00000000;
static void *fbp1 = (void *)0x00088000;
static void *zbp  = (void *)0x00110000;

static GameState state = STATE_TITLE;
static GameMode mode = MODE_TRAFFIC;
static int menu_sel = 0;
static int garage_sel = 0;
static int settings_sel = 0;
static int pause_sel = 0;

static int car_owned[NUM_CARS] = {1,0,0,0,0,0};
static int car_model = 0;
static int paint_idx = 5;
static int spoiler_on = 1;
static int ride_height = 0;
static int engine_lvl = 1;
static int turbo_lvl  = 1;
static int brake_lvl  = 1;
static int tire_lvl   = 1;

static const unsigned int paint_colors[8] = {
    0xFF3A414E, 0xFF2230E8, 0xFFE89E1E, 0xFF32BC68,
    0xFF00D6FF, 0xFFF2F5F8, 0xFFD62F2F, 0xFF1A1A1A
};

static int audio_vol = 3;
static int cam_sens = 3;
static int traffic_density = 2;
static int road_theme = 2;
static int show_minimap = 1;

static Car player;
static TrafficCar traffic[14];

static int cam_mode = 0;
static int drift_lock = 0;
static int lights_on = 1;
static int tcs_on = 1;
static float menu_cam_t = 0.0f;
static float garage_yaw = 0.75f;
static float combo_toast_timer = 0.0f;
static char combo_toast_text[32] = "";
static float title_timer = 0.0f;
static float fade_alpha = 1.0f;

/* audio */
static volatile float g_engine_freq = 50.0f;
static volatile float g_engine_amp = 0.08f;
static volatile float g_turbo_spool = 0.0f;
static volatile float g_bov_decay = 0.0f;
static volatile float g_drift_amount = 0.0f;
static float g_phase_main = 0.0f;
static float g_phase_sub = 0.0f;
static float g_phase_turbo = 0.0f;
static float g_lp_noise = 0.0f;
static unsigned int g_rng = 123456789u;

static unsigned int fast_rand(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}

static void trigger_toast(const char *msg) {
    snprintf(combo_toast_text, sizeof(combo_toast_text), "%s", msg);
    combo_toast_timer = 1.4f;
}

/* ---------------- Audio (improved) ---------------- */
static void audio_callback(void *buf, unsigned int reqn, void *pdata) {
    (void)pdata;
    short *out = (short *)buf;
    float sample_rate = 44100.0f;
    float vol_scale = ((float)audio_vol / 5.0f) * 0.55f;
    float pitch_mul = car_profiles[car_model].turbo_pitch;

    for (unsigned int i = 0; i < reqn; i++) {
        g_phase_main += g_engine_freq / sample_rate;
        if (g_phase_main >= 1.0f) g_phase_main -= 1.0f;
        g_phase_sub += (g_engine_freq * 0.5f) / sample_rate;
        if (g_phase_sub >= 1.0f) g_phase_sub -= 1.0f;

        float eng = sinf(g_phase_main * 2.0f * PI) * 0.50f +
                    sinf(g_phase_sub * 2.0f * PI) * 0.40f;

        float turbo_freq = (950.0f * pitch_mul) + g_turbo_spool * (1900.0f * pitch_mul);
        g_phase_turbo += turbo_freq / sample_rate;
        if (g_phase_turbo >= 1.0f) g_phase_turbo -= 1.0f;

        float spool_wave = sinf(g_phase_turbo * 2.0f * PI) * (g_turbo_spool * 0.12f);

        float raw_noise = ((float)(fast_rand() & 0xFFFF) / 32768.0f) - 1.0f;
        g_lp_noise += (raw_noise - g_lp_noise) * 0.06f;
        float noise = g_lp_noise;

        float bov = 0.0f;
        if (g_bov_decay > 0.01f) {
            float flutter = 0.5f + 0.5f * sinf(g_phase_turbo * 0.12f * PI);
            bov = noise * g_bov_decay * flutter * 0.10f;
        }

        float screech = noise * (g_drift_amount * 0.030f);
        float sample = (eng * g_engine_amp + spool_wave + bov + screech) * vol_scale;
        if (sample > 0.80f) sample = 0.80f;
        if (sample < -0.80f) sample = -0.80f;

        short s = (short)(sample * 32767.0f);
        out[i * 2] = s;
        out[i * 2 + 1] = s;
    }
}

/* ---------------- Font ---------------- */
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
        default:  { static const unsigned char g[7]={0x00,0x00,0x00,0x00,0x00,0x00,0x00}; return g[row]; }
    }
}

static void draw_rect_2d(float x, float y, float w, float h, unsigned int color) {
    Vertex2D *v = (Vertex2D *)sceGuGetMemory(2 * sizeof(Vertex2D));
    v[0].color = color; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].color = color; v[1].x = x + w; v[1].y = y + h; v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, v);
}

static void draw_text_2d(float x, float y, float scale, unsigned int color, const char *txt) {
    float cx = x;
    unsigned int shadow = 0xAA06080C;
    for (int i = 0; txt[i] != '\0'; i++) {
        char c = txt[i];
        for (int r = 0; r < 7; r++) {
            unsigned char bits = glyph_5x7(c, r);
            for (int col = 0; col < 5; col++) {
                if (bits & (1 << (4 - col))) {
                    draw_rect_2d(cx + col * scale + 1.0f, y + r * scale + 1.0f, scale, scale, shadow);
                    draw_rect_2d(cx + col * scale, y + r * scale, scale, scale, color);
                }
            }
        }
        cx += 5.7f * scale;
    }
}

static void draw_bar_2d(float x, float y, int level, int max_lvl, unsigned int fill_col) {
    float step = 11.0f;
    for (int i = 0; i < max_lvl; i++) {
        unsigned int col = (i < level) ? fill_col : 0x553A404A;
        draw_rect_2d(x + i * (step + 2.0f), y, step, 6.5f, col);
    }
}

static void draw_circular_speedo(float cx, float cy, float radius, float speed_ratio, int kmh, int gear) {
    int segs = 28;
    for (int i = 0; i <= segs; i++) {
        float t = (float)i / segs;
        float ang = (-2.35f) + t * 4.70f;
        float px = cx + cosf(ang) * radius;
        float py = cy + sinf(ang) * radius;
        unsigned int tick_col = (t > 0.78f) ? 0xFF3344FF : 0xCCFFFFFF;
        float sz = (i % 4 == 0) ? 3.5f : 2.0f;
        draw_rect_2d(px - sz * 0.5f, py - sz * 0.5f, sz, sz, tick_col);
    }
    float clamped = fminf(fmaxf(speed_ratio, 0.0f), 1.0f);
    float needle_ang = (-2.35f) + clamped * 4.70f;
    for (int s = 1; s <= 12; s++) {
        float d = (radius - 3.0f) * ((float)s / 12.0f);
        float nx = cx + cosf(needle_ang) * d;
        float ny = cy + sinf(needle_ang) * d;
        draw_rect_2d(nx - 1.5f, ny - 1.5f, 3.0f, 3.0f, 0xFF2244FF);
    }
    char buf[24];
    snprintf(buf, sizeof(buf), "%d", kmh);
    draw_text_2d(cx - 14.0f, cy + 8.0f, 1.8f, 0xFFFFFFFF, buf);
    char gbuf[8];
    snprintf(gbuf, sizeof(gbuf), "%c", (gear == -1) ? 'R' : ('0' + gear));
    draw_rect_2d(cx + radius - 6.0f, cy - 8.0f, 14.0f, 16.0f, 0xCC12161E);
    draw_text_2d(cx + radius - 2.0f, cy - 5.0f, 1.3f, 0xFF00EEFF, gbuf);
}

/* ---------------- 3D Primitives ---------------- */
static void draw_box_3d(float cx, float cy, float cz, float sx, float sy, float sz, unsigned int color) {
    float hx = sx * 0.5f, hy = sy * 0.5f, hz = sz * 0.5f;
    Vertex3D *v = (Vertex3D *)sceGuGetMemory(36 * sizeof(Vertex3D));
    float p[8][3] = {
        {cx - hx, cy - hy, cz + hz}, {cx + hx, cy - hy, cz + hz},
        {cx + hx, cy + hy, cz + hz}, {cx - hx, cy + hy, cz + hz},
        {cx - hx, cy - hy, cz - hz}, {cx + hx, cy - hy, cz - hz},
        {cx + hx, cy + hy, cz - hz}, {cx - hx, cy + hy, cz - hz}
    };
    int idx[36] = {
        0,1,2, 2,3,0, 5,4,7, 7,6,5,
        4,0,3, 3,7,4, 1,5,6, 6,2,1,
        3,2,6, 6,7,3, 4,5,1, 1,0,4
    };
    for (int i = 0; i < 36; i++) {
        v[i].color = color;
        v[i].x = p[idx[i]][0];
        v[i].y = p[idx[i]][1];
        v[i].z = p[idx[i]][2];
    }
    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 36, 0, v);
}

static void draw_ground_tile_3d(float cx, float y, float cz, float size, unsigned int color) {
    float h = size * 0.5f;
    Vertex3D *v = (Vertex3D *)sceGuGetMemory(6 * sizeof(Vertex3D));
    v[0] = (Vertex3D){color, cx - h, y, cz - h};
    v[1] = (Vertex3D){color, cx + h, y, cz - h};
    v[2] = (Vertex3D){color, cx + h, y, cz + h};
    v[3] = (Vertex3D){color, cx + h, y, cz + h};
    v[4] = (Vertex3D){color, cx - h, y, cz + h};
    v[5] = (Vertex3D){color, cx - h, y, cz - h};
    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 6, 0, v);
}

static void draw_cylinder_z(float cx, float cy, float cz, float radius, float width, int segs, unsigned int color) {
    int tris = segs * 2;
    Vertex3D *v = (Vertex3D *)sceGuGetMemory(tris * 3 * sizeof(Vertex3D));
    float hw = width * 0.5f;
    int k = 0;
    for (int i = 0; i < segs; i++) {
        float a0 = (float)i / segs * 2.0f * PI;
        float a1 = (float)(i + 1) / segs * 2.0f * PI;
        float y0 = cy + sinf(a0) * radius;
        float z0 = cz + cosf(a0) * radius;
        float y1 = cy + sinf(a1) * radius;
        float z1 = cz + cosf(a1) * radius;
        v[k++] = (Vertex3D){color, cx - hw, y0, z0};
        v[k++] = (Vertex3D){color, cx + hw, y0, z0};
        v[k++] = (Vertex3D){color, cx + hw, y1, z1};
        v[k++] = (Vertex3D){color, cx + hw, y1, z1};
        v[k++] = (Vertex3D){color, cx - hw, y1, z1};
        v[k++] = (Vertex3D){color, cx - hw, y0
