#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspaudio.h>
#include <pspaudiolib.h>
#include <pspdebug.h>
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

static unsigned int __attribute__((aligned(16))) dlist[262144];

typedef struct {
    unsigned int color;
    float x, y, z;
} Vertex3D;

typedef struct {
    unsigned int color;
    float x, y, z;
} Vertex2D;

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
    short *out = (short *)buf;
    float sample_rate = 44100.0f;

    for (unsigned int i = 0; i < reqn; i++) {
        float f_main = g_engine_freq;
        float f_sub  = g_engine_freq * 0.5f;

        g_phase_main += f_main / sample_rate;
        if (g_phase_main >= 1.0f) g_phase_main -= 1.0f;

        g_phase_sub += f_sub / sample_rate;
        if (g_phase_sub >= 1.0f) g_phase_sub -= 1.0f;

        float eng = (sinf(g_phase_main * 2.0f * PI) * 0.65f) +
                    (sinf(g_phase_sub * 2.0f * PI) * 0.45f) +
                    (sinf(g_phase_main * 4.0f * PI) * 0.20f);

        g_phase_turbo += (1400.0f + g_turbo_whine * 2200.0f) / sample_rate;
        if (g_phase_turbo >= 1.0f) g_phase_turbo -= 1.0f;
        float turbo = sinf(g_phase_turbo * 2.0f * PI) * (g_turbo_whine * 0.08f);

        float noise = ((float)(fast_rand() & 0xFFFF) / 32768.0f) - 1.0f;
        float screech = noise * (g_drift_amount * 0.14f);

        float sample = (eng * g_engine_amp) + turbo + screech;
        if (sample > 0.85f) sample = 0.85f;
        if (sample < -0.85f) sample = -0.85f;

        short s = (short)(sample * 32767.0f);
        out[i * 2] = s;
        out[i * 2 + 1] = s;
    }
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
    player.x = 0.0f;
    player.y = 0.0f;
    player.z = 0.0f;
    player.gear = 1;
    player.rpm = 1000.0f;
    player.boost_fuel = 100.0f;
    player.progress = 0.0f;
    init_traffic();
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

static void draw_rect_2d(float x, float y, float w, float h, unsigned int color) {
    Vertex2D *v = (Vertex2D *)sceGuGetMemory(2 * sizeof(Vertex2D));
    v[0].color = color; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].color = color; v[1].x = x + w; v[1].y = y + h; v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, v);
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

static void handle_combos(SceCtrlData *pad, SceCtrlData *prev) {
    unsigned int pressed_now = pad->Buttons & ~prev->Buttons;
    int holding_right = (pad->Buttons & PSP_CTRL_RIGHT) != 0;
    int holding_up    = (pad->Buttons & PSP_CTRL_UP) != 0;
    int holding_down  = (pad->Buttons & PSP_CTRL_DOWN) != 0;
    int holding_left  = (pad->Buttons & PSP_CTRL_LEFT) != 0;

    if (holding_right && (pressed_now & PSP_CTRL_TRIANGLE)) {
        cam_mode = (cam_mode + 1) % 3;
    }

    if (holding_up && (pressed_now & PSP_CTRL_SQUARE)) {
        drift_lock = !drift_lock;
    }

    if (holding_down && (pressed_now & PSP_CTRL_TRIANGLE)) {
        lights_on = !lights_on;
    }

    if (holding_left && (pressed_now & PSP_CTRL_SQUARE)) {
        tcs_on = !tcs_on;
    }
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
            float brake_power = tcs_on ? 38.0f : 32.0f;
            player.speed -= brake_power * dt;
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
        float gear_span = 11.0f;
        float local_spd = fmodf(abs_spd, gear_span);
        float ratio = local_spd / gear_span;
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

static void render_world_3d(SceCtrlData *pad) {
    sceGuStart(GU_DIRECT, dlist);

    int in_tunnel = (mode != MODE_OPEN_ROAM) && (fmodf(fabsf(player.z), 180.0f) > 105.0f);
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
    if (cam_mode == 2) {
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

    if (mode == MODE_OPEN_ROAM) {
        draw_box_3d(0.0f, -0.2f, 0.0f, 280.0f, 0.4f, 280.0f, 0xFF3A3D42);
        draw_box_3d(0.0f, -0.15f, 0.0f, 14.0f, 0.35f, 280.0f, 0xFF25272B);
        draw_box_3d(0.0f, -0.15f, 0.0f, 280.0f, 0.35f, 14.0f, 0xFF25272B);
        draw_box_3d(-35.0f, 4.0f,  35.0f, 12.0f, 8.0f, 12.0f, 0xFF556677);
        draw_box_3d( 35.0f, 5.0f,  35.0f, 14.0f, 10.0f, 12.0f, 0xFF665544);
        draw_box_3d(-35.0f, 3.5f, -35.0f, 12.0f, 7.0f, 14.0f, 0xFF446655);
        draw_box_3d( 35.0f, 6.0f, -35.0f, 15.0f, 12.0f, 15.0f, 0xFF555577);
    } else {
        float base_z = floorf(player.z / 20.0f) * 20.0f;
        for (int seg = -2; seg < 12; seg++) {
            float sz = base_z + seg * 20.0f;
            unsigned int road_col = in_tunnel ? 0xFF202226 : 0xFF2B2E33;
            draw_box_3d(0.0f, -0.15f, sz, 12.0f, 0.3f, 20.0f, road_col);

            unsigned int rail_col = in_tunnel ? 0xFF33BBEE : 0xFF889098;
            draw_box_3d(-6.2f, 0.4f, sz, 0.35f, 0.8f, 20.0f, rail_col);
            draw_box_3d( 6.2f, 0.4f, sz, 0.35f, 0.8f, 20.0f, rail_col);

            draw_box_3d(-1.6f, 0.02f, sz, 0.14f, 0.04f, 6.0f, 0xFFE8E8E8);
            draw_box_3d( 1.6f, 0.02f, sz, 0.14f, 0.04f, 6.0f, 0xFFE8E8E8);

            int seg_tunnel = (fmodf(fabsf(sz), 180.0f) > 105.0f);
            if (seg_tunnel) {
                draw_box_3d(-6.6f, 3.0f, sz, 0.5f, 6.0f, 20.0f, 0xFF33AACC);
                draw_box_3d( 6.6f, 3.0f, sz, 0.5f, 6.0f, 20.0f, 0xFF33AACC);
                draw_box_3d(0.0f, 6.0f, sz, 13.8f, 0.5f, 20.0f, 0xFF282B30);
                draw_box_3d(0.0f, 5.65f, sz, 1.8f, 0.15f, 1.2f, 0xFF99FFFF);
            }
        }

        for (int i = 0; i < 14; i++) {
            if (!traffic[i].active) continue;
            if (fabsf(traffic[i].z - player.z) < 150.0f) {
                draw_car_3d(traffic[i].x, 0.0f, traffic[i].z, 0.0f, traffic[i].color, 0);
            }
        }
    }

    int braking = (pad->Buttons & PSP_CTRL_CIRCLE) != 0;
    draw_car_3d(player.x, player.y, player.z, player.heading + player.drift_angle, 0xFF222228, braking);

    sceGuFinish();
    sceGuSync(0, 0);
}

static void render_hud_2d(void) {
    sceGuStart(GU_DIRECT, dlist);
    sceGuDisable(GU_DEPTH_TEST);

    draw_rect_2d(10, 10, 140, 38, 0xAA141820);
    draw_rect_2d(10, 10, 4, 38, 0xFF33CCFF);

    draw_rect_2d(340, 10, 130, 56, 0xAA141820);
    float boost_w = (player.boost_fuel / 100.0f) * 116.0f;
    draw_rect_2d(347, 54, 116, 6, 0x55222222);
    draw_rect_2d(347, 54, boost_w, 6, 0xFF00AAFF);

    unsigned int drift_icon_col = (drift_lock || (fabsf(player.drift_angle) > 0.15f)) ? 0xFF00EEFF : 0x88CCCCCC;
    draw_rect_2d(12, 212, 24, 20, drift_icon_col);

    unsigned int cam_icon_col = (cam_mode == 2) ? 0xFFFFAA22 : 0x88EEEEEE;
    draw_rect_2d(42, 212, 24, 20, cam_icon_col);

    unsigned int tcs_icon_col = tcs_on ? 0xFF44DD66 : 0xFF3344FF;
    draw_rect_2d(72, 212, 24, 20, tcs_icon_col);

    unsigned int light_icon_col = lights_on ? 0xFFCCFFFF : 0x88666666;
    draw_rect_2d(102, 212, 24, 20, light_icon_col);

    if (mode == MODE_RACE) {
        draw_rect_2d(418, 120, 48, 92, 0x9910141A);
        draw_rect_2d(440, 128, 4, 76, 0x88FFFFFF);
        float py = 200.0f - (player.progress * 68.0f);
        draw_rect_2d(436, py, 12, 6, 0xFF00EEFF);
    }

    if (show_hints) {
        draw_rect_2d(10, 240, 460, 22, 0xAA0E1117);
    }

    sceGuEnable(GU_DEPTH_TEST);
    sceGuFinish();
    sceGuSync(0, 0);

    pspDebugScreenInit();
    pspDebugScreenSetXY(2, 1);
    pspDebugScreenPrintf("SCORE:%d  COINS:%d", player.score, player.coins);

    pspDebugScreenSetXY(43, 1);
    int kmh = (int)(fabsf(player.speed) * 4.2f);
    char gear_ch = (player.gear == -1) ? 'R' : ('0' + player.gear);
    pspDebugScreenPrintf("%3d KM/H [%c]", kmh, gear_ch);

    if (show_hints) {
        pspDebugScreenSetXY(2, 31);
        pspDebugScreenPrintf("R+TRI:CAM  U+SQR:DRIFT(%s)  D+TRI:LGT  L+SQR:TCS(%s)",
            drift_lock ? "ON" : "OFF", tcs_on ? "ON" : "OFF");
    }
}

static void render_menu_2d(void) {
    sceGuStart(GU_DIRECT, dlist);
    sceGuClearColor(0xFF181410);
    sceGuClear(GU_COLOR_BUFFER_BIT);

    const char *items[4] = {
        "1. HIGHWAY TRAFFIC (OVERPASS & TUNNEL)",
        "2. RACE & TRAFFIC (BOTS + MINIMAP)",
        "3. OPEN ROAM (FREE DRIFT & CITY)",
        "4. TOGGLE HINT BAR"
    };

    for (int i = 0; i < 4; i++) {
        unsigned int row_col = (menu_selection == i) ? 0xAA00AAFF : 0x66222630;
        draw_rect_2d(55, 85 + i * 32, 370, 24, row_col);
    }

    sceGuFinish();
    sceGuSync(0, 0);

    pspDebugScreenInit();
    pspDebugScreenSetXY(12, 4);
    pspDebugScreenPrintf("=== DREAM DRIFT 3D (PPSSPP) ===");

    for (int i = 0; i < 4; i++) {
        pspDebugScreenSetXY(8, 11 + i * 4);
        if (i == 3) {
            pspDebugScreenPrintf("%s [%s]", items[i], show_hints ? "ON" : "OFF");
        } else {
            pspDebugScreenPrintf("%s", items[i]);
        }
    }

    pspDebugScreenSetXY(8, 29);
    pspDebugScreenPrintf("X: GAS   O: BRAKE/REV   L: DRIFT   R: TURBO");
}

static void init_gu(void) {
    sceGuInit();
    sceGuStart(GU_DIRECT, dlist);
    sceGuDrawBuffer(GU_PSM_8888, (void*)0, BUF_WIDTH);
    sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, (void*)0x88000, BUF_WIDTH);
    sceGuDepthBuffer((void*)0x110000, BUF_WIDTH);
    sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
    sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
    sceGuDepthRange(0xc350, 0x2710);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuFrontFace(GU_CW);
    sceGuEnable(GU_CULL_FACE);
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

        if (state == STATE_MENU) {
            g_engine_freq = 62.0f;
            g_engine_amp = 0.08f;
            g_turbo_whine = 0.0f;
            g_drift_amount = 0.0f;

            if (pressed & PSP_CTRL_UP)   menu_selection = (menu_selection + 3) % 4;
            if (pressed & PSP_CTRL_DOWN) menu_selection = (menu_selection + 1) % 4;

            if (pressed & PSP_CTRL_CROSS) {
                if (menu_selection == 0) { reset_player(MODE_TRAFFIC);  state = STATE_PLAYING; }
                if (menu_selection == 1) { reset_player(MODE_RACE);     state = STATE_PLAYING; }
                if (menu_selection == 2) { reset_player(MODE_OPEN_ROAM);state = STATE_PLAYING; }
                if (menu_selection == 3) { show_hints = !show_hints; }
            }
            render_menu_2d();
        } else if (state == STATE_PLAYING) {
            handle_combos(&pad, &prev);
            update_car(&pad, dt);
            render_world_3d(&pad);
            render_hud_2d();

            if (pressed & PSP_CTRL_START) {
                state = STATE_PAUSED;
            }
        } else if (state == STATE_PAUSED) {
            g_engine_amp = 0.04f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad);
            render_hud_2d();

            pspDebugScreenSetXY(12, 11);
            pspDebugScreenPrintf("=== PAUSED / CONTROLS ===");
            pspDebugScreenSetXY(8, 14);
            pspDebugScreenPrintf("START: RESUME   SELECT: MAIN MENU");
            pspDebugScreenSetXY(8, 16);
            pspDebugScreenPrintf("RIGHT+TRIANGLE: CAMERA");
            pspDebugScreenSetXY(8, 17);
            pspDebugScreenPrintf("UP+SQUARE: DRIFT LOCK");
            pspDebugScreenSetXY(8, 18);
            pspDebugScreenPrintf("DOWN+TRIANGLE: HEADLIGHTS");
            pspDebugScreenSetXY(8, 19);
            pspDebugScreenPrintf("LEFT+SQUARE: TRACTION (TCS)");

            if (pressed & PSP_CTRL_START) state = STATE_PLAYING;
            if (pressed & PSP_CTRL_SELECT) state = STATE_MENU;
        } else if (state == STATE_GAMEOVER) {
            g_engine_amp = 0.05f;
            g_drift_amount = 0.0f;
            render_world_3d(&pad);
            pspDebugScreenInit();
            pspDebugScreenSetXY(13, 12);
            pspDebugScreenPrintf("=== STAGE COMPLETE ===");
            pspDebugScreenSetXY(13, 15);
            pspDebugScreenPrintf("SCORE: %d  COINS: %d", player.score, player.coins);
            pspDebugScreenSetXY(11, 18);
            pspDebugScreenPrintf("PRESS X FOR MENU");
            if (pressed & PSP_CTRL_CROSS) state = STATE_MENU;
        }

        prev = pad;
        sceDisplayWaitVblankStart();
    }

    return 0;
}
