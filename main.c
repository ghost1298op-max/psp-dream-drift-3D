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
static int menu_selection = 0;

static Car player;
static TrafficCar traffic[14];

static int cam_mode = 0;
static int drift_lock = 0;
static int lights_on = 1;
static int tcs_on = 1;
static int show_hints = 1;
static float menu_cam_t = 0.0f;

static volatile float g_engine_freq = 75.0f;
static volatile float g_engine_amp = 0.12f;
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

    for (unsigned int i = 0; i < reqn; i++) {
        g_phase_main += g_engine_freq / sample_rate;
        if (g_phase_main >= 1.0f) g_phase_main -= 1.0f;

        g_phase_sub += (g_engine_freq * 0.5f) / sample_rate;
        if (g_phase_sub >= 1.0f) g_phase_sub -= 1.0f;

        float eng = sinf(g_phase_main * 2.0f * PI) * 0.65f +
                    sinf(g_phase_sub * 2.0f * PI) * 0.45f +
                    sinf(g_phase_main * 4.0f * PI) * 0.20f;

        g_phase_turbo += (1400.0f + g_turbo_whine * 2200.0f) / sample_rate;
        if (g_phase_turbo >= 1.0f) g_phase_turbo -= 1.0f;
        float turbo = sinf(g_phase_turbo * 2.0f * PI) * (g_turbo_whine * 0.08f);

        float noise = ((float)(fast_rand() & 0xFFFF) / 32768.0f) - 1.0f;
        float screech = noise * (g_drift_amount * 0.14f);

        float sample = eng * g_engine_amp + turbo + screech;
        if (sample > 0.85f) sample = 0.85f;
        if (sample < -0.85f) sample = -0.85f;

        short s = (short)(sample * 32767.0f);
        out[i * 2] = s;
        out[i * 2 + 1] = s;
    }
}

/* خط نقطي بسيط 5x7 مرسوم عبر GU_SPRITES لضمان ظهوره دائماً */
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
        case '[': { static const unsigned char g[7]={0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}; return g[row]; }
        case ']': { static const unsigned char g[7]={0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}; return g[row]; }
        case '(': { static const unsigned char g[7]={0x06,0x08,0x08,0x08,0x08,0x08,0x06}; return g[row]; }
        case ')': { static const unsigned char g[7]={0x0C,0x02,0x02,0x02,0x02,0x02,0x0C}; return g[row]; }
        case '=': { static const unsigned char g[7]={0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}; return g[row]; }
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
    sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 36, 0, v);
}

static void draw_car_3d(float x, float y, float z, float yaw, unsigned int body_col, int brake_lights) {
    sceGumMatrixMode(GU_MODEL);
    sceGumPushMatrix();
    ScePspFVector3 pos = {x, y + 0.45f, z};
    ScePspFVector3 rot = {0.0f, -yaw, 0.0f};
    sceGumTranslate(&pos);
    sceGumRotateXYZ(&rot);

    draw_box_3d(0.0f, 0.0f, 0.0f, 1.85f, 0.55f, 4.1f, body_col);
    draw_box_3d(0.0f, 0.45f, -0.25f, 1.55f, 0.42f, 2.0f, 0xFF22252A);

    draw_box_3d(-0.98f, -0.15f,  1.25f, 0.25f, 0.55f, 0.75f, 0xFF141414);
    draw_box_3d( 0.98f, -0.15f,  1.25f, 0.25f, 0.55f, 0.75f, 0xFF141414);
    draw_box_3d(-0.98f, -0.15f, -1.25f, 0.25f, 0.55f, 0.75f, 0xFF141414);
    draw_box_3d( 0.98f, -0.15f, -1.25f, 0.25f, 0.55f, 0.75f, 0xFF141414);

    unsigned int tail_col = brake_lights ? 0xFF0011FF : 0xFF000088;
    draw_box_3d(-0.65f, 0.05f, -2.06f, 0.42f, 0.16f, 0.08f, tail_col);
    draw_box_3d( 0.65f, 0.05f, -2.06f, 0.42f, 0.16f, 0.08f, tail_col);

    if (lights_on) {
        draw_box_3d(-0.65f, 0.05f,  2.06f, 0.40f, 0.15f, 0.08f, 0xFFCCFFFF);
        draw_box_3d( 0.65f, 0.05f,  2.06f, 0.40f, 0.15f, 0.08f, 0xFFCCFFFF);
    }

    sceGumPopMatrix();
}

static void init_traffic(void) {
    float lanes[3] = {-3.2f, 0.0f, 3.2f};
    for (int i = 0; i < 14; i++) {
        int lane = i % 3;
        traffic[i].lane = lane;
        traffic[i].x = lanes[lane];
        traffic[i].z = player.z + 35.0f + i * 24.0f;
        traffic[i].is_bot = (mode == MODE_RACE && i < 4) ? 1 : 0;
        traffic[i].speed = traffic[i].is_bot ? (22.0f + i * 1.4f) : (12.0f + (i % 4) * 3.0f);
        traffic[i].active = (mode == MODE_OPEN_ROAM) ? 0 : 1;
        unsigned int palette[5] = {
            0xFF3355FF, 0xFF33DD66, 0xFFEEAA22, 0xFFFF55AA, 0xFFDDDDDD
        };
        traffic[i].color = palette[i % 5];
    }
}

static void reset_player(GameMode selected_mode) {
    mode = selected_mode;
    memset(&player, 0, sizeof(Car));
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
    if ((pad->Buttons & PSP_CTRL_LEFT)  && (pressed_now & PSP_CTRL_SQUARE))   tcs_on = !tcs_on;
}

static void update_car(SceCtrlData *pad, float dt) {
    int accel = (pad->Buttons & PSP_CTRL_CROSS) != 0;
    int brake = (pad->Buttons & PSP_CTRL_CIRCLE) != 0;
    int drift_btn = (pad->Buttons & PSP_CTRL_LTRIGGER) != 0;
    int turbo_btn = (pad->Buttons & PSP_CTRL_RTRIGGER) != 0;

    float steer = 0.0f;
    float ana_x = ((float)pad->Lx - 128.0f) / 128.0f;
    if (fabsf(ana_x) > 0.15f) steer = -ana_x;

    int combo_modifier = (pad->Buttons & (PSP_CTRL_TRIANGLE | PSP_CTRL_SQUARE)) != 0;
    if (!combo_modifier) {
        if (pad->Buttons & PSP_CTRL_LEFT)  steer += 1.0f;
        if (pad->Buttons & PSP_CTRL_RIGHT) steer -= 1.0f;
    }
    if (steer > 1.0f) steer = 1.0f;
    if (steer < -1.0f) steer = -1.0f;

    float max_speed = 46.0f;
    float accel_force = 24.0f;

    int boosting = 0;
    if (turbo_btn && player.boost_fuel > 2.0f && player.speed > 5.0f) {
        boosting = 1;
        max_speed = 62.0f;
        accel_force = 38.0f;
        player.boost_fuel -= 26.0f * dt;
        if (player.boost_fuel < 0.0f) player.boost_fuel = 0.0f;
    } else {
        player.boost_fuel += 10.0f * dt;
        if (player.boost_fuel > 100.0f) player.boost_fuel = 100.0f;
    }

    if (accel) {
        player.speed += accel_force * dt;
    } else if (brake) {
        if (player.speed > 0.5f) {
            player.speed -= (tcs_on ? 38.0f : 32.0f) * dt;
        } else {
            player.speed -= 12.0f * dt;
            if (player.speed < -10.0f) player.speed = -10.0f;
        }
    } else {
        player.speed *= powf(0.45f, dt);
        if (fabsf(player.speed) < 0.1f) player.speed = 0.0f;
    }
    if (player.speed > max_speed) player.speed = max_speed;

    int drifting_now = drift_btn || drift_lock;
    float turn_rate = drifting_now ? 2.45f : (tcs_on ? 1.65f : 2.05f);
    float speed_factor = fminf(fabsf(player.speed) / 10.0f, 1.0f);
    float dir_sign = (player.speed >= -0.2f) ? 1.0f : -1.0f;

    player.heading += steer * turn_rate * speed_factor * dir_sign * dt;

    float target_drift = 0.0f;
    if (fabsf(player.speed) > 9.0f && fabsf(steer) > 0.2f) {
        if (drifting_now) {
            target_drift = steer * 0.48f;
            player.speed *= powf(0.86f, dt);
            player.score += (int)(25.0f * dt);
            player.coins += (int)(3.0f * dt);
        } else if (!tcs_on) {
            target_drift = steer * 0.22f;
        }
    }
    player.drift_angle += (target_drift - player.drift_angle) * fminf(8.0f * dt, 1.0f);

    float move_yaw = player.heading + player.drift_angle * 0.45f;
    player.vx = sinf(move_yaw) * player.speed;
    player.vz = cosf(move_yaw) * player.speed;
    player.x += player.vx * dt;
    player.z += player.vz * dt;

    if (mode != MODE_OPEN_ROAM) {
        if (player.x < -5.2f) { player.x = -5.2f; player.speed *= 0.85f; }
        if (player.x >  5.2f) { player.x =  5.2f; player.speed *= 0.85f; }
        player.score += (int)(player.speed * 1.5f * dt);
        if (mode == MODE_RACE) {
            player.progress = player.z / 900.0f;
            if (player.progress >= 1.0f) {
                player.progress = 1.0f;
                player.coins += 150;
                state = STATE_GAMEOVER;
            }
        }
    } else {
        if (player.x < -140.0f) player.x = -140.0f;
        if (player.x >  140.0f) player.x =  140.0f;
        if (player.z < -140.0f) player.z = -140.0f;
        if (player.z >  140.0f) player.z =  140.0f;
    }

    float abs_spd = fabsf(player.speed);
    if (player.speed < -0.5f) {
        player.gear = -1;
        player.rpm = 1800.0f + (abs_spd / 10.0f) * 4200.0f;
    } else {
        player.gear = 1 + (int)(abs_spd / 11.0f);
        if (player.gear > 6) player.gear = 6;
        float local_spd = fmodf(abs_spd, 11.0f);
        float ratio = local_spd / 11.0f;
        if (accel || boosting) ratio = fminf(ratio + 0.25f, 1.0f);
        player.rpm = 1100.0f + ratio * 5800.0f;
    }

    g_engine_freq = 55.0f + (player.rpm / 7000.0f) * 165.0f + (player.gear * 9.0f);
    g_engine_amp = (accel || boosting) ? 0.24f : (abs_spd > 1.0f ? 0.16f : 0.10f);
    g_turbo_whine = boosting ? 1.0f : ((accel && player.rpm > 4500.0f) ? 0.35f : 0.0f);
    g_drift_amount = fminf(fabsf(player.drift_angle) * 2.2f, 1.0f);

    if (mode != MODE_OPEN_ROAM) {
        for (int i = 0; i < 14; i++) {
            if (!traffic[i].active) continue;
            traffic[i].z += traffic[i].speed * dt;
            if (traffic[i].z < player.z - 22.0f) {
                traffic[i].z = player.z + 95.0f + (fast_rand() % 45);
                int new_lane = fast_rand() % 3;
                float lanes[3] = {-3.2f, 0.0f, 3.2f};
                traffic[i].lane = new_lane;
                traffic[i].x = lanes[new_lane];
                player.score += 50;
                player.coins += 5;
            }
            float dx = player.x - traffic[i].x;
            float dz = player.z - traffic[i].z;
            if (fabsf(dx) < 1.75f && fabsf(dz) < 3.6f) {
                player.speed *= 0.45f;
                player.z -= 2.5f;
                g_drift_amount = 1.0f;
            }
        }
    }
}

static void render_world_3d(SceCtrlData *pad, int menu_bg) {
    int in_tunnel = (!menu_bg && mode != MODE_OPEN_ROAM) && (fmodf(fabsf(player.z), 180.0f) > 105.0f);
    unsigned int sky_col = in_tunnel ? 0xFF1A1E24 : (lights_on ? 0xFFCC8833 : 0xFF2B1810);
    sceGuClearColor(sky_col);
    sceGuClearDepth(0xFFFF);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    sceGumPerspective(65.0f, (float)SCR_WIDTH / (float)SCR_HEIGHT, 0.5f, 220.0f);

    sceGumMatrixMode(GU_VIEW);
    sceGumLoadIdentity();

    float cam_x, cam_y, cam_z, look_x, look_y, look_z;
    if (menu_bg) {
        cam_x = sinf(menu_cam_t * 0.4f) * 4.5f;
        cam_y = 3.8f;
        cam_z = menu_cam_t * 18.0f - 9.0f;
        look_x = 0.0f;
        look_y = 1.0f;
        look_z = menu_cam_t * 18.0f + 16.0f;
    } else if (cam_mode == 2) {
        cam_x = player.x + sinf(player.heading) * 0.2f;
        cam_y = player.y + 1.35f;
        cam_z = player.z + cosf(player.heading) * 0.2f;
        look_x = cam_x + sinf(player.heading) * 15.0f;
        look_y = cam_y - 0.15f;
        look_z = cam_z + cosf(player.heading) * 15.0f;
    } else {
        float dist = (cam_mode == 1) ? 10.5f : 7.2f;
        float height = (cam_mode == 1) ? 4.4f : 2.9f;
        float cam_yaw = player.heading + player.drift_angle * 0.35f;
        cam_x = player.x - sinf(cam_yaw) * dist;
        cam_y = player.y + height;
        cam_z = player.z - cosf(cam_yaw) * dist;
        look_x = player.x + sinf(player.heading) * 10.0f;
        look_y = player.y + 1.1f;
        look_z = player.z + cosf(player.heading) * 10.0f;
    }

    ScePspFVector3 eye = {cam_x, cam_y, cam_z};
    ScePspFVector3 center = {look_x, look_y, look_z};
    ScePspFVector3 up = {0.0f, 1.0f, 0.0f};
    sceGumLookAt(&eye, &center, &up);

    float ref_z = menu_bg ? (menu_cam_t * 18.0f) : player.z;
    if (!menu_bg && mode == MODE_OPEN_ROAM) {
        draw_box_3d(0.0f, -0.2f, 0.0f, 280.0f, 0.4f, 280.0f, 0xFF3A3D42);
        draw_box_3d(0.0f, -0.15f, 0.0f, 14.0f, 0.35f, 280.0f, 0xFF25272B);
        draw_box_3d(0.0f, -0.15f, 0.0f, 280.0f, 0.35f, 14.0f, 0xFF25272B);
        draw_box_3d(-35.0f, 4.0f,  35.0f, 12.0f, 8.0f, 12.0f, 0xFF556677);
        draw_box_3d( 35.0f, 5.0f,  35.0f, 14.0f, 10.0f, 12.0f, 0xFF665544);
        draw_box_3d(-35.0f, 3.5f, -35.0f, 12.0f, 7.0f, 14.0f, 0xFF446655);
        draw_box_3d( 35.0f, 6.0f, -35.0f, 15.0f, 12.0f, 15.0f, 0xFF555577);
    } else {
        float base_z = floorf(ref_z / 20.0f) * 20.0f;
        for (int seg = -2; seg < 12; seg++) {
            float sz = base_z + seg * 20.0f;
            unsigned int road_col = in_tunnel ? 0xFF202226 : 0xFF2B2E33;
            draw_box_3d(0.0f, -0.15f, sz, 12.0f, 0.3f, 20.0f, road_col);

            unsigned int rail_col = in_tunnel ? 0xFF33BBEE : 0xFF889098;
            draw_box_3d(-6.2f, 0.4f, sz, 0.35f, 0.8f, 20.0f, rail_col);
            draw_box_3d( 6.2f, 0.4f, sz, 0.35f, 0.8f, 20.0f, rail_col);

            draw_box_3d(-1.6f, 0.02f, sz, 0.14f, 0.04f, 6.0f, 0xFFE8E8E8);
            draw_box_3d( 1.6f, 0.02f, sz, 0.14f, 0.04f, 6.0f, 0xFFE8E8E8);

            if (!menu_bg && (fmodf(fabsf(sz), 180.0f) > 105.0f)) {
                draw_box_3d(-6.6f, 3.0f, sz, 0.5f, 6.0f, 20.0f, 0xFF33AACC);
                draw_box_3d( 6.6f, 3.0f, sz, 0.5f, 6.0f, 20.0f, 0xFF33AACC);
                draw_box_3d(0.0f, 6.0f, sz, 13.8f, 0.5f, 20.0f, 0xFF282B30);
                draw_box_3d(0.0f, 5.65f, sz, 1.8f, 0.15f, 1.2f, 0xFF99FFFF);
            }
        }
        if (!menu_bg) {
            for (int i = 0; i < 14; i++) {
                if (traffic[i].active && fabsf(traffic[i].z - player.z) < 150.0f) {
                    draw_car_3d(traffic[i].x, 0.0f, traffic[i].z, 0.0f, traffic[i].color, 0);
                }
            }
        }
    }

    if (!menu_bg) {
        int braking = (pad->Buttons & PSP_CTRL_CIRCLE) != 0;
        draw_car_3d(player.x, player.y, player.z, player.heading + player.drift_angle, 0xFF222228, braking);
    } else {
        draw_car_3d(0.0f, 0.0f, ref_z + 1.0f, 0.0f, 0xFF222228, 0);
    }
}

static void render_hud_2d(void) {
    sceGuDisable(GU_DEPTH_TEST);

    draw_rect_2d(10, 10, 190, 34, 0xCC141820);
    draw_rect_2d(10, 10, 4, 34, 0xFF33CCFF);

    char buf[64];
    snprintf(buf, sizeof(buf), "SCORE:%d COINS:%d", player.score, player.coins);
    draw_text_2d(20, 21, 2.0f, 0xFFFFFFFF, buf);

    draw_rect_2d(325, 10, 145, 52, 0xCC141820);
    int kmh = (int)(fabsf(player.speed) * 4.2f);
    char gch = (player.gear == -1) ? 'R' : ('0' + player.gear);
    snprintf(buf, sizeof(buf), "%d KM/H [%c]", kmh, gch);
    draw_text_2d(334, 21, 2.0f, 0xFFFFFFFF, buf);

    float boost_w = (player.boost_fuel / 100.0f) * 131.0f;
    draw_rect_2d(332, 48, 131, 7, 0x88222222);
    draw_rect_2d(332, 48, boost_w, 7, 0xFF00AAFF);

    unsigned int drift_col = (drift_lock || fabsf(player.drift_angle) > 0.15f) ? 0xFF00EEFF : 0x88CCCCCC;
    draw_rect_2d(12, 206, 36, 22, drift_col);
    draw_text_2d(17, 212, 1.5f, 0xFF000000, "DRF");

    unsigned int cam_col = (cam_mode == 2) ? 0xFFFFAA22 : 0x88EEEEEE;
    draw_rect_2d(54, 206, 36, 22, cam_col);
    draw_text_2d(59, 212, 1.5f, 0xFF000000, "CAM");

    unsigned int tcs_col = tcs_on ? 0xFF44DD66 : 0xFF3344FF;
    draw_rect_2d(96, 206, 36, 22, tcs_col);
    draw_text_2d(101, 212, 1.5f, 0xFF000000, "TCS");

    unsigned int lgt_col = lights_on ? 0xFFCCFFFF : 0x88666666;
    draw_rect_2d(138, 206, 36, 22, lgt_col);
    draw_text_2d(143, 212, 1.5f, 0xFF000000, "LGT");

    if (mode == MODE_RACE) {
        draw_rect_2d(418, 110, 48, 102, 0xAA10141A);
        draw_rect_2d(440, 118, 4, 86, 0x88FFFFFF);
        float py = 196.0f - (player.progress * 76.0f);
        draw_rect_2d(435, py, 14, 7, 0xFF00EEFF);
    }

    if (show_hints) {
        draw_rect_2d(10, 238, 460, 24, 0xCC0E1117);
        snprintf(buf, sizeof(buf), "R+TRI:CAM  U+SQR:DRIFT-%s  D+TRI:LGT  L+SQR:TCS-%s",
                 drift_lock ? "ON" : "OFF", tcs_on ? "ON" : "OFF");
        draw_text_2d(18, 245, 1.6f, 0xFFE8EEF5, buf);
    }

    sceGuEnable(GU_DEPTH_TEST);
}

static void render_menu(SceCtrlData *pad) {
    render_world_3d(pad, 1);
    sceGuDisable(GU_DEPTH_TEST);

    draw_rect_2d(40, 24, 400, 42, 0xCC12161E);
    draw_text_2d(86, 36, 3.0f, 0xFF00EEFF, "DREAM DRIFT 3D");

    const char *items[4] = {
        "1. HIGHWAY TRAFFIC",
        "2. RACE AND BOTS",
        "3. OPEN ROAM DRIFT",
        "4. HINT BAR"
    };

    for (int i = 0; i < 4; i++) {
        float y = 84.0f + i * 36.0f;
        unsigned int col = (menu_selection == i) ? 0xDD00AAFF : 0xAA1A1F29;
        draw_rect_2d(55, y, 370, 28, col);
        char line[64];
        if (i == 3) snprintf(line, sizeof(line), "%s [%s]", items[i], show_hints ? "ON" : "OFF");
        else        snprintf(line, sizeof(line), "%s", items[i]);
        draw_text_2d(72, y + 8, 2.0f, 0xFFFFFFFF, line);
    }

    draw_rect_2d(40, 236, 400, 24, 0xCC12161E);
    draw_text_2d(56, 243, 1.7f, 0xFFE0E8F0, "X:GAS  O:REV  L:DRIFT  R:TURBO");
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
    sceGuDepthFunc(GU_GEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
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
            g_engine_freq = 62.0f;
            g_engine_amp = 0.08f;
            g_turbo_whine = 0.0f;
            g_drift_amount = 0.0f;

            if (pressed & PSP_CTRL_UP)   menu_selection = (menu_selection + 3) % 4;
            if (pressed & PSP_CTRL_DOWN) menu_selection = (menu_selection + 1) % 4;
            if (pressed & PSP_CTRL_CROSS) {
                if (menu_selection == 0) { reset_player(MODE_TRAFFIC);   state = STATE_PLAYING; }
                if (menu_selection == 1) { reset_player(MODE_RACE);      state = STATE_PLAYING; }
                if (menu_selection == 2) { reset_player(MODE_OPEN_ROAM); state = STATE_PLAYING; }
                if (menu_selection == 3) { show_hints = !show_hints; }
            }
            render_menu(&pad);
        } else if (state == STATE_PLAYING) {
            handle_combos(&pad, &prev);
            update_car(&pad, dt);
            render_world_3d(&pad, 0);
            render_hud_2d();
            if (pressed & PSP_CTRL_START) state = STATE_PAUSED;
        } else if (state == STATE_PAUSED) {
            g_engine_amp = 0.04f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad, 0);
            render_hud_2d();
            sceGuDisable(GU_DEPTH_TEST);
            draw_rect_2d(70, 68, 340, 142, 0xE610141C);
            draw_text_2d(145, 80, 2.2f, 0xFF00EEFF, "PAUSED - CONTROLS");
            draw_text_2d(86, 108, 1.8f, 0xFFFFFFFF, "START:RESUME   SELECT:MENU");
            draw_text_2d(86, 130, 1.7f, 0xFFFFFFFF, "RIGHT+TRI: CAMERA");
            draw_text_2d(86, 150, 1.7f, 0xFFFFFFFF, "UP+SQR: DRIFT LOCK");
            draw_text_2d(86, 170, 1.7f, 0xFFFFFFFF, "DOWN+TRI: LIGHTS");
            draw_text_2d(86, 190, 1.7f, 0xFFFFFFFF, "LEFT+SQR: TCS");
            sceGuEnable(GU_DEPTH_TEST);
            if (pressed & PSP_CTRL_START)  state = STATE_PLAYING;
            if (pressed & PSP_CTRL_SELECT) state = STATE_MENU;
        } else if (state == STATE_GAMEOVER) {
            g_engine_amp = 0.05f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad, 0);
            sceGuDisable(GU_DEPTH_TEST);
            draw_rect_2d(75, 76, 330, 120, 0xE610141C);
            draw_text_2d(128, 94, 2.2f, 0xFF00EEFF, "STAGE COMPLETE");
            char out[64];
            snprintf(out, sizeof(out), "SCORE:%d  COINS:%d", player.score, player.coins);
            draw_text_2d(106, 128, 2.0f, 0xFFFFFFFF, out);
            draw_text_2d(134, 162, 1.8f, 0xFFFFCC00, "PRESS X FOR MENU");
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
