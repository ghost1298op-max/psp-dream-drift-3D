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
    float x, y, z;
    float vx, vz;
    float lat_vel;
    float speed;
    float heading;
    float drift_angle;
    float rpm;
    int gear;
    float boost_fuel;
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
    int dir; // 1: forward, -1: return road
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

static GameState state = STATE_MENU;
static GameMode mode = MODE_TRAFFIC;
static int menu_sel = 0;
static int garage_sel = 0;
static int settings_sel = 0;

// 4 سيارات (قابلة للتوسع مستقبلاً إلى 20+ سيارة عبر ملفات/جداول)
static int car_owned[4] = {1, 0, 0, 0};
static const int car_price[4] = {0, 300, 600, 900};
static int car_model = 0;      // 0: STREET, 1: DRIFT, 2: TURBO, 3: MUSCLE
static int paint_idx = 0;
static int spoiler_on = 1;
static int ride_height = 0;    // -1: LOW, 0: MID, 1: HIGH
static int engine_lvl = 1;     // 1..5
static int turbo_lvl  = 1;     // 1..5
static int brake_lvl  = 1;     // 1..5
static int tire_lvl   = 1;     // 1..5

static const unsigned int paint_colors[6] = {
    0xFF3A414E, // رمادي معدني
    0xFF2230E8, // أحمر
    0xFFE89E1E, // أزرق
    0xFF32BC68, // أخضر
    0xFF00D6FF, // أصفر ذهبي
    0xFFF2F5F8  // أبيض
};

// الإعدادات
static int lang_ar = 0;        // 0: EN, 1: AR (تعريب واضح بدون مربعات)
static int audio_vol = 2;      // 0..5
static int cam_sens = 3;       // 1..5
static int traffic_density = 2;// 1..3
static int road_theme = 0;     // 0: DAY, 1: SUNSET, 2: NIGHT
static int show_minimap = 1;

static Car player;
static TrafficCar traffic[18];

static int cam_mode = 0;       // 0: CHASE, 1: FAR, 2: HOOD
static int drift_lock = 0;     // 0: OFF, 1: ON
static int lights_on = 1;
static int tcs_on = 1;
static float menu_cam_t = 0.0f;
static float garage_yaw = 0.65f;

// صوت محرك أنعم وتيربو خفيف جداً
static volatile float g_engine_freq = 56.0f;
static volatile float g_engine_amp = 0.07f;
static volatile float g_turbo_whine = 0.0f;
static volatile float g_drift_amount = 0.0f;
static float g_phase_main = 0.0f;
static float g_phase_sub = 0.0f;
static float g_phase_turbo = 0.0f;
static unsigned int g_rng = 123456789u;

static unsigned int fast_rand(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}

static void audio_callback(void *buf, unsigned int reqn, void *pdata) {
    (void)pdata;
    short *out = (short *)buf;
    float sample_rate = 44100.0f;
    float vol_scale = ((float)audio_vol / 5.0f) * 0.50f;

    for (unsigned int i = 0; i < reqn; i++) {
        g_phase_main += g_engine_freq / sample_rate;
        if (g_phase_main >= 1.0f) g_phase_main -= 1.0f;

        g_phase_sub += (g_engine_freq * 0.5f) / sample_rate;
        if (g_phase_sub >= 1.0f) g_phase_sub -= 1.0f;

        float eng = sinf(g_phase_main * 2.0f * PI) * 0.58f +
                    sinf(g_phase_sub * 2.0f * PI) * 0.52f;

        g_phase_turbo += (360.0f + g_turbo_whine * 260.0f) / sample_rate;
        if (g_phase_turbo >= 1.0f) g_phase_turbo -= 1.0f;
        float turbo = sinf(g_phase_turbo * 2.0f * PI) * (g_turbo_whine * 0.015f);

        float noise = ((float)(fast_rand() & 0xFFFF) / 32768.0f) - 1.0f;
        float screech = noise * (g_drift_amount * 0.04f);

        float sample = (eng * g_engine_amp + turbo + screech) * vol_scale;
        if (sample > 0.70f) sample = 0.70f;
        if (sample < -0.70f) sample = -0.70f;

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
        case '/': { static const unsigned char g[7]={0x01,0x02,0x04,0x04,0x08,0x10,0x00}; return g[row]; }
        case '<': { static const unsigned char g[7]={0x02,0x04,0x08,0x10,0x08,0x04,0x02}; return g[row]; }
        case '>': { static const unsigned char g[7]={0x10,0x08,0x04,0x02,0x04,0x08,0x10}; return g[row]; }
        case '^': { static const unsigned char g[7]={0x04,0x0E,0x15,0x04,0x04,0x04,0x04}; return g[row]; }
        case '!': { static const unsigned char g[7]={0x04,0x04,0x04,0x04,0x15,0x0E,0x04}; return g[row]; }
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
    for (int i = 0; txt[i] != '\0'; i++) {
        char c = txt[i];
        for (int r = 0; r < 7; r++) {
            unsigned char bits = glyph_5x7(c, r);
            for (int col = 0; col < 5; col++) {
                if (bits & (1 << (4 - col))) {
                    draw_rect_2d(cx + col * scale, y + r * scale, scale, scale, color);
                }
            }
        }
        cx += 6.0f * scale;
    }
}

// رسم أيقونات أزرار بلايستيشن بوضوح (0: X, 1: O, 2: SQUARE, 3: TRIANGLE)
static void draw_btn_icon(float x, float y, int kind, unsigned int col) {
    if (kind == 0) { // X
        draw_text_2d(x, y, 1.5f, col, "X");
    } else if (kind == 1) { // O
        draw_text_2d(x, y, 1.5f, col, "O");
    } else if (kind == 2) { // Square []
        draw_rect_2d(x, y, 9, 2, col);
        draw_rect_2d(x, y + 7, 9, 2, col);
        draw_rect_2d(x, y, 2, 9, col);
        draw_rect_2d(x + 7, y, 2, 9, col);
    } else { // Triangle /\
        draw_rect_2d(x + 4, y, 2, 2, col);
        draw_rect_2d(x + 2, y + 2, 6, 2, col);
        draw_rect_2d(x, y + 5, 10, 2, col);
        draw_rect_2d(x + 1, y + 3, 2, 4, col);
        draw_rect_2d(x + 7, y + 3, 2, 4, col);
    }
}

static void draw_bar_2d(float x, float y, int level, int max_lvl, unsigned int fill_col) {
    float step = 11.0f;
    for (int i = 0; i < max_lvl; i++) {
        unsigned int col = (i < level) ? fill_col : 0x663A404A;
        draw_rect_2d(x + i * (step + 2.0f), y, step, 7.0f, col);
    }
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
    draw_cone_y(x, 1.4f * scale, z, 1.45f * scale, 1.8f * scale, 8, 0xFF2E8B3A);
    draw_cone_y(x, 2.4f * scale, z, 1.05f * scale, 1.5f * scale, 8, 0xFF3FB34D);
}

static void draw_car_3d(float x, float y, float z, float yaw, unsigned int body_col, int brake_lights, int is_player, int style) {
    float lift = is_player ? (ride_height * 0.10f) : 0.0f;
    float length_s = (style == 3) ? 4.50f : (style == 1 ? 4.15f : 4.30f);
    float width_s  = (style == 3) ? 2.08f : 1.96f;

    // ظل ملامس لسطح الطريق
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    draw_box_3d(x, 0.03f, z, width_s + 0.25f, 0.02f, length_s + 0.25f, 0x99090B0F);

    // رفع السيارة فوق سطح الطريق تماماً
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    ScePspFVector3 pos = {x, y + 0.52f + lift, z};
    ScePspFVector3 rot = {0.0f, -yaw, 0.0f};
    sceGumTranslate(&pos);
    sceGumRotateXYZ(&rot);

    // هيكل سفلي + غطاء محرك + شبك أمامي
    draw_box_3d(0.0f, 0.18f, 0.0f, width_s, 0.38f, length_s, body_col);
    draw_box_3d(0.0f, 0.36f, length_s * 0.25f, width_s * 0.90f, 0.16f, length_s * 0.40f, body_col);
    draw_box_3d(0.0f, 0.14f, length_s * 0.51f, width_s * 0.64f, 0.16f, 0.12f, 0xFF10141A);

    // قمرة قيادة وزجاج
    draw_box_3d(0.0f, 0.55f, -0.22f, width_s * 0.78f, 0.36f, length_s * 0.44f, 0xFF1C232D);

    // جناح خلفي
    if (!is_player || spoiler_on) {
        draw_box_3d(0.0f, 0.66f, -length_s * 0.46f, width_s * 1.02f, 0.08f, 0.30f, body_col);
        draw_box_3d(-width_s * 0.36f, 0.46f, -length_s * 0.46f, 0.09f, 0.28f, 0.18f, 0xFF14181E);
        draw_box_3d( width_s * 0.36f, 0.46f, -length_s * 0.46f, 0.09f, 0.28f, 0.18f, 0xFF14181E);
    }

    // 4 عجلات أسطوانية
    float wx = width_s * 0.52f;
    float wz = length_s * 0.31f;
    draw_cylinder_z(-wx, -0.10f,  wz, 0.38f, 0.28f, 10, 0xFF121418);
    draw_cylinder_z( wx, -0.10f,  wz, 0.38f, 0.28f, 10, 0xFF121418);
    draw_cylinder_z(-wx, -0.10f, -wz, 0.38f, 0.28f, 10, 0xFF121418);
    draw_cylinder_z( wx, -0.10f, -wz, 0.38f, 0.28f, 10, 0xFF121418);

    // أنوار خلفية
    unsigned int tail_col = brake_lights ? 0xFF2222FF : 0xFF000099;
    draw_box_3d(-width_s * 0.34f, 0.22f, -length_s * 0.51f, 0.46f, 0.14f, 0.10f, tail_col);
    draw_box_3d( width_s * 0.34f, 0.22f, -length_s * 0.51f, 0.46f, 0.14f, 0.10f, tail_col);

    // أنوار أمامية
    if (lights_on) {
        draw_box_3d(-width_s * 0.34f, 0.22f,  length_s * 0.51f, 0.44f, 0.13f, 0.10f, 0xFFE8FFFF);
        draw_box_3d( width_s * 0.34f, 0.22f,  length_s * 0.51f, 0.44f, 0.13f, 0.10f, 0xFFE8FFFF);
    }

    sceGumLoadIdentity();
}

static void init_traffic(void) {
    float fwd_lanes[3] = {-4.4f, -2.2f, 0.0f};
    float ret_lanes[3] = { 9.8f, 12.0f, 14.2f};
    int count = (traffic_density == 1) ? 8 : (traffic_density == 3 ? 18 : 13);
    unsigned int palette[5] = {
        0xFF3355FF, 0xFF33DD66, 0xFFEEAA22, 0xFFFF55AA, 0xFFDDDDDD
    };

    for (int i = 0; i < 18; i++) {
        int is_ret = (mode != MODE_OPEN_ROAM && (i % 4 == 3));
        int lane = i % 3;
        traffic[i].dir = is_ret ? -1 : 1;
        traffic[i].lane = lane;
        traffic[i].x = is_ret ? ret_lanes[lane] : fwd_lanes[lane];
        traffic[i].z = player.z + (is_ret ? 80.0f : 32.0f) + i * 22.0f;
        traffic[i].is_bot = (mode == MODE_RACE && !is_ret && i < 4) ? 1 : 0;
        traffic[i].speed = is_ret ? -18.0f : (traffic[i].is_bot ? (26.0f + i * 1.4f) : (12.0f + (i % 3) * 3.0f));
        traffic[i].active = (mode == MODE_OPEN_ROAM || i < count) ? 1 : 0;
        traffic[i].color = palette[i % 5];
        traffic[i].style = i % 4;
    }
}

static void reset_player(GameMode selected_mode) {
    int saved_coins = player.coins;
    mode = selected_mode;
    memset(&player, 0, sizeof(Car));
    player.x = -2.2f; // المسار الأوسط من 3 مسارات
    player.coins = saved_coins;
    player.gear = 1;
    player.rpm = 1000.0f;
    player.boost_fuel = 100.0f;
    init_traffic();
}

static void handle_combos(SceCtrlData *pad, SceCtrlData *prev) {
    unsigned int pressed_now = pad->Buttons & ~prev->Buttons;
    if ((pad->Buttons & PSP_CTRL_RIGHT) && (pressed_now & PSP_CTRL_TRIANGLE)) cam_mode = (cam_mode + 1) % 3;
    if ((pad->Buttons & PSP_CTRL_UP)    && (pressed_now & PSP_CTRL_SQUARE))   drift_lock = !drift_lock;
    if ((pad->Buttons & PSP_CTRL_DOWN)  && (pressed_now & PSP_CTRL_TRIANGLE)) lights_on = !lights_on;
    if ((pad->Buttons & PSP_CTRL_LEFT)  && (pressed_now & PSP_CTRL_CROSS))    tcs_on = !tcs_on;
}

static void update_car(SceCtrlData *pad, float dt) {
    int accel = (pad->Buttons & PSP_CTRL_CROSS) != 0;
    int brake = (pad->Buttons & PSP_CTRL_CIRCLE) != 0;
    int drift_btn = (pad->Buttons & PSP_CTRL_LTRIGGER) != 0;
    int turbo_btn = (pad->Buttons & PSP_CTRL_RTRIGGER) != 0;

    float steer = 0.0f;
    float ana_x = ((float)pad->Lx - 128.0f) / 128.0f;
    if (fabsf(ana_x) > 0.14f) steer = -ana_x;

    int combo_modifier = (pad->Buttons & (PSP_CTRL_TRIANGLE | PSP_CTRL_SQUARE)) != 0;
    if (!combo_modifier) {
        if (pad->Buttons & PSP_CTRL_LEFT)  steer += 1.0f;
        if (pad->Buttons & PSP_CTRL_RIGHT) steer -= 1.0f;
    }
    if (steer > 1.0f) steer = 1.0f;
    if (steer < -1.0f) steer = -1.0f;

    float max_speed = 42.0f + engine_lvl * 4.5f + car_model * 2.0f;
    float accel_force = 22.0f + engine_lvl * 2.8f + car_model * 1.2f;
    float brake_force = 35.0f + brake_lvl * 5.0f;

    int boosting = 0;
    if (turbo_btn && player.boost_fuel > 2.0f && player.speed > 4.0f) {
        boosting = 1;
        max_speed += 12.0f + turbo_lvl * 2.0f;
        accel_force += 12.0f + turbo_lvl * 2.0f;
        player.boost_fuel -= (26.0f - turbo_lvl * 2.2f) * dt;
        if (player.boost_fuel < 0.0f) player.boost_fuel = 0.0f;
    } else {
        player.boost_fuel += (12.0f + turbo_lvl * 1.5f) * dt;
        if (player.boost_fuel > 100.0f) player.boost_fuel = 100.0f;
    }

    if (accel) {
        player.speed += accel_force * dt;
    } else if (brake) {
        if (player.speed > 0.6f) {
            player.speed -= brake_force * dt;
        } else {
            player.speed -= 13.0f * dt;
            if (player.speed < -11.0f) player.speed = -11.0f;
        }
    } else {
        player.speed *= powf(0.48f, dt);
        if (fabsf(player.speed) < 0.1f) player.speed = 0.0f;
    }
    if (player.speed > max_speed) player.speed = max_speed;

    int drifting_now = drift_btn || drift_lock;
    float grip_factor = 1.0f + tire_lvl * 0.06f;
    float turn_rate = drifting_now ? (2.50f * (car_model == 1 ? 1.15f : 1.0f))
                                   : (tcs_on ? (1.75f * grip_factor) : 2.10f);
    float speed_factor = fminf(fabsf(player.speed) / 9.0f, 1.0f);
    float dir_sign = (player.speed >= -0.2f) ? 1.0f : -1.0f;

    player.heading += steer * turn_rate * speed_factor * dir_sign * dt;

    float target_lat = 0.0f;
    float target_drift = 0.0f;
    if (fabsf(player.speed) > 8.0f && fabsf(steer) > 0.18f) {
        if (drifting_now) {
            target_drift = steer * 0.48f;
            target_lat = steer * 7.0f;
            player.speed *= powf(0.89f, dt);
            player.score += (int)(28.0f * dt);
            player.coins += (int)(3.0f * dt);
        } else if (!tcs_on) {
            target_drift = steer * 0.22f;
            target_lat = steer * 3.0f;
        }
    }
    player.lat_vel += (target_lat - player.lat_vel) * fminf(6.5f * dt, 1.0f);
    player.drift_angle += (target_drift - player.drift_angle) * fminf(8.5f * dt, 1.0f);

    float fx = sinf(player.heading);
    float fz = cosf(player.heading);
    float rx = cosf(player.heading);
    float rz = -sinf(player.heading);

    player.vx = fx * player.speed + rx * player.lat_vel;
    player.vz = fz * player.speed + rz * player.lat_vel;
    player.x += player.vx * dt;
    player.z += player.vz * dt;

    if (mode != MODE_OPEN_ROAM) {
        if (player.x < -6.2f) { player.x = -6.2f; player.lat_vel = 2.0f; player.speed *= 0.88f; }
        if (player.x >  1.8f) { player.x =  1.8f; player.lat_vel = -2.0f; player.speed *= 0.88f; }
        player.score += (int)(player.speed * 1.5f * dt);
        if (mode == MODE_RACE) {
            player.progress = player.z / 900.0f;
            if (player.progress >= 1.0f) {
                player.progress = 1.0f;
                player.coins += 200;
                state = STATE_GAMEOVER;
            }
        }
    } else {
        if (player.x < -140.0f) { player.x = -140.0f; player.lat_vel = 1.5f; }
        if (player.x >  140.0f) { player.x =  140.0f; player.lat_vel = -1.5f; }
        if (player.z < -140.0f) player.z = -140.0f;
        if (player.z >  140.0f) player.z =  140.0f;
    }

    float abs_spd = fabsf(player.speed);
    if (player.speed < -0.5f) {
        player.gear = -1;
        player.rpm = 1700.0f + (abs_spd / 11.0f) * 3800.0f;
    } else {
        player.gear = 1 + (int)(abs_spd / 10.5f);
        if (player.gear > 6) player.gear = 6;
        float local_spd = fmodf(abs_spd, 10.5f);
        float ratio = local_spd / 10.5f;
        if (accel || boosting) ratio = fminf(ratio + 0.20f, 1.0f);
        player.rpm = 1050.0f + ratio * 5200.0f;
    }

    g_engine_freq = 46.0f + (player.rpm / 6500.0f) * 105.0f + (player.gear * 5.0f);
    g_engine_amp = (accel || boosting) ? 0.13f : (abs_spd > 1.0f ? 0.09f : 0.05f);
    g_turbo_whine = boosting ? 0.45f : ((accel && player.rpm > 5000.0f) ? 0.12f : 0.0f);
    g_drift_amount = fminf(fabsf(player.drift_angle) * 2.0f, 1.0f);

    if (mode != MODE_OPEN_ROAM) {
        float fwd_lanes[3] = {-4.4f, -2.2f, 0.0f};
        float ret_lanes[3] = { 9.8f, 12.0f, 14.2f};
        for (int i = 0; i < 18; i++) {
            if (!traffic[i].active) continue;
            traffic[i].z += traffic[i].speed * dt;
            if (traffic[i].dir == 1 && traffic[i].z < player.z - 22.0f) {
                traffic[i].z = player.z + 100.0f + (fast_rand() % 45);
                int new_lane = fast_rand() % 3;
                traffic[i].lane = new_lane;
                traffic[i].x = fwd_lanes[new_lane];
                player.score += 50;
                player.coins += 10;
            } else if (traffic[i].dir == -1 && traffic[i].z < player.z - 40.0f) {
                traffic[i].z = player.z + 140.0f + (fast_rand() % 60);
                int new_lane = fast_rand() % 3;
                traffic[i].lane = new_lane;
                traffic[i].x = ret_lanes[new_lane];
            }
            if (traffic[i].dir == 1) {
                float dx = player.x - traffic[i].x;
                float dz = player.z - traffic[i].z;
                if (fabsf(dx) < 1.85f && fabsf(dz) < 3.7f) {
                    player.speed *= 0.55f;
                    player.z -= 1.8f;
                    g_drift_amount = 0.8f;
                }
            }
        }
    }
}

static unsigned int get_sky_color(int in_tunnel) {
    if (in_tunnel) return 0xFF1A1E24;
    if (road_theme == 0) return 0xFFE6B46A;
    if (road_theme == 2) return 0xFF281610;
    return 0xFFCC7A38;
}

static void render_world_3d(SceCtrlData *pad, int mode_bg) {
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_CULL_FACE);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuDepthFunc(GU_LEQUAL);
    sceGuDepthMask(0);

    int in_tunnel = (!mode_bg && mode != MODE_OPEN_ROAM) && (fmodf(fabsf(player.z), 560.0f) > 500.0f);
    sceGuClearColor(get_sky_color(in_tunnel));
    sceGuClearDepth(0xFFFF);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    float fov = 62.0f + fminf(fabsf(player.speed) * 0.16f, 10.0f);
    sceGumPerspective(fov, (float)SCR_WIDTH / (float)SCR_HEIGHT, 0.5f, 240.0f);

    sceGumMatrixMode(GU_VIEW);
    sceGumLoadIdentity();

    float sens_scale = 0.7f + cam_sens * 0.14f;
    float cam_x, cam_y, cam_z, look_x, look_y, look_z;

    if (mode_bg == 1) {
        cam_x = 1.6f + sinf(menu_cam_t * 0.4f) * 0.8f;
        cam_y = 3.6f;
        cam_z = menu_cam_t * 14.0f - 7.5f;
        look_x = -2.2f;
        look_y = 1.1f;
        look_z = menu_cam_t * 14.0f + 4.0f;
    } else if (mode_bg == 2) {
        // كاميرا الكراج مرتفعة وواضحة فوق السيارة
        cam_x = 1.2f + cosf(garage_yaw) * 7.6f;
        cam_y = 3.4f;
        cam_z = sinf(garage_yaw) * 7.6f;
        look_x = -0.3f;
        look_y = 1.0f;
        look_z = 0.0f;
    } else if (cam_mode == 2) {
        cam_x = player.x + sinf(player.heading) * 0.25f;
        cam_y = player.y + 1.65f;
        cam_z = player.z + cosf(player.heading) * 0.25f;
        look_x = cam_x + sinf(player.heading) * 16.0f;
        look_y = cam_y - 0.1f;
        look_z = cam_z + cosf(player.heading) * 16.0f;
    } else {
        float dist = (cam_mode == 1) ? 10.8f : 7.8f;
        float height = (cam_mode == 1) ? 4.6f : 3.3f;
        float cam_yaw = player.heading + player.drift_angle * 0.35f * sens_scale;
        cam_x = player.x - sinf(cam_yaw) * dist;
        cam_y = player.y + height;
        cam_z = player.z - cosf(cam_yaw) * dist;
        look_x = player.x + sinf(player.heading) * 10.0f;
        look_y = player.y + 1.0f;
        look_z = player.z + cosf(player.heading) * 10.0f;
    }

    ScePspFVector3 eye = {cam_x, cam_y, cam_z};
    ScePspFVector3 center = {look_x, look_y, look_z};
    ScePspFVector3 up = {0.0f, 1.0f, 0.0f};
    sceGumLookAt(&eye, &center, &up);

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();

    if (mode_bg == 2) {
        draw_box_3d(0.0f, -0.30f, 0.0f, 44.0f, 0.25f, 44.0f, 0xFF282D37);
        draw_car_3d(0.6f, 0.0f, 0.0f, 0.45f, paint_colors[paint_idx], 0, 1, car_model);
        return;
    }

    float ref_z = (mode_bg == 1) ? (menu_cam_t * 14.0f) : player.z;
    if (mode_bg == 0 && mode == MODE_OPEN_ROAM) {
        // خريطة مدينة مفتوحة بشوارع متقاطعة ومبانٍ وأشجار
        draw_box_3d(0.0f, -0.30f, 0.0f, 300.0f, 0.25f, 300.0f, 0xFF397D3E);
        draw_box_3d(0.0f, -0.22f, 0.0f, 16.0f, 0.20f, 300.0f, 0xFF2A2D32);
        draw_box_3d(0.0f, -0.22f, 0.0f, 300.0f, 0.20f, 16.0f, 0xFF2A2D32);
        draw_box_3d(0.0f, -0.22f, 65.0f, 300.0f, 0.20f, 14.0f, 0xFF2A2D32);
        draw_box_3d(0.0f, -0.22f,-65.0f, 300.0f, 0.20f, 14.0f, 0xFF2A2D32);
        draw_box_3d(65.0f, -0.22f, 0.0f, 14.0f, 0.20f, 300.0f, 0xFF2A2D32);
        draw_box_3d(-65.0f,-0.22f, 0.0f, 14.0f, 0.20f, 300.0f, 0xFF2A2D32);

        unsigned int bcol[4] = {0xFF556677, 0xFF665544, 0xFF446655, 0xFF555577};
        int bi = 0;
        for (int gx = -1; gx <= 1; gx++) {
            for (int gz = -1; gz <= 1; gz++) {
                float bx = gx * 36.0f;
                float bz = gz * 36.0f;
                if (gx == 0 && gz == 0) continue;
                draw_box_3d(bx, 5.0f, bz, 16.0f, 10.0f, 16.0f, bcol[bi++ % 4]);
            }
        }
        for (int t = -5; t <= 5; t++) {
            if (t == 0) continue;
            draw_tree_3d(t * 16.0f, 12.0f, 1.1f);
            draw_tree_3d(t * 16.0f, -12.0f, 1.15f);
        }
    } else {
        float base_z = floorf(ref_z / 20.0f) * 20.0f;
        for (int seg = -2; seg < 12; seg++) {
            float sz = base_z + seg * 20.0f;
            // أرضية جانبية منخفضة تحت الطريق حتى لا تغطيه
            draw_box_3d(0.0f, -0.42f, sz, 90.0f, 0.20f, 20.0f, in_tunnel ? 0xFF1B1E22 : 0xFF34783A);

            // الطريق الرئيسي (3 مسارات)
            draw_box_3d(-2.2f, -0.22f, sz, 9.2f, 0.24f, 20.0f, in_tunnel ? 0xFF202226 : 0xFF2B2E33);
            draw_box_3d(-4.4f, 0.02f, sz, 0.14f, 0.03f, 7.0f, 0xFFF4F4F4);
            draw_box_3d( 0.0f, 0.02f, sz, 0.14f, 0.03f, 7.0f, 0xFFF4F4F4);

            // جزيرة وسطية جمالية + أشجار
            draw_box_3d( 4.8f, -0.10f, sz, 3.2f, 0.40f, 20.0f, 0xFF3B8A42);

            // طريق الرجوع الموازي (3 مسارات)
            draw_box_3d(12.0f, -0.22f, sz, 9.2f, 0.24f, 20.0f, in_tunnel ? 0xFF202226 : 0xFF2B2E33);
            draw_box_3d( 9.8f, 0.02f, sz, 0.14f, 0.03f, 7.0f, 0xFFE8C85A);
            draw_box_3d(14.2f, 0.02f, sz, 0.14f, 0.03f, 7.0f, 0xFFE8C85A);

            if (!in_tunnel) {
                draw_tree_3d(-9.2f, sz + 4.0f, 1.05f);
                draw_tree_3d( 4.8f, sz - 4.0f, 0.90f);
                draw_tree_3d(18.6f, sz + 3.0f, 1.15f);
            } else if (mode_bg == 0) {
                draw_box_3d(-7.0f, 2.8f, sz, 0.5f, 5.6f, 20.0f, 0xFF33AACC);
                draw_box_3d(17.0f, 2.8f, sz, 0.5f, 5.6f, 20.0f, 0xFF33AACC);
            }
        }
        if (mode_bg == 0) {
            for (int i = 0; i < 18; i++) {
                if (traffic[i].active && fabsf(traffic[i].z - player.z) < 150.0f) {
                    float yaw = (traffic[i].dir == -1) ? PI : 0.0f;
                    draw_car_3d(traffic[i].x, 0.0f, traffic[i].z, yaw, traffic[i].color, 0, 0, traffic[i].style);
                }
            }
        }
    }

    if (mode_bg == 0) {
        int braking = (pad->Buttons & PSP_CTRL_CIRCLE) != 0;
        draw_car_3d(player.x, player.y, player.z, player.heading + player.drift_angle, paint_colors[paint_idx], braking, 1, car_model);
    } else {
        draw_car_3d(-2.2f, 0.0f, ref_z + 1.5f, 0.0f, paint_colors[paint_idx], 0, 1, car_model);
    }
}

static void render_hud_2d(void) {
    sceGuDisable(GU_DEPTH_TEST);

    draw_rect_2d(8, 8, 184, 26, 0xCC12161E);
    draw_rect_2d(8, 8, 4, 26, 0xFF00EEFF);
    char buf[64];
    snprintf(buf, sizeof(buf), lang_ar ? "NTQ:%d C:%d" : "PTS:%d C:%d", player.score, player.coins);
    draw_text_2d(18, 16, 1.7f, 0xFFFFFFFF, buf);

    draw_rect_2d(334, 8, 138, 48, 0xCC12161E);
    draw_rect_2d(334, 8, 4, 48, 0xFF00AAFF);
    int kmh = (int)(fabsf(player.speed) * 4.2f);
    char gch = (player.gear == -1) ? 'R' : ('0' + player.gear);
    snprintf(buf, sizeof(buf), "%3d [%c]", kmh, gch);
    draw_text_2d(348, 16, 2.2f, 0xFFFFFFFF, buf);
    float boost_w = (player.boost_fuel / 100.0f) * 120.0f;
    draw_rect_2d(344, 45, 120, 6, 0x88222222);
    draw_rect_2d(344, 45, boost_w, 6, 0xFF00EEFF);

    int drifting_active = drift_lock || (fabsf(player.drift_angle) > 0.15f);
    draw_rect_2d(10, 212, 36, 18, drifting_active ? 0xFF00EEFF : 0x88555A64);
    draw_text_2d(15, 217, 1.3f, drifting_active ? 0xFF000000 : 0xFFFFFFFF, "DRF");

    draw_rect_2d(52, 212, 36, 18, (cam_mode == 2) ? 0xFFFFAA22 : 0x88444952);
    draw_text_2d(57, 217, 1.3f, 0xFFFFFFFF, "CAM");

    draw_rect_2d(94, 212, 36, 18, tcs_on ? 0xFF44DD66 : 0xFF3344FF);
    draw_text_2d(99, 217, 1.3f, 0xFFFFFFFF, "TCS");

    draw_rect_2d(136, 212, 36, 18, lights_on ? 0xFFCCFFFF : 0x88444952);
    draw_text_2d(141, 217, 1.3f, 0xFFFFFFFF, "LGT");

    if (show_minimap && mode == MODE_RACE) {
        draw_rect_2d(434, 110, 36, 98, 0xBB0D1118);
        draw_rect_2d(450, 118, 4, 82, 0x77FFFFFF);
        for (int i = 0; i < 4; i++) {
            float diff = (traffic[i].z - player.z) / 140.0f;
            if (diff > -0.5f && diff < 0.5f) {
                float by = 158.0f - diff * 68.0f;
                draw_rect_2d(446, by, 12, 4, 0xFF3355FF);
            }
        }
        float py = 192.0f - (player.progress * 70.0f);
        draw_rect_2d(444, py, 16, 6, 0xFF00EEFF);
    }

    // شريط تعليمات واضح بأيقونات الأزرار الحقيقية
    draw_rect_2d(8, 238, 376, 22, 0xB80E1117);
    draw_text_2d(14, 245, 1.3f, 0xFFFFFFFF, "<+X:TCS  >+");
    draw_btn_icon(94, 244, 3, 0xFF00EEFF);
    draw_text_2d(108, 245, 1.3f, 0xFFFFFFFF, ":CAM  ^+");
    draw_btn_icon(166, 244, 2, 0xFF00EEFF);
    draw_text_2d(180, 245, 1.3f, 0xFFFFFFFF, ":DRF  !+");
    draw_btn_icon(238, 244, 3, 0xFF00EEFF);
    draw_text_2d(252, 245, 1.3f, 0xFFFFFFFF, ":LGT");

    sceGuEnable(GU_DEPTH_TEST);
}

static void render_menu(SceCtrlData *pad) {
    render_world_3d(pad, 1);
    sceGuDisable(GU_DEPTH_TEST);

    draw_rect_2d(10, 18, 198, 186, 0xCC10141C);
    draw_rect_2d(10, 18, 4, 186, 0xFF00EEFF);
    draw_text_2d(20, 26, 1.8f, 0xFF00EEFF, lang_ar ? "DRIFT AR" : "DREAM DRIFT");

    const char *items_en[5] = {"1. TRAFFIC", "2. RACE", "3. CITY MAP", "4. GARAGE", "5. SETTINGS"};
    const char *items_ar[5] = {"1. TAREEQ",  "2. SIBAQ", "3. MADINA",   "4. KARAG",  "5. I'DADAT"};

    for (int i = 0; i < 5; i++) {
        float y = 54.0f + i * 28.0f;
        if (menu_sel == i) draw_rect_2d(18, y - 3, 182, 22, 0xCC00AAFF);
        draw_text_2d(24, y + 2, 1.65f, 0xFFFFFFFF, lang_ar ? items_ar[i] : items_en[i]);
    }

    char cbuf[32];
    snprintf(cbuf, sizeof(cbuf), "C:%d", player.coins);
    draw_rect_2d(398, 12, 72, 24, 0xCC10141C);
    draw_text_2d(408, 19, 1.7f, 0xFF00EEFF, cbuf);
    sceGuEnable(GU_DEPTH_TEST);
}

static void render_garage(SceCtrlData *pad) {
    render_world_3d(pad, 2);
    sceGuDisable(GU_DEPTH_TEST);

    draw_rect_2d(8, 12, 186, 218, 0xCC10141C);
    draw_text_2d(16, 18, 1.7f, 0xFF00EEFF, lang_ar ? "KARAG" : "GARAGE");

    const char *models[4] = {"STR", "DRF", "TRB", "MSC"};
    const char *heights[3] = {"LOW", "MID", "HGH"};
    char line[40];

    for (int i = 0; i < 8; i++) {
        float y = 40.0f + i * 23.0f;
        if (garage_sel == i) draw_rect_2d(12, y - 2, 178, 19, 0xCC00AAFF);

        if (i == 0) {
            if (car_owned[car_model]) snprintf(line, sizeof(line), "CAR:%s [OK]", models[car_model]);
            else snprintf(line, sizeof(line), "BUY:%s %d", models[car_model], car_price[car_model]);
            draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, line);
        }
        if (i == 1) { draw_text_2d(16, y + 2, 1.45f, 0xFFFFFFFF, "COL:"); draw_rect_2d(58, y, 22, 12, paint_colors[paint_idx]); }
        if (i == 2) { snprintf(line, sizeof(line), "WNG:%s", spoiler_on ? "ON" : "OFF"); draw_text_2d(16, y + 2, 1.45f, 0xFFFFFFFF, line); }
        if (i == 3) { snprintf(line, sizeof(line), "HGT:%s", heights[ride_height + 1]); draw_text_2d(16, y + 2, 1.45f, 0xFFFFFFFF, line); }
        if (i == 4) { draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, "ENG"); draw_bar_2d(58, y + 3, engine_lvl, 5, 0xFF00EEFF); }
        if (i == 5) { draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, "TRB"); draw_bar_2d(58, y + 3, turbo_lvl,  5, 0xFFFFAA22); }
        if (i == 6) { draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, "BRK"); draw_bar_2d(58, y + 3, brake_lvl,  5, 0xFF44DD66); }
        if (i == 7) { draw_text_2d(16, y + 2, 1.35f, 0xFFFFFFFF, "TIR"); draw_bar_2d(58, y + 3, tire_lvl,   5, 0xFF3388FF); }
    }

    snprintf(line, sizeof(line), "C:%d  X:BUY/SET  O:BACK  L/R:ROT", player.coins);
    draw_rect_2d(8, 238, 464, 24, 0xCC10141C);
    draw_text_2d(16, 245, 1.5f, 0xFF00EEFF, line);
    sceGuEnable(GU_DEPTH_TEST);
}

static void render_settings(SceCtrlData *pad) {
    render_world_3d(pad, 1);
    sceGuDisable(GU_DEPTH_TEST);

    draw_rect_2d(10, 18, 254, 206, 0xD810141C);
    draw_text_2d(20, 26, 1.8f, 0xFF00EEFF, lang_ar ? "I'DADAT" : "SETTINGS");

    const char *themes[3] = {"DAY", "SUN", "NGT"};
    char line[32];

    for (int i = 0; i < 6; i++) {
        float y = 54.0f + i * 26.0f;
        if (settings_sel == i) draw_rect_2d(16, y - 3, 242, 21, 0xCC00AAFF);

        if (i == 0) { snprintf(line, sizeof(line), "LANG: %s", lang_ar ? "AR" : "EN"); draw_text_2d(22, y + 3, 1.55f, 0xFFFFFFFF, line); }
        if (i == 1) { draw_text_2d(22, y + 3, 1.5f, 0xFFFFFFFF, "SND"); draw_bar_2d(78, y + 4, audio_vol, 5, 0xFF00EEFF); }
        if (i == 2) { draw_text_2d(22, y + 3, 1.5f, 0xFFFFFFFF, "CAM"); draw_bar_2d(78, y + 4, cam_sens, 5, 0xFFFFAA22); }
        if (i == 3) { draw_text_2d(22, y + 3, 1.5f, 0xFFFFFFFF, "TRF"); draw_bar_2d(78, y + 4, traffic_density, 3, 0xFF44DD66); }
        if (i == 4) { snprintf(line, sizeof(line), "SKY: %s", themes[road_theme]); draw_text_2d(22, y + 3, 1.55f, 0xFFFFFFFF, line); }
        if (i == 5) { snprintf(line, sizeof(line), "MAP: %s", show_minimap ? "ON" : "OFF"); draw_text_2d(22, y + 3, 1.55f, 0xFFFFFFFF, line); }
    }

    draw_rect_2d(10, 236, 254, 24, 0xCC10141C);
    draw_text_2d(18, 243, 1.5f, 0xFF00EEFF, "X:CHANGE   O:BACK");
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
    sceGuDepthRange(0xc350, 0x2710);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_LEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuDepthMask(0);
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
    player.x = -2.2f;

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

        sceCtrlReadBufferPositive(&pad, 1);
        unsigned int pressed = pad.Buttons & ~prev.Buttons;

        sceGuStart(GU_DIRECT, dlist);

        if (state == STATE_MENU) {
            menu_cam_t += dt;
            g_engine_freq = 54.0f;
            g_engine_amp = 0.06f;
            g_turbo_whine = 0.0f;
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
                    if (car_owned[next]) {
                        car_model = next;
                    } else if (player.coins >= car_price[next]) {
                        player.coins -= car_price[next];
                        car_owned[next] = 1;
                        car_model = next;
                    } else {
                        car_model = next;
                    }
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
                if (settings_sel == 0) lang_ar = !lang_ar;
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
            if (pressed & PSP_CTRL_START) state = STATE_PAUSED;
        } else if (state == STATE_PAUSED) {
            g_engine_amp = 0.03f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad, 0);
            render_hud_2d();
            sceGuDisable(GU_DEPTH_TEST);
            draw_rect_2d(62, 52, 356, 174, 0xE810141C);
            draw_text_2d(146, 62, 2.0f, 0xFF00EEFF, "CONTROLS");
            draw_text_2d(78, 92, 1.65f, 0xFFFFFFFF, "X:GAS   O:BRAKE   L:DRIFT   R:TURBO");
            draw_text_2d(78, 116, 1.65f, 0xFFFFFFFF, "< + X   : TCS");
            draw_text_2d(78, 138, 1.65f, 0xFFFFFFFF, "> + /^  : CAMERA");
            draw_text_2d(78, 160, 1.65f, 0xFFFFFFFF, "^ + []  : DRIFT LOCK");
            draw_text_2d(78, 182, 1.65f, 0xFFFFFFFF, "! + /^  : LIGHTS");
            draw_text_2d(78, 204, 1.65f, 0xFF00EEFF, "START:RESUME   SELECT:MENU");
            sceGuEnable(GU_DEPTH_TEST);
            if (pressed & PSP_CTRL_START)  state = STATE_PLAYING;
            if (pressed & PSP_CTRL_SELECT) state = STATE_MENU;
        } else if (state == STATE_GAMEOVER) {
            g_engine_amp = 0.04f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad, 0);
            sceGuDisable(GU_DEPTH_TEST);
            draw_rect_2d(75, 76, 330, 120, 0xE610141C);
            draw_text_2d(128, 94, 2.2f, 0xFF00EEFF, "STAGE COMPLETE");
            char out[64];
            snprintf(out, sizeof(out), "PTS:%d  C:%d", player.score, player.coins);
            draw_text_2d(126, 128, 2.0f, 0xFFFFFFFF, out);
            draw_text_2d(134, 162, 1.8f, 0xFF00EEFF, "PRESS X FOR MENU");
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
