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

typedef enum {
    STATE_MENU = 0,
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

typedef struct {
    const char *name;
    int price;
    float length_s;
    float width_s;
    float top_speed_bonus;
    float base_freq;
    float turbo_pitch;
} CarProfile;

typedef struct {
    float x, y, z;
    float lat_vel;
    float speed;
    float heading;
    float drift_angle;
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

typedef struct {
    unsigned int color;
    float x, y, z;
} Vertex3D;

typedef struct {
    unsigned int color;
    float x, y, z;
} Vertex2D;

static unsigned int __attribute__((aligned(16))) dlist[262144];
static void *fbp0 = (void *)0x00000000;
static void *fbp1 = (void *)0x00088000;
static void *zbp  = (void *)0x00110000;

static const CarProfile car_profiles[4] = {
    {"S15 COUPE", 0,   4.38f, 1.96f, 0.0f, 44.0f, 1.00f},
    {"RX DRIFT",  300, 4.25f, 1.98f, 1.2f, 52.0f, 1.18f},
    {"GTR TURBO", 600, 4.46f, 2.04f, 2.6f, 48.0f, 1.35f},
    {"V8 GT",     900, 4.58f, 2.10f, 3.8f, 38.0f, 0.85f}
};

static GameState state = STATE_MENU;
static GameMode mode = MODE_TRAFFIC;
static int menu_sel = 0;
static int garage_sel = 0;
static int settings_sel = 0;
static int pause_sel = 0;

static int car_owned[4] = {1, 0, 0, 0};
static int car_model = 0;
static int paint_idx = 5;
static int spoiler_on = 1;
static int ride_height = 0;
static int engine_lvl = 1;
static int turbo_lvl  = 1;
static int brake_lvl  = 1;
static int tire_lvl   = 1;

static const unsigned int paint_colors[6] = {
    0xFF3A414E,
    0xFF2230E8,
    0xFFE89E1E,
    0xFF32BC68,
    0xFF00D6FF,
    0xFFF2F5F8
};

static int audio_vol = 3;
static int cam_sens = 3;
static int traffic_density = 1;
static int road_theme = 2; // 0: DAY, 1: SUNSET, 2: MOUNTAIN NIGHT
static int show_minimap = 1;

static Car player;
static TrafficCar traffic[12];

static int cam_mode = 0;
static int drift_lock = 0;
static int lights_on = 1;
static int tcs_on = 1;
static float menu_cam_t = 0.0f;
static float garage_yaw = 0.75f;
static float combo_toast_timer = 0.0f;
static char combo_toast_text[32] = "";

// صوت محرك + تيربو حقيقي (spool + flutter/blow-off خفيف)
static volatile float g_engine_freq = 50.0f;
static volatile float g_engine_amp = 0.08f;
static volatile float g_turbo_spool = 0.0f;
static volatile float g_bov_decay = 0.0f;
static volatile float g_drift_amount = 0.0f;
static float g_phase_main = 0.0f;
static float g_phase_sub = 0.0f;
static float g_phase_turbo = 0.0f;
static unsigned int g_rng = 123456789u;

static unsigned int fast_rand(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}

static void trigger_toast(const char *msg) {
    snprintf(combo_toast_text, sizeof(combo_toast_text), "%s", msg);
    combo_toast_timer = 1.4f;
}

static void audio_callback(void *buf, unsigned int reqn, void *pdata) {
    (void)pdata;
    short *out = (short *)buf;
    float sample_rate = 44100.0f;
    float vol_scale = ((float)audio_vol / 5.0f) * 0.65f;
    float pitch_mul = car_profiles[car_model].turbo_pitch;

    for (unsigned int i = 0; i < reqn; i++) {
        g_phase_main += g_engine_freq / sample_rate;
        if (g_phase_main >= 1.0f) g_phase_main -= 1.0f;

        g_phase_sub += (g_engine_freq * 0.5f) / sample_rate;
        if (g_phase_sub >= 1.0f) g_phase_sub -= 1.0f;

        float eng = sinf(g_phase_main * 2.0f * PI) * 0.55f +
                    sinf(g_phase_sub * 2.0f * PI) * 0.45f;

        float turbo_freq = (950.0f * pitch_mul) + g_turbo_spool * (1900.0f * pitch_mul);
        g_phase_turbo += turbo_freq / sample_rate;
        if (g_phase_turbo >= 1.0f) g_phase_turbo -= 1.0f;

        float spool_wave = sinf(g_phase_turbo * 2.0f * PI) * (g_turbo_spool * 0.16f);
        float noise = ((float)(fast_rand() & 0xFFFF) / 32768.0f) - 1.0f;

        float bov = 0.0f;
        if (g_bov_decay > 0.01f) {
            float flutter = 0.5f + 0.5f * sinf(g_phase_turbo * 0.12f * PI);
            bov = noise * g_bov_decay * flutter * 0.18f;
        }

        float screech = noise * (g_drift_amount * 0.055f);
        float sample = (eng * g_engine_amp + spool_wave + bov + screech) * vol_scale;
        if (sample > 0.88f) sample = 0.88f;
        if (sample < -0.88f) sample = -0.88f;

        short s = (short)(sample * 32767.0f);
        out[i * 2] = s;
        out[i * 2 + 1] = s;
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
        case 'K': { static const unsigned char g[7]={0x11,0x12,0x14,0x18,0x14,0x12,0x11}; return g[row]; }
        case 'L': { static const unsigned char g[7]={0x10,0x10,0x10,0x10,0x10,0x10,0x1F}; return g[row]; }
        case 'M': { static const unsigned char g[7]={0x11,0x1B,0x15,0x15,0x11,0x11,0x11}; return g[row]; }
        case 'N': { static const unsigned char g[7]={0x11,0x19,0x15,0x13,0x11,0x11,0x11}; return g[row]; }
        case 'O': { static const unsigned char g[7]={0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}; return g[row]; }
        case 'P': { static const unsigned char g[7]={0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}; return g[row]; }
        case 'R': { static const unsigned char g[7]={0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}; return g[row]; }
        case 'S': { static const unsigned char g[7]={0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}; return g[row]; }
        case 'T': { static const unsigned char g[7]={0x1F,0x04,0x04,0x04,0x04,0x04,0x04}; return g[row]; }
        case 'U': { static const unsigned char g[7]={0x11,0x11,0x11,0x11,0x11,0x11,0x0E}; return g[row]; }
        case 'V': { static const unsigned char g[7]={0x11,0x11,0x11,0x11,0x11,0x0A,0x04}; return g[row]; }
        case 'W': { static const unsigned char g[7]={0x11,0x11,0x11,0x15,0x15,0x1B,0x11}; return g[row]; }
        case 'X': { static const unsigned char g[7]={0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}; return g[row]; }
        case 'Y': { static const unsigned char g[7]={0x11,0x11,0x0A,0x04,0x04,0x04,0x04}; return g[row]; }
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
        0,1,2, 2,3,0,
        5,4,7, 7,6,5,
        4,0,3, 3,7,4,
        1,5,6, 6,2,1,
        3,2,6, 6,7,3,
        4,5,1, 1,0,4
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
        v[k++] = (Vertex3D){color, cx - hw, y0, z0};
    }
    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, tris * 3, 0, v);
}

static void draw_cone_y(float cx, float base_y, float cz, float radius, float height, int segs, unsigned int color) {
    int tris = segs * 2;
    Vertex3D *v = (Vertex3D *)sceGuGetMemory(tris * 3 * sizeof(Vertex3D));
    int k = 0;

    for (int i = 0; i < segs; i++) {
        float a0 = (float)i / segs * 2.0f * PI;
        float a1 = (float)(i + 1) / segs * 2.0f * PI;
        float x0 = cx + cosf(a0) * radius;
        float z0 = cz + sinf(a0) * radius;
        float x1 = cx + cosf(a1) * radius;
        float z1 = cz + sinf(a1) * radius;

        v[k++] = (Vertex3D){color, cx, base_y + height, cz};
        v[k++] = (Vertex3D){color, x0, base_y, z0};
        v[k++] = (Vertex3D){color, x1, base_y, z1};

        v[k++] = (Vertex3D){color, cx, base_y, cz};
        v[k++] = (Vertex3D){color, x1, base_y, z1};
        v[k++] = (Vertex3D){color, x0, base_y, z0};
    }
    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, tris * 3, 0, v);
}

static void draw_tree_3d(float x, float z, float scale) {
    draw_box_3d(x, 0.8f * scale, z, 0.34f * scale, 1.6f * scale, 0.34f * scale, 0xFF28476B);
    draw_cone_y(x, 1.3f * scale, z, 1.45f * scale, 1.9f * scale, 8, 0xFF2B7A3B);
    draw_cone_y(x, 2.3f * scale, z, 1.05f * scale, 1.6f * scale, 8, 0xFF3AA34E);
}

static void draw_lamp_3d(float x, float z, int night) {
    draw_box_3d(x, 2.5f, z, 0.18f, 5.0f, 0.18f, 0xFF454D59);
    draw_box_3d(x, 5.0f, z, 0.9f, 0.16f, 0.24f, 0xFF454D59);
    draw_box_3d(x, 4.86f, z, 0.55f, 0.12f, 0.18f, night ? 0xFF99E8FF : 0xFF8899AA);
}

static void draw_car_3d(float x, float y, float z, float yaw, unsigned int body_col, int brake_lights, int is_player, int style) {
    float lift = is_player ? (ride_height * 0.08f) : 0.0f;
    float length_s = car_profiles[style % 4].length_s;
    float width_s  = car_profiles[style % 4].width_s;

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    ScePspFVector3 pos = {x, y + 0.56f + lift, z};
    ScePspFVector3 rot = {0.0f, -yaw, 0.0f};
    sceGumTranslate(&pos);
    sceGumRotateXYZ(&rot);

    draw_box_3d(0.0f, -0.49f - lift, 0.0f, width_s + 0.22f, 0.02f, length_s + 0.22f, 0x88080A0D);

    draw_box_3d(0.0f, 0.12f, 0.0f, width_s, 0.26f, length_s, body_col);
    draw_box_3d(0.0f, 0.25f, length_s * 0.28f, width_s * 0.92f, 0.14f, length_s * 0.36f, body_col);
    draw_box_3d(0.0f, 0.34f, length_s * 0.40f, width_s * 0.76f, 0.09f, length_s * 0.18f, body_col);
    draw_box_3d(0.0f, 0.24f, -length_s * 0.33f, width_s * 0.92f, 0.14f, length_s * 0.28f, body_col);

    draw_box_3d(0.0f, 0.46f, 0.18f, width_s * 0.78f, 0.22f, 0.55f, 0xFF1A222E);
    draw_box_3d(0.0f, 0.46f, -0.62f, width_s * 0.76f, 0.20f, 0.50f, 0xFF1A222E);
    draw_box_3d(0.0f, 0.57f, -0.22f, width_s * 0.74f, 0.10f, 0.88f, body_col);

    if (!is_player || spoiler_on) {
        draw_box_3d(0.0f, 0.58f, -length_s * 0.47f, width_s * 1.00f, 0.06f, 0.26f, body_col);
        draw_box_3d(-width_s * 0.35f, 0.42f, -length_s * 0.47f, 0.08f, 0.22f, 0.16f, 0xFF14181E);
        draw_box_3d( width_s * 0.35f, 0.42f, -length_s * 0.47f, 0.08f, 0.22f, 0.16f, 0xFF14181E);
    }

    float wx = width_s * 0.52f;
    float wz = length_s * 0.31f;
    draw_cylinder_z(-wx, -0.14f,  wz, 0.36f, 0.26f, 10, 0xFF121418);
    draw_cylinder_z( wx, -0.14f,  wz, 0.36f, 0.26f, 10, 0xFF121418);
    draw_cylinder_z(-wx, -0.14f, -wz, 0.36f, 0.26f, 10, 0xFF121418);
    draw_cylinder_z( wx, -0.14f, -wz, 0.36f, 0.26f, 10, 0xFF121418);

    unsigned int tail_col = brake_lights ? 0xFF2222FF : 0xFF1111CC;
    draw_box_3d(-width_s * 0.34f, 0.18f, -length_s * 0.51f, 0.46f, 0.12f, 0.10f, tail_col);
    draw_box_3d( width_s * 0.34f, 0.18f, -length_s * 0.51f, 0.46f, 0.12f, 0.10f, tail_col);

    unsigned int head_col = lights_on ? 0xFFE8FFFF : 0xFF2A3544;
    draw_box_3d(-width_s * 0.34f, 0.18f,  length_s * 0.51f, 0.44f, 0.11f, 0.10f, head_col);
    draw_box_3d( width_s * 0.34f, 0.18f,  length_s * 0.51f, 0.44f, 0.11f, 0.10f, head_col);

    sceGumLoadIdentity();
}

static void init_traffic(void) {
    float fwd_lanes[3] = {-5.4f, -2.5f, 0.4f};
    float ret_lanes[3] = {11.6f, 14.5f, 17.4f};
    int count = (traffic_density == 1) ? 5 : (traffic_density == 3 ? 10 : 7);
    unsigned int palette[5] = {
        0xFF3355FF, 0xFF33DD66, 0xFFEEAA22, 0xFFFF55AA, 0xFFDDDDDD
    };

    for (int i = 0; i < 12; i++) {
        int is_ret = (mode != MODE_OPEN_ROAM && (i % 4 == 3));
        int lane = i % 3;
        traffic[i].dir = is_ret ? -1 : 1;
        traffic[i].lane = lane;
        traffic[i].x = is_ret ? ret_lanes[lane] : fwd_lanes[lane];
        traffic[i].z = player.z + (is_ret ? 95.0f : 48.0f) + i * 38.0f;
        traffic[i].is_bot = (mode == MODE_RACE && !is_ret && i < 2) ? 1 : 0;
        traffic[i].speed = is_ret ? -11.0f : (traffic[i].is_bot ? (16.0f + i * 1.0f) : (8.5f + (i % 3) * 1.8f));
        traffic[i].active = (mode == MODE_OPEN_ROAM || i < count) ? 1 : 0;
        traffic[i].color = palette[i % 5];
        traffic[i].style = i % 4;
    }
}

static void reset_player(GameMode selected_mode) {
    int saved_coins = player.coins;
    mode = selected_mode;
    memset(&player, 0, sizeof(Car));
    player.x = -2.5f;
    player.coins = saved_coins;
    player.gear = 1;
    player.rpm = 1000.0f;
    player.boost_fuel = 100.0f;
    init_traffic();
}

// تركيبات أزرار صحيحة تطابق التعليمات المعروضة في الشاشة
static void handle_combos(SceCtrlData *pad, SceCtrlData *prev) {
    unsigned int pressed_now = pad->Buttons & ~prev->Buttons;
    if ((pad->Buttons & PSP_CTRL_RTRIGGER) && (pressed_now & PSP_CTRL_TRIANGLE)) {
        cam_mode = (cam_mode + 1) % 3;
        trigger_toast("CAM SWITCHED");
    }
    if ((pad->Buttons & PSP_CTRL_LTRIGGER) && (pressed_now & PSP_CTRL_SQUARE)) {
        drift_lock = !drift_lock;
        trigger_toast(drift_lock ? "DRF LOCK ON" : "DRF LOCK OFF");
    }
    if ((pad->Buttons & PSP_CTRL_CIRCLE) && (pressed_now & PSP_CTRL_TRIANGLE)) {
        lights_on = !lights_on;
        trigger_toast(lights_on ? "LIGHTS ON" : "LIGHTS OFF");
    }
    if ((pad->Buttons & PSP_CTRL_LTRIGGER) && (pressed_now & PSP_CTRL_CROSS)) {
        tcs_on = !tcs_on;
        trigger_toast(tcs_on ? "TCS ON" : "TCS OFF");
    }
}

static void update_car(SceCtrlData *pad, float dt) {
    int l_combo_held = (pad->Buttons & PSP_CTRL_LTRIGGER) && (pad->Buttons & (PSP_CTRL_CROSS | PSP_CTRL_SQUARE));
    int accel = ((pad->Buttons & PSP_CTRL_CROSS) != 0) && !l_combo_held;
    int brake = (pad->Buttons & PSP_CTRL_SQUARE) != 0;
    int drift_btn = ((pad->Buttons & PSP_CTRL_LTRIGGER) != 0) && !(pad->Buttons & (PSP_CTRL_CROSS | PSP_CTRL_SQUARE));
    int turbo_btn = ((pad->Buttons & PSP_CTRL_RTRIGGER) != 0) && !(pad->Buttons & PSP_CTRL_TRIANGLE);

    float steer = 0.0f;
    float ana_x = ((float)pad->Lx - 128.0f) / 128.0f;
    if (fabsf(ana_x) > 0.14f) steer = -ana_x;

    if (pad->Buttons & PSP_CTRL_LEFT)  steer += 1.0f;
    if (pad->Buttons & PSP_CTRL_RIGHT) steer -= 1.0f;
    if (steer > 1.0f) steer = 1.0f;
    if (steer < -1.0f) steer = -1.0f;

    float max_speed = 24.0f + engine_lvl * 2.4f + car_profiles[car_model].top_speed_bonus;
    float accel_force = 13.5f + engine_lvl * 1.6f + car_model * 0.7f;
    float brake_force = 24.0f + brake_lvl * 3.5f;

    int boosting = 0;
    if (turbo_btn && player.boost_fuel > 2.0f && player.speed > 3.0f) {
        boosting = 1;
        max_speed += 7.5f + turbo_lvl * 1.3f;
        accel_force += 8.0f + turbo_lvl * 1.3f;
        player.boost_fuel -= (21.0f - turbo_lvl * 1.8f) * dt;
        if (player.boost_fuel < 0.0f) player.boost_fuel = 0.0f;
        player.boost_psi = fminf(player.boost_psi + 2.8f * dt, 1.4f + turbo_lvl * 0.25f);
    } else {
        player.boost_fuel += (12.5f + turbo_lvl * 1.5f) * dt;
        if (player.boost_fuel > 100.0f) player.boost_fuel = 100.0f;
        if (player.boost_psi > 0.65f) g_bov_decay = 0.85f;
        player.boost_psi = fmaxf(player.boost_psi - 2.4f * dt, 0.0f);
    }

    if (accel) {
        player.speed += accel_force * dt;
    } else if (brake) {
        if (player.speed > 0.6f) {
            player.speed -= brake_force * dt;
        } else {
            player.speed -= 9.0f * dt;
            if (player.speed < -7.5f) player.speed = -7.5f;
        }
    } else {
        player.speed *= powf(0.62f, dt);
        if (fabsf(player.speed) < 0.1f) player.speed = 0.0f;
    }
    if (player.speed > max_speed) player.speed = max_speed;

    int drifting_now = drift_btn || drift_lock;
    float grip_factor = 1.0f + tire_lvl * 0.06f;
    float turn_rate = drifting_now ? (2.10f * (car_model == 1 ? 1.12f : 1.0f))
                                   : (tcs_on ? (1.60f * grip_factor) : 1.90f);
    float speed_factor = fminf(fabsf(player.speed) / 8.0f, 1.0f);
    float dir_sign = (player.speed >= -0.2f) ? 1.0f : -1.0f;

    player.heading += steer * turn_rate * speed_factor * dir_sign * dt;

    float target_lat = 0.0f;
    float target_drift = 0.0f;
    if (fabsf(player.speed) > 6.0f && fabsf(steer) > 0.18f) {
        if (drifting_now) {
            target_drift = steer * 0.28f;
            target_lat = steer * 4.2f;
            player.speed *= powf(0.93f, dt);
            player.score += (int)(22.0f * dt);
            player.coins += (int)(2.0f * dt);
        } else if (!tcs_on) {
            target_drift = steer * 0.12f;
            target_lat = steer * 1.8f;
        }
    }
    player.lat_vel += (target_lat - player.lat_vel) * fminf(6.5f * dt, 1.0f);
    player.drift_angle += (target_drift - player.drift_angle) * fminf(9.0f * dt, 1.0f);

    float fx = sinf(player.heading);
    float fz = cosf(player.heading);
    float rx = cosf(player.heading);
    float rz = -sinf(player.heading);

    float next_x = player.x + (fx * player.speed + rx * player.lat_vel) * dt;
    float next_z = player.z + (fz * player.speed + rz * player.lat_vel) * dt;

    if (mode == MODE_OPEN_ROAM) {
        float blocks[4][2] = {{-56.0f, -56.0f}, {56.0f, -56.0f}, {-56.0f, 56.0f}, {56.0f, 56.0f}};
        for (int b = 0; b < 4; b++) {
            float dx = next_x - blocks[b][0];
            float dz = next_z - blocks[b][1];
            if (fabsf(dx) < 14.0f && fabsf(dz) < 14.0f) {
                if (fabsf(dx) > fabsf(dz)) next_x = blocks[b][0] + (dx >= 0 ? 14.0f : -14.0f);
                else next_z = blocks[b][1] + (dz >= 0 ? 14.0f : -14.0f);
                player.speed *= 0.6f;
            }
        }
        if (next_x < -210.0f) next_x = -210.0f;
        if (next_x >  210.0f) next_x =  210.0f;
        if (next_z < -210.0f) next_z = -210.0f;
        if (next_z >  210.0f) next_z =  210.0f;
    } else {
        if (next_x < -8.2f) { next_x = -8.2f; player.lat_vel = 1.6f; player.speed *= 0.90f; }
        if (next_x >  3.2f) { next_x =  3.2f; player.lat_vel = -1.6f; player.speed *= 0.90f; }
        player.score += (int)(player.speed * 1.1f * dt);
        if (mode == MODE_RACE) {
            player.progress = next_z / 950.0f;
            if (player.progress >= 1.0f) {
                player.progress = 1.0f;
                player.coins += 200;
                state = STATE_GAMEOVER;
            }
        }
    }

    player.x = next_x;
    player.z = next_z;

    float abs_spd = fabsf(player.speed);
    if (player.speed < -0.5f) {
        player.gear = -1;
        player.rpm = 1600.0f + (abs_spd / 7.5f) * 3000.0f;
    } else {
        player.gear = 1 + (int)(abs_spd / 6.5f);
        if (player.gear > 6) player.gear = 6;
        float ratio = fmodf(abs_spd, 6.5f) / 6.5f;
        if (accel || boosting) ratio = fminf(ratio + 0.22f, 1.0f);
        player.rpm = 1050.0f + ratio * 5200.0f;
    }

    float base_f = car_profiles[car_model].base_freq;
    g_engine_freq = base_f + (player.rpm / 6500.0f) * 105.0f + (player.gear * 4.5f);
    g_engine_amp = (accel || boosting) ? 0.15f : (abs_spd > 1.0f ? 0.10f : 0.06f);
    float target_spool = boosting ? 1.0f : ((accel && player.rpm > 3600.0f) ? 0.45f : 0.0f);
    g_turbo_spool += (target_spool - g_turbo_spool) * fminf(5.0f * dt, 1.0f);
    g_bov_decay = fmaxf(g_bov_decay - 2.6f * dt, 0.0f);
    g_drift_amount = fminf(fabsf(player.drift_angle) * 1.8f, 1.0f);

    if (mode != MODE_OPEN_ROAM) {
        float fwd_lanes[3] = {-5.4f, -2.5f, 0.4f};
        float ret_lanes[3] = {11.6f, 14.5f, 17.4f};
        for (int i = 0; i < 12; i++) {
            if (!traffic[i].active) continue;
            traffic[i].z += traffic[i].speed * dt;
            if (traffic[i].dir == 1 && traffic[i].z < player.z - 45.0f) {
                traffic[i].z = player.z + 150.0f + (fast_rand() % 70);
                int new_lane = fast_rand() % 3;
                traffic[i].lane = new_lane;
                traffic[i].x = fwd_lanes[new_lane];
                player.score += 40;
                player.coins += 10;
            } else if (traffic[i].dir == -1 && traffic[i].z < player.z - 65.0f) {
                traffic[i].z = player.z + 185.0f + (fast_rand() % 80);
                int new_lane = fast_rand() % 3;
                traffic[i].lane = new_lane;
                traffic[i].x = ret_lanes[new_lane];
            }
            if (traffic[i].dir == 1) {
                float dx = player.x - traffic[i].x;
                float dz = player.z - traffic[i].z;
                if (fabsf(dx) < 1.85f && fabsf(dz) < 3.6f) {
                    player.speed *= 0.65f;
                    player.x += (dx >= 0 ? 0.7f : -0.7f);
                    g_drift_amount = 0.6f;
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

static void draw_mountains_ring(float cx, float cz, int night) {
    unsigned int mcol1 = night ? 0xFF3A2D24 : 0xFF5A6E5B;
    unsigned int mcol2 = night ? 0xFF2A201A : 0xFF435645;
    for (int i = -5; i <= 5; i++) {
        float x = cx + i * 38.0f;
        float h = 15.0f + ((abs(i * 7) % 5) * 4.0f);
        draw_cone_y(x, 0.0f, cz + 190.0f, 26.0f, h, 6, (i % 2 == 0) ? mcol1 : mcol2);
    }
}

static void render_world_3d(SceCtrlData *pad, int mode_bg) {
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuDepthFunc(GU_LEQUAL);
    sceGuDepthMask(GU_FALSE);

    int in_tunnel = (!mode_bg && mode != MODE_OPEN_ROAM) && (fmodf(fabsf(player.z), 620.0f) > 550.0f);
    int night = (road_theme == 2) || in_tunnel;
    sceGuClearColor(get_sky_color(in_tunnel));
    sceGuClearDepth(0xFFFF);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    float fov = 60.0f + fminf(fabsf(player.speed) * 0.14f, 8.0f);
    sceGumPerspective(fov, (float)SCR_WIDTH / (float)SCR_HEIGHT, 0.5f, 280.0f);

    sceGumMatrixMode(GU_VIEW);
    sceGumLoadIdentity();

    float sens_scale = 0.7f + cam_sens * 0.14f;
    float cam_x, cam_y, cam_z, look_x, look_y, look_z;

    if (mode_bg == 1) {
        cam_x = 1.6f + sinf(menu_cam_t * 0.35f) * 0.6f;
        cam_y = 4.0f;
        cam_z = menu_cam_t * 10.0f - 8.5f;
        look_x = -2.5f;
        look_y = 1.1f;
        look_z = menu_cam_t * 10.0f + 5.0f;
    } else if (mode_bg == 2) {
        cam_x = cosf(garage_yaw) * 8.4f;
        cam_y = 3.8f;
        cam_z = sinf(garage_yaw) * 8.4f;
        look_x = 0.0f;
        look_y = 1.0f;
        look_z = 0.0f;
    } else if (cam_mode == 2) {
        cam_x = player.x + sinf(player.heading) * 0.25f;
        cam_y = player.y + 1.65f;
        cam_z = player.z + cosf(player.heading) * 0.25f;
        look_x = cam_x + sinf(player.heading) * 18.0f;
        look_y = cam_y - 0.1f;
        look_z = cam_z + cosf(player.heading) * 18.0f;
    } else {
        float dist = (cam_mode == 1) ? 11.4f : 8.2f;
        float height = (cam_mode == 1) ? 5.0f : 3.6f;
        float cam_yaw = player.heading + player.drift_angle * 0.15f * sens_scale;
        cam_x = player.x - sinf(cam_yaw) * dist;
        cam_y = player.y + height;
        cam_z = player.z - cosf(cam_yaw) * dist;
        look_x = player.x + sinf(player.heading) * 14.0f;
        look_y = player.y + 1.0f;
        look_z = player.z + cosf(player.heading) * 14.0f;
    }

    ScePspFVector3 eye = {cam_x, cam_y, cam_z};
    ScePspFVector3 center = {look_x, look_y, look_z};
    ScePspFVector3 up = {0.0f, 1.0f, 0.0f};
    sceGumLookAt(&eye, &center, &up);

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();

    if (mode_bg == 2) {
        draw_ground_tile_3d(0.0f, 0.0f, 0.0f, 120.0f, 0xFF282D37);
        draw_car_3d(0.0f, 0.0f, 0.0f, 0.45f, paint_colors[paint_idx], 0, 1, car_model);
        return;
    }

    float ref_z = (mode_bg == 1) ? (menu_cam_t * 10.0f) : player.z;
    if (mode_bg == 0 && mode == MODE_OPEN_ROAM) {
        // بلاطات أرضية ثابتة في العالم (لا تتحرك مع السيارة لتجنب اختفاء الأرض)
        unsigned int ground_col = night ? 0xFF1F3824 : 0xFF2E5C34;
        for (int gx = -2; gx <= 2; gx++) {
            for (int gz = -2; gz <= 2; gz++) {
                draw_ground_tile_3d(gx * 110.0f, 0.0f, gz * 110.0f, 112.0f, ground_col);
            }
        }

        // شبكة شوارع + أرصفة + تقاطعات
        draw_box_3d(0.0f, 0.04f, 0.0f, 26.0f, 0.08f, 460.0f, 0xFF2A2D32);
        draw_box_3d(0.0f, 0.04f, 0.0f, 460.0f, 0.08f, 26.0f, 0xFF2A2D32);
        draw_box_3d(0.0f, 0.04f, 112.0f, 460.0f, 0.08f, 22.0f, 0xFF2A2D32);
        draw_box_3d(0.0f, 0.04f,-112.0f, 460.0f, 0.08f, 22.0f, 0xFF2A2D32);
        draw_box_3d(112.0f, 0.04f, 0.0f, 22.0f, 0.08f, 460.0f, 0xFF2A2D32);
        draw_box_3d(-112.0f, 0.04f, 0.0f, 22.0f, 0.08f, 460.0f, 0xFF2A2D32);

        for (int s = -9; s <= 9; s++) {
            draw_box_3d(0.0f, 0.10f, s * 22.0f, 0.28f, 0.04f, 10.0f, 0xFFE8C85A);
            draw_box_3d(s * 22.0f, 0.10f, 0.0f, 10.0f, 0.04f, 0.28f, 0xFFE8C85A);
        }

        float blocks[4][2] = {{-56.0f, -56.0f}, {56.0f, -56.0f}, {-56.0f, 56.0f}, {56.0f, 56.0f}};
        unsigned int bcol[4] = {0xFF4F5D6B, 0xFF5D4E40, 0xFF3E5A4E, 0xFF4E4E69};
        for (int b = 0; b < 4; b++) {
            draw_box_3d(blocks[b][0], 0.14f, blocks[b][1], 25.6f, 0.24f, 25.6f, 0xFF7B848E);
            draw_box_3d(blocks[b][0], 5.5f, blocks[b][1], 23.6f, 10.8f, 23.6f, bcol[b]);
            draw_box_3d(blocks[b][0], 11.2f, blocks[b][1], 24.4f, 0.6f, 24.4f, 0xFF2C313A);
        }
        for (int t = -6; t <= 6; t++) {
            if (t == 0) continue;
            draw_tree_3d(t * 22.0f, 16.0f, 1.1f);
            draw_tree_3d(t * 22.0f, -16.0f, 1.15f);
            if (t % 2 == 0) draw_lamp_3d(t * 22.0f, 14.0f, night);
        }
        draw_mountains_ring(player.x, player.z, night);
    } else {
        float base_z = floorf(ref_z / 24.0f) * 24.0f;
        unsigned int grass_col = in_tunnel ? 0xFF1A1D22 : (night ? 0xFF1F3B24 : 0xFF2E6434);
        for (int seg = -10; seg < 14; seg++) {
            float sz = base_z + seg * 24.0f;
            draw_ground_tile_3d(0.0f, 0.0f, sz, 220.0f, grass_col);

            draw_box_3d(-2.5f, 0.06f, sz, 12.6f, 0.12f, 24.0f, in_tunnel ? 0xFF202226 : 0xFF2B2E33);
            draw_box_3d(-4.5f, 0.14f, sz, 0.16f, 0.03f, 8.0f, 0xFFF4F4F4);
            draw_box_3d(-0.5f, 0.14f, sz, 0.16f, 0.03f, 8.0f, 0xFFF4F4F4);

            draw_box_3d( 6.1f, 0.18f, sz, 3.8f, 0.36f, 24.0f, 0xFF367C3E);
            if (seg % 2 == 0) draw_lamp_3d(6.1f, sz, night);

            draw_box_3d(14.5f, 0.06f, sz, 12.6f, 0.12f, 24.0f, in_tunnel ? 0xFF202226 : 0xFF2B2E33);
            draw_box_3d(12.5f, 0.14f, sz, 0.16f, 0.03f, 8.0f, 0xFFE8C85A);
            draw_box_3d(16.5f, 0.14f, sz, 0.16f, 0.03f, 8.0f, 0xFFE8C85A);

            if (!in_tunnel) {
                draw_tree_3d(-11.2f, sz + 5.0f, 1.05f);
                draw_tree_3d( 6.1f,  sz - 6.0f, 0.85f);
                draw_tree_3d(22.5f, sz + 4.0f, 1.15f);
            } else if (mode_bg == 0) {
                draw_box_3d(-9.0f, 3.0f, sz, 0.5f, 6.0f, 24.0f, 0xFF33AACC);
                draw_box_3d(21.0f, 3.0f, sz, 0.5f, 6.0f, 24.0f, 0xFF33AACC);
                draw_box_3d( 6.0f, 6.0f, sz, 30.5f, 0.5f, 24.0f, 0xFF2A3038);
            }
        }
        draw_mountains_ring(0.0f, ref_z, night);

        if (mode_bg == 0) {
            for (int i = 0; i < 12; i++) {
                if (traffic[i].active && fabsf(traffic[i].z - player.z) < 220.0f) {
                    float yaw = (traffic[i].dir == -1) ? PI : 0.0f;
                    draw_car_3d(traffic[i].x, 0.0f, traffic[i].z, yaw, traffic[i].color, 0, 0, traffic[i].style);
                }
            }
        }
    }

    if (mode_bg == 0) {
        int braking = (pad->Buttons & PSP_CTRL_SQUARE) != 0;
        draw_car_3d(player.x, player.y, player.z, player.heading + player.drift_angle, paint_colors[paint_idx], braking, 1, car_model);
    } else {
        draw_car_3d(-2.5f, 0.0f, ref_z + 2.0f, 0.0f, paint_colors[paint_idx], 0, 1, car_model);
    }
}

static void render_hud_2d(void) {
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);

    draw_rect_2d(8, 8, 174, 22, 0xAA10141C);
    draw_rect_2d(8, 8, 4, 22, 0xFF00EEFF);
    char buf[64];
    snprintf(buf, sizeof(buf), "PTS:%d  C:%d", player.score, player.coins);
    draw_text_2d(18, 14, 1.45f, 0xFFFFFFFF, buf);

    int kmh = (int)(fabsf(player.speed) * 4.0f);
    float ratio = fminf(fabsf(player.speed) / 42.0f, 1.0f);
    draw_circular_speedo(436, 48, 28, ratio, kmh, player.gear);

    float boost_w = (player.boost_fuel / 100.0f) * 90.0f;
    draw_rect_2d(391, 84, 90, 5, 0x88222222);
    draw_rect_2d(391, 84, boost_w, 5, 0xFF00EEFF);

    if (combo_toast_timer > 0.0f) {
        draw_rect_2d(182, 12, 116, 18, 0xCC00AAFF);
        draw_text_2d(190, 17, 1.25f, 0xFFFFFFFF, combo_toast_text);
    }

    int drifting_active = drift_lock || (fabsf(player.drift_angle) > 0.10f);
    draw_rect_2d(10, 214, 40, 16, drifting_active ? 0xFF00EEFF : 0x883A404A);
    draw_text_2d(15, 219, 1.2f, drifting_active ? 0xFF000000 : 0xFFFFFFFF, "DRF");

    draw_rect_2d(54, 214, 40, 16, (cam_mode == 2) ? 0xFFFFAA22 : 0x883A404A);
    draw_text_2d(59, 219, 1.2f, 0xFFFFFFFF, "CAM");

    draw_rect_2d(98, 214, 40, 16, tcs_on ? 0xFF33CC66 : 0x883A404A);
    draw_text_2d(103, 219, 1.2f, 0xFFFFFFFF, "TCS");

    draw_rect_2d(142, 214, 40, 16, lights_on ? 0xFF99E8FF : 0x883A404A);
    draw_text_2d(147, 219, 1.2f, lights_on ? 0xFF000000 : 0xFFFFFFFF, "LGT");

    if (show_minimap && mode == MODE_RACE) {
        draw_rect_2d(436, 112, 34, 96, 0xAA0D1118);
        draw_rect_2d(451, 120, 4, 80, 0x77FFFFFF);
        float py = 192.0f - (player.progress * 70.0f);
        draw_rect_2d(445, py, 16, 6, 0xFF00EEFF);
    }

    draw_rect_2d(8, 240, 268, 18, 0xB80E1117);
    draw_text_2d(13, 245, 1.05f, 0xFFFFFFFF, "L+X:TCS R+^:CAM L+[]:DRF O+^:LGT");

    sceGuDepthMask(GU_FALSE);
    sceGuEnable(GU_DEPTH_TEST);
}

static void render_menu(SceCtrlData *pad) {
    render_world_3d(pad, 1);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);

    draw_rect_2d(12, 28, 166, 156, 0xCC10141C);
    draw_rect_2d(12, 28, 3, 156, 0xFF00EEFF);
    draw_text_2d(21, 34, 1.45f, 0xFF00EEFF, "APEX DRIFT");

    const char *items[5] = {"1. HIGHWAY", "2. RACE", "3. CITY MAP", "4. GARAGE", "5. SETTINGS"};
    for (int i = 0; i < 5; i++) {
        float y = 56.0f + i * 24.0f;
        if (menu_sel == i) draw_rect_2d(18, y - 3, 154, 19, 0xCC00AAFF);
        draw_text_2d(23, y + 2, 1.28f, 0xFFFFFFFF, items[i]);
    }

    const char *themes[3] = {"DAY", "SUNSET", "NIGHT"};
    char info[64];
    snprintf(info, sizeof(info), "%s  C:%d", themes[road_theme], player.coins);
    draw_rect_2d(366, 12, 104, 22, 0xB810141C);
    draw_text_2d(374, 18, 1.35f, 0xFF00EEFF, info);

    sceGuDepthMask(GU_FALSE);
    sceGuEnable(GU_DEPTH_TEST);
}

static void render_garage(SceCtrlData *pad) {
    render_world_3d(pad, 2);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);

    draw_rect_2d(8, 12, 208, 218, 0xB810141C);
    draw_text_2d(16, 18, 1.65f, 0xFF00EEFF, "GARAGE");

    const char *heights[3] = {"LOW", "MID", "HIGH"};
    char line[48];

    for (int i = 0; i < 8; i++) {
        float y = 40.0f + i * 23.0f;
        if (garage_sel == i) draw_rect_2d(12, y - 2, 200, 19, 0xCC00AAFF);

        if (i == 0) {
            if (car_owned[car_model]) snprintf(line, sizeof(line), "%s [OK]", car_profiles[car_model].name);
            else snprintf(line, sizeof(line), "BUY %s %d", car_profiles[car_model].name, car_profiles[car_model].price);
            draw_text_2d(16, y + 2, 1.25f, 0xFFFFFFFF, line);
        }
        if (i == 1) { draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, "COL:"); draw_rect_2d(60, y, 24, 12, paint_colors[paint_idx]); }
        if (i == 2) { snprintf(line, sizeof(line), "WING: %s", spoiler_on ? "ON" : "OFF"); draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, line); }
        if (i == 3) { snprintf(line, sizeof(line), "RIDE: %s", heights[ride_height + 1]); draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, line); }
        if (i == 4) { draw_text_2d(16, y + 2, 1.25f, 0xFFFFFFFF, "ENG"); draw_bar_2d(60, y + 3, engine_lvl, 5, 0xFF00EEFF); }
        if (i == 5) { draw_text_2d(16, y + 2, 1.25f, 0xFFFFFFFF, "TRB"); draw_bar_2d(60, y + 3, turbo_lvl,  5, 0xFFFFAA22); }
        if (i == 6) { draw_text_2d(16, y + 2, 1.25f, 0xFFFFFFFF, "BRK"); draw_bar_2d(60, y + 3, brake_lvl,  5, 0xFF44DD66); }
        if (i == 7) { draw_text_2d(16, y + 2, 1.25f, 0xFFFFFFFF, "TIR"); draw_bar_2d(60, y + 3, tire_lvl,   5, 0xFF3388FF); }
    }

    snprintf(line, sizeof(line), "C:%d  X:BUY/SET  O:BACK  L/R:ROTATE", player.coins);
    draw_rect_2d(8, 238, 464, 24, 0xB810141C);
    draw_text_2d(16, 245, 1.45f, 0xFF00EEFF, line);
    sceGuDepthMask(GU_FALSE);
    sceGuEnable(GU_DEPTH_TEST);
}

static void render_settings(SceCtrlData *pad) {
    render_world_3d(pad, 1);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);

    draw_rect_2d(10, 18, 266, 212, 0xC810141C);
    draw_text_2d(20, 26, 1.75f, 0xFF00EEFF, "SETTINGS");

    const char *themes[3] = {"DAY", "SUNSET", "MOUNTAIN"};
    char line[36];

    for (int i = 0; i < 6; i++) {
        float y = 55.0f + i * 27.0f;
        if (settings_sel == i) draw_rect_2d(16, y - 3, 254, 21, 0xCC00AAFF);

        if (i == 0) { snprintf(line, sizeof(line), "LIGHTS: %s", lights_on ? "ON" : "OFF"); draw_text_2d(22, y + 3, 1.45f, 0xFFFFFFFF, line); }
        if (i == 1) { draw_text_2d(22, y + 3, 1.4f, 0xFFFFFFFF, "SOUND"); draw_bar_2d(92, y + 4, audio_vol, 5, 0xFF00EEFF); }
        if (i == 2) { draw_text_2d(22, y + 3, 1.4f, 0xFFFFFFFF, "CAM");   draw_bar_2d(92, y + 4, cam_sens, 5, 0xFFFFAA22); }
        if (i == 3) { draw_text_2d(22, y + 3, 1.4f, 0xFFFFFFFF, "TRF");   draw_bar_2d(92, y + 4, traffic_density, 3, 0xFF44DD66); }
        if (i == 4) { snprintf(line, sizeof(line), "MAP: %s", themes[road_theme]); draw_text_2d(22, y + 3, 1.45f, 0xFFFFFFFF, line); }
        if (i == 5) { snprintf(line, sizeof(line), "RADAR: %s", show_minimap ? "ON" : "OFF"); draw_text_2d(22, y + 3, 1.45f, 0xFFFFFFFF, line); }
    }

    draw_rect_2d(10, 238, 266, 22, 0xB810141C);
    draw_text_2d(18, 244, 1.45f, 0xFF00EEFF, "X:CHANGE   O:BACK");
    sceGuDepthMask(GU_FALSE);
    sceGuEnable(GU_DEPTH_TEST);
}

static void init_gu(void) {
    sceGuInit();
    sceGuStart(GU_DIRECT, dlist);
    sceGuDrawBuffer(GU_PSM_8888, fbp0, BUF_WIDTH);
    sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, fbp1, BUF_WIDTH);
    sceGuDepthBuffer(zbp, BUF_WIDTH);
    sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
    sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
    sceGuDepthRange(0x1000, 0xF000);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_LEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_FALSE);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

int main(void) {
    init_gu();
    pspAudioInit();
    pspAudioSetChannelCallback(0, audio_callback, NULL);

    player.coins = 500;
    player.x = -2.5f;

    SceCtrlData pad, prev;
    memset(&prev, 0, sizeof(prev));
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    unsigned int last_tick = sceKernelGetSystemTimeLow();

    while (1) {
        unsigned int now_tick = sceKernelGetSystemTimeLow();
        float dt = (float)(now_tick - last_tick) / 1000000.0f;
        last_tick = now_tick;
        if (dt > 0.05f) dt = 0.05f;
        if (dt <= 0.0001f) dt = 0.016f;
        if (combo_toast_timer > 0.0f) combo_toast_timer -= dt;

        sceCtrlReadBufferPositive(&pad, 1);
        unsigned int pressed = pad.Buttons & ~prev.Buttons;

        sceGuStart(GU_DIRECT, dlist);

        if (state == STATE_MENU) {
            menu_cam_t += dt;
            g_engine_freq = car_profiles[car_model].base_freq + 6.0f;
            g_engine_amp = 0.06f;
            g_turbo_spool = 0.0f;
            g_drift_amount = 0.0f;

            if (pressed & PSP_CTRL_UP)   menu_sel = (menu_sel + 4) % 5;
            if (pressed & PSP_CTRL_DOWN) menu_sel = (menu_sel + 1) % 5;
            if (pressed & PSP_CTRL_CROSS) {
                if (menu_sel == 0) { reset_player(MODE_TRAFFIC);   state = STATE_PLAYING; }
                if (menu_sel == 1) { reset_player(MODE_RACE);      state = STATE_PLAYING; }
                if (menu_sel == 2) { reset_player(MODE_OPEN_ROAM); state = STATE_PLAYING; }
                if (menu_sel == 3) { state = STATE_GARAGE; }
                if (menu_sel == 4) { state = STATE_SETTINGS; }
            }
            render_menu(&pad);
        } else if (state == STATE_GARAGE) {
            if (pad.Buttons & PSP_CTRL_LTRIGGER) garage_yaw -= 1.8f * dt;
            if (pad.Buttons & PSP_CTRL_RTRIGGER) garage_yaw += 1.8f * dt;
            if (pressed & PSP_CTRL_UP)   garage_sel = (garage_sel + 7) % 8;
            if (pressed & PSP_CTRL_DOWN) garage_sel = (garage_sel + 1) % 8;
            if (pressed & PSP_CTRL_CROSS) {
                if (garage_sel == 0) {
                    int next = (car_model + 1) % 4;
                    if (car_owned[next]) car_model = next;
                    else if (player.coins >= car_profiles[next].price) {
                        player.coins -= car_profiles[next].price;
                        car_owned[next] = 1;
                        car_model = next;
                    } else car_model = next;
                }
                if (garage_sel == 1) paint_idx = (paint_idx + 1) % 6;
                if (garage_sel == 2) spoiler_on = !spoiler_on;
                if (garage_sel == 3) ride_height = (ride_height >= 1) ? -1 : (ride_height + 1);
                if (garage_sel == 4 && engine_lvl < 5 && player.coins >= 100) { player.coins -= 100; engine_lvl++; }
                if (garage_sel == 5 && turbo_lvl  < 5 && player.coins >= 100) { player.coins -= 100; turbo_lvl++; }
                if (garage_sel == 6 && brake_lvl  < 5 && player.coins >= 100) { player.coins -= 100; brake_lvl++; }
                if (garage_sel == 7 && tire_lvl   < 5 && player.coins >= 100) { player.coins -= 100; tire_lvl++; }
            }
            if (pressed & PSP_CTRL_CIRCLE) state = STATE_MENU;
            render_garage(&pad);
        } else if (state == STATE_SETTINGS) {
            menu_cam_t += dt;
            if (pressed & PSP_CTRL_UP)   settings_sel = (settings_sel + 5) % 6;
            if (pressed & PSP_CTRL_DOWN) settings_sel = (settings_sel + 1) % 6;
            if (pressed & PSP_CTRL_CROSS) {
                if (settings_sel == 0) lights_on = !lights_on;
                if (settings_sel == 1) audio_vol = (audio_vol + 1) % 6;
                if (settings_sel == 2) cam_sens = (cam_sens % 5) + 1;
                if (settings_sel == 3) traffic_density = (traffic_density % 3) + 1;
                if (settings_sel == 4) road_theme = (road_theme + 1) % 3;
                if (settings_sel == 5) show_minimap = !show_minimap;
            }
            if (pressed & PSP_CTRL_CIRCLE) state = STATE_MENU;
            render_settings(&pad);
        } else if (state == STATE_PLAYING) {
            handle_combos(&pad, &prev);
            update_car(&pad, dt);
            render_world_3d(&pad, 0);
            render_hud_2d();
            if (pressed & PSP_CTRL_START) { pause_sel = 0; state = STATE_PAUSED; }
        } else if (state == STATE_PAUSED) {
            g_engine_amp = 0.04f;
            g_turbo_spool = 0.0f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad, 0);
            render_hud_2d();
            sceGuDisable(GU_DEPTH_TEST);
            sceGuDepthMask(GU_TRUE);

            draw_rect_2d(128, 56, 224, 158, 0xE610141C);
            draw_rect_2d(128, 56, 4, 158, 0xFF00EEFF);
            draw_text_2d(176, 66, 1.8f, 0xFF00EEFF, "PAUSED");

            const char *p_items[4] = {"RESUME", "GARAGE", "SETTINGS", "MAIN MENU"};
            for (int i = 0; i < 4; i++) {
                float y = 96.0f + i * 27.0f;
                if (pause_sel == i) draw_rect_2d(140, y - 3, 200, 22, 0xCC00AAFF);
                draw_text_2d(150, y + 2, 1.5f, 0xFFFFFFFF, p_items[i]);
            }

            sceGuDepthMask(GU_FALSE);
            sceGuEnable(GU_DEPTH_TEST);

            if (pressed & PSP_CTRL_UP)   pause_sel = (pause_sel + 3) % 4;
            if (pressed & PSP_CTRL_DOWN) pause_sel = (pause_sel + 1) % 4;
            if (pressed & PSP_CTRL_CROSS) {
                if (pause_sel == 0) state = STATE_PLAYING;
                if (pause_sel == 1) state = STATE_GARAGE;
                if (pause_sel == 2) state = STATE_SETTINGS;
                if (pause_sel == 3) state = STATE_MENU;
            }
            if (pressed & PSP_CTRL_START) state = STATE_PLAYING;
        } else if (state == STATE_GAMEOVER) {
            g_engine_amp = 0.04f;
            g_turbo_spool = 0.0f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad, 0);
            sceGuDisable(GU_DEPTH_TEST);
            sceGuDepthMask(GU_TRUE);
            draw_rect_2d(75, 76, 330, 120, 0xE610141C);
            draw_text_2d(128, 94, 2.0f, 0xFF00EEFF, "STAGE COMPLETE");
            char out[64];
            snprintf(out, sizeof(out), "PTS:%d  C:%d", player.score, player.coins);
            draw_text_2d(126, 128, 1.85f, 0xFFFFFFFF, out);
            draw_text_2d(134, 162, 1.65f, 0xFF00EEFF, "PRESS X FOR MENU");
            sceGuDepthMask(GU_FALSE);
            sceGuEnable(GU_DEPTH_TEST);
            if (pressed & PSP_CTRL_CROSS) state = STATE_MENU;
        }

        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();

        prev = pad;
    }

    return 0;
}
