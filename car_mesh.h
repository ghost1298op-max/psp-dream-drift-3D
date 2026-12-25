#ifndef CAR_MESH_H
#define CAR_MESH_H

#include <pspgu.h>
#include <pspgum.h>
#include <math.h>

/* ============================================================
   car_mesh.h — سيارة مبنية بالكود من صناديق وأسطوانات
   الوحدات: متر.  +Z = أمام السيارة،  +Y = فوق
   ============================================================ */

typedef struct {
    float u, v;
    unsigned int color;
    float nx, ny, nz;
    float x, y, z;
} CarVertex;

#define CAR_VFMT (GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_NORMAL_32BITF | GU_VERTEX_32BITF)

static CarVertex car_vbuf[8];

static inline unsigned int car_rgb(int r, int g, int b)
{
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return 0xFF000000u | ((unsigned int)r << 16) | ((unsigned int)g << 8) | (unsigned int)b;
}

/* وجه واحد (مثلثان) */
static void car_face(float ax,float ay,float az,
                     float bx,float by,float bz,
                     float cx,float cy,float cz,
                     float dx,float dy,float dz,
                     float nx,float ny,float nz, unsigned int col)
{
    CarVertex *v = car_vbuf;
    v[0].x=ax; v[0].y=ay; v[0].z=az;
    v[1].x=bx; v[1].y=by; v[1].z=bz;
    v[2].x=cx; v[2].y=cy; v[2].z=cz;
    v[3].x=ax; v[3].y=ay; v[3].z=az;
    v[4].x=cx; v[4].y=cy; v[4].z=cz;
    v[5].x=dx; v[5].y=dy; v[5].z=dz;
    for (int i = 0; i < 6; i++) {
        v[i].u = 0.0f; v[i].v = 0.0f;
        v[i].color = col;
        v[i].nx = nx; v[i].ny = ny; v[i].nz = nz;
    }
    sceGuDrawArray(GU_TRIANGLES, CAR_VFMT, 0, NULL, v);
}

/* صندوق: المركز (cx,cy,cz) والحجم (sx,sy,sz) */
void draw_box(float cx, float cy, float cz,
              float sx, float sy, float sz, unsigned int col)
{
    float hx = sx * 0.5f, hy = sy * 0.5f, hz = sz * 0.5f;
    float x0 = cx - hx, x1 = cx + hx;
    float y0 = cy - hy, y1 = cy + hy;
    float z0 = cz - hz, z1 = cz + hz;

    /* أمام */
    car_face(x0,y0,z1, x1,y0,z1, x1,y1,z1, x0,y1,z1,  0,0,1,  col);
    /* خلف */
    car_face(x1,y0,z0, x0,y0,z0, x0,y1,z0, x1,y1,z0,  0,0,-1, col);
    /* يسار */
    car_face(x0,y0,z0, x0,y0,z1, x0,y1,z1, x0,y1,z0, -1,0,0,  col);
    /* يمين */
    car_face(x1,y0,z1, x1,y0,z0, x1,y1,z0, x1,y1,z1,  1,0,0,  col);
    /* فوق */
    car_face(x0,y1,z1, x1,y1,z1, x1,y1,z0, x0,y1,z0,  0,1,0,  col);
    /* تحت */
    car_face(x0,y0,z0, x1,y0,z0, x1,y0,z1, x0,y0,z1,  0,-1,0, col);
}

/* أسطوانة محورها X (للعجلات) */
static void draw_cylinder_x(float r, float w, int seg, unsigned int col)
{
    float hw = w * 0.5f;
    for (int i = 0; i < seg; i++) {
        float a0 = (float)i * 2.0f * 3.14159265f / (float)seg;
        float a1 = (float)(i + 1) * 2.0f * 3.14159265f / (float)seg;
        float y0 = cosf(a0) * r, z0 = sinf(a0) * r;
        float y1 = cosf(a1) * r, z1 = sinf(a1) * r;
        float ny = cosf((a0 + a1) * 0.5f), nz = sinf((a0 + a1) * 0.5f);

        /* الجنب */
        car_face(-hw,y0,z0,  hw,y0,z0,  hw,y1,z1,  -hw,y1,z1,  0,ny,nz, col);
        /* الغطاء الأيسر */
        car_face(-hw,0,0,  -hw,y0,z0,  -hw,y1,z1,  -hw,0,0,  -1,0,0, col);
        /* الغطاء الأيمن */
        car_face( hw,0,0,   hw,y1,z1,  hw,y0,z0,   hw,0,0,   1,0,0, col);
    }
}

/* ============================================================
   رسم السيارة كاملة
   wheel_spin: زاوية دوران العجلة (راديان)
   body_col:   لون الهيكل
   ============================================================ */
void draw_car(float wheel_spin, unsigned int body_col)
{
    unsigned int dark   = car_rgb(28, 28, 32);
    unsigned int glass  = car_rgb(120, 170, 200);
    unsigned int chrome = car_rgb(190, 195, 205);
    unsigned int light  = car_rgb(255, 245, 200);
    unsigned int tail   = car_rgb(220, 30, 30);
    unsigned int tire   = car_rgb(22, 22, 24);
    unsigned int rim    = car_rgb(170, 175, 185);

    /* ---------- الهيكل ---------- */
    draw_box(0.0f, 0.55f,  0.00f, 1.85f, 0.50f, 4.20f, body_col); /* جسم رئيسي */
    draw_box(0.0f, 0.34f,  0.00f, 1.90f, 0.22f, 4.00f, dark);     /* تنورة سفلية */
    draw_box(0.0f, 0.86f,  1.35f, 1.75f, 0.14f, 1.30f, body_col); /* كبوت */
    draw_box(0.0f, 0.86f, -1.55f, 1.75f, 0.14f, 1.00f, body_col); /* صندوق خلفي */

    /* ---------- الكابينة ---------- */
    draw_box(0.0f, 1.12f, -0.15f, 1.60f, 0.52f, 2.10f, body_col);
    draw_box(0.0f, 1.40f, -0.15f, 1.50f, 0.08f, 1.90f, body_col); /* سقف */

    /* زجاج أمامي مائل */
    sceGumPushMatrix();
    sceGumTranslate(0.0f, 1.15f, 0.95f);
    sceGumRotateX(-0.55f);
    draw_box(0.0f, 0.0f, 0.0f, 1.50f, 0.06f, 0.95f, glass);
    sceGumPopMatrix();

    /* زجاج خلفي مائل */
    sceGumPushMatrix();
    sceGumTranslate(0.0f, 1.15f, -1.25f);
    sceGumRotateX(0.55f);
    draw_box(0.0f, 0.0f, 0.0f, 1.50f, 0.06f, 0.85f, glass);
    sceGumPopMatrix();

    /* زجاج جانبي */
    draw_box( 0.81f, 1.15f, -0.15f, 0.04f, 0.40f, 1.80f, glass);
    draw_box(-0.81f, 1.15f, -0.15f, 0.04f, 0.40f, 1.80f, glass);

    /* ---------- المصدات ---------- */
    draw_box(0.0f, 0.50f,  2.15f, 1.90f, 0.30f, 0.20f, dark);
    draw_box(0.0f, 0.50f, -2.15f, 1.90f, 0.30f, 0.20f, dark);

    /* ---------- الأضواء ---------- */
    draw_box( 0.65f, 0.78f,  2.12f, 0.40f, 0.16f, 0.10f, light);
    draw_box(-0.65f, 0.78f,  2.12f, 0.40f, 0.16f, 0.10f, light);
    draw_box( 0.65f, 0.80f, -2.12f, 0.40f, 0.14f, 0.10f, tail);
    draw_box(-0.65f, 0.80f, -2.12f, 0.40f, 0.14f, 0.10f, tail);

    /* ---------- المرايا ---------- */
    draw_box( 0.95f, 1.05f, 0.75f, 0.18f, 0.10f, 0.12f, body_col);
    draw_box(-0.95f, 1.05f, 0.75f, 0.18f, 0.10f, 0.12f, body_col);

    /* ---------- الجناح الخلفي ---------- */
    draw_box(0.0f, 1.05f, -2.05f, 1.50f, 0.06f, 0.30f, dark);
    draw_box( 0.60f, 0.95f, -2.05f, 0.08f, 0.20f, 0.20f, dark);
    draw_box(-0.60f, 0.95f, -2.05f, 0.08f, 0.20f, 0.20f, dark);

    /* ---------- العادم ---------- */
    sceGumPushMatrix();
    sceGumTranslate( 0.45f, 0.30f, -2.20f);
    draw_cylinder_x(0.06f, 0.20f, 8, chrome);
    sceGumPopMatrix();
    sceGumPushMatrix();
    sceGumTranslate(-0.45f, 0.30f, -2.20f);
    draw_cylinder_x(0.06f, 0.20f, 8, chrome);
    sceGumPopMatrix();

    /* ---------- العجلات ---------- */
    float wx[4] = { 0.88f, -0.88f,  0.88f, -0.88f };
    float wz[4] = { 1.35f,  1.35f, -1.35f, -1.35f };

    for (int i = 0; i < 4; i++) {
        sceGumPushMatrix();
        sceGumTranslate(wx[i], 0.34f, wz[i]);
        sceGumRotateX(wheel_spin);
        draw_cylinder_x(0.34f, 0.24f, 12, tire);
        draw_cylinder_x(0.20f, 0.26f, 12, rim);
        sceGumPopMatrix();
    }
}

#endif
