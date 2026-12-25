#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspaudiolib.h>
#include <math.h>
#include <string.h>

#include "car_mesh.h"

PSP_MODULE_INFO("DreamDrift3D", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define SCR_W 480
#define SCR_H 272

#define DLIST_WORDS 262144u          /* 1 MB بدل 2 MB */
static unsigned int __attribute__((aligned(16))) dlist[DLIST_WORDS];

static void *fb0  = (void *)0x00000;
static void *fb1  = (void *)0x44000;
static void *zbuf = (void *)0x88000;

   المدينة
#define CITY_BLOCKS 10
#define BLOCK_SIZE  40.0f
#define ROAD_W      12.0f
#define CITY_HALF   (CITY_BLOCKS * BLOCK_SIZE * 0.5f)

typedef struct {
    float x, z;      /* المركز */
    float hw, hd;    /* نصف العرض والعمق */
    float h;         /* الارتفاع */
    unsigned int col;
} Building;

#define MAX_BUILDINGS 256
static Building buildings[MAX_BUILDINGS];
static int building_count = 0;

static unsigned int rng_state = 12345u;
static unsigned int rng_next(void)
{
    rng_state = rng_state * 1103515245u + 12345u;
    return (rng_state >> 16) & 0x7FFFu;
}

static void build_city(void)
{
    building_count = 0;
    for (int bx = 0; bx < CITY_BLOCKS; bx++) {
        for (int bz = 0; bz < CITY_BLOCKS; bz++) {
            float cx = -CITY_HALF + (bx + 0.5f) * BLOCK_SIZE;
            float cz = -CITY_HALF + (bz + 0.5f) * BLOCK_SIZE;

            /* 1 إلى 3 مبانٍ داخل كل بلوك */
            int n = 1 + (int)(rng_next() % 3);
            for (int k = 0; k < n && building_count < MAX_BUILDINGS; k++) {
                float ox = ((float)(rng_next() % 100) / 100.0f - 0.5f) * 14.0f;
                float oz = ((float)(rng_next() % 100) / 100.0f -

---
Free trial: about 30 messages left.```c
float oz = ((float)(rng_next() % 100) / 100.0f - 0.5f) * 14.0f;
float hw = 4.0f + (float)(rng_next() % 6);
float hd = 4.0f + (float)(rng_next() % 6);
float h  = 8.0f + (float)(rng_next() % 40);

Building *b = &buildings[building_count++];
b->x = cx + ox;
b->z = cz + oz;
b->hw = hw;
b->hd = hd;
b->h  = h;

int g = 90 + (int)(rng_next() % 70);
b->col = 0xFF000000u | ((unsigned int)(g - 20) << 16)
| ((unsigned int)g << 8)
| (unsigned int)(g + 10);
}
}
}
}

/* ============================================================
حالة السيارة
============================================================ */
static float car_x = 0.0f, car_z = 0.0f;
static float car_yaw = 0.0f;          /* اتجاه السيارة (راديان) */
static float car_speed = 0.0f;        /* السرعة الأمامية (م/ث) */
static float car_steer = 0.0f;        /* زاوية التوجيه */
static float wheel_spin = 0.0f;
static float car_pitch = 0.0f, car_roll = 0.0f;

#define MAX_SPEED      38.0f
#define REV_SPEED     -12.0f
#define ACCEL          14.0f
#define BRAKE          26.0f
#define DRAG            0.55f
#define STEER_RATE      2.4f
#define STEER_MAX       0.55f
#define WHEELBASE       2.70f

/* ============================================================
الصوت — محرك ناعم بلا وشوشة
============================================================ */
static float g_phase = 0.0f;
static float g_smooth_freq = 60.0f;
static float g_smooth_amp  = 0.0f;
static float g_lp_noise = 0.0f;
static float g_turbo = 0.0f;
static float g_drift = 0.0f;
static unsigned int g_rand = 22222u;

static inline float fast_noise(void)
{
g_rand = g_rand * 1103515245u + 12345u;
return ((float)((g_rand >> 16) & 0x7FFF) / 16384.0f) - 1.0f;
}

static void audio_callback(void *buf, unsigned int reqn, void *pdata)
{
(void)pdata;
short *out = (short *)buf;
const float sr = 44100.0f;
const float PI2 = 6.2831853f;

float target_freq = 55.0f + fabsf(car_speed) * 4.2f;
float target_amp  = 0.10f + fabsf(car_speed) / MAX_SPEED * 0.22f;

for (unsigned int i = 0; i < reqn; i++) {
g_smooth_freq += (target_freq - g_smooth_freq) * 0.0008f;
g_smooth_amp  += (target_amp  - g_smooth_amp)  * 0.0008f;

g_phase += g_smooth_freq / sr;
if (g_phase >= 1.0f) g_phase -= 1.0f;

/* موجة أساسية + هارمونيك خفيف = صوت محرك مقبول */
float s1 = sinf(g_phase * PI2);
float s2 = sinf(g_phase * PI2 * 2.0f) * 0.35f;
float s3 = sinf(g_phase * PI2 * 3.0f) * 0.15f;
float eng = (s1 + s2 + s3) * 0.55f;

/* ضوضاء مفلترة (فلتر تمرير منخفض بسيط) */
float raw = fast_noise();
g_lp_noise += (raw - g_lp_noise) * 0.02f;

float turbo = g_lp_noise * g_turbo * 0.05f;
float screech = g_lp_noise * g_drift * 0.04f;

float s = (eng * g_smooth_amp + turbo + screech);
if (s > 0.55f) s = 0.55f;
if (s < -0.55f) s = -0.55f;

short smp = (short)(s * 32767.0f);
out[i * 2]     = smp;
out[i * 2 + 1] = smp;
}
}

التصادم مع المباني
static void resolve_collisions(void)
{
const float car_r = 1.1f;
for (int i = 0; i < building_count; i++) {
Building *b = &buildings[i];
float dx = car_x - b->x;
float dz = car_z - b->z;
float px = b->hw + car_r - fabsf(dx);
float pz = b->hd + car_r - fabsf(dz);

if (px > 0.0f && pz > 0.0f) {
if (px < pz) {
car_x += (dx > 0.0f) ? px : -px;
car_speed *= 0.55f;
} else {
car_z += (dz > 0.0f) ? pz : -pz;
car_speed *= 0.55f;
}
}
}

/* حدود المدينة */
float lim = CITY_HALF - 2.0f;
if (car_x >  lim) { car_x =  lim; car_speed *= 0.5f; }
if (car_x < -lim) { car_x = -lim; car_speed *= 0.5f; }
if (car_z >  lim) { car_z =  lim; car_speed *= 0.5f; }
if (car_z < -lim) { car_z = -lim; car_speed *= 0.5f; }
}

رسم المدينة
static void draw_ground(void)
{
unsigned int road = 0xFF3A3A40u;
unsigned int line = 0xFFD8D8C0u;
float s = CITY_HALF;

/* الأرض */
sceGuDrawArray(GU_TRIANGLE_FAN, CAR_VFMT, 0, NULL, (CarVertex[]){
{0,0,road, 0,1,0, -s,0,-s},
{0,0,road, 0,1,0,  s,0,-s},
{0,0,road, 0,1,0,  s,0, s},
{0,0,road, 0,1,0, -s,0, s}
});

/* خطوط الطرق */
for (int i = 0; i <= CITY_BLOCKS; i++) {
float p = -CITY_HALF + i * BLOCK_SIZE;
for (float t = -CITY_HALF; t < CITY_HALF; t += 6.0f) {
sceGuDrawArray(GU_TRIANGLE_FAN, CAR_VFMT, 0, NULL, (CarVertex[]){
{0,0,line, 0,1,0, p - 0.15f, 0.02f, t},
{0,0,line, 0,1,0, p + 0.15f, 0.02f, t},
{0,0,line, 0,1,0, p + 0.15f, 0.02f, t + 3.0f},
{0,0,line, 0,1,0, p - 0.15f, 0.02f, t + 3.0f}
});

---
Free trial: about 32 messages left.
