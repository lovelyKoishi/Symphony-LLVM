#include <stdint.h>
#include "symphony.h"

/* ============================================================================
 * Interactive 3D Shaded Cube for Symphony (160x120 Pixel32, Double-Buffered)
 * Uses mmiort.so [0xFFFF0020..0xFFFF0060) hardware f32 FPU + libm (sinf/cosf).
 *
 * Controls:
 *   - Left-click & drag : rotate cube freely
 *   - Mouse scroll      : zoom in / out
 *   - Right-click       : toggle gentle auto-spin
 * ============================================================================ */

/* mmiort MMIO registers */
#define RT_MAGIC  (*(volatile uint32_t *)0xFFFF0020u)
#define RT_CMD    (*(volatile uint32_t *)0xFFFF0024u)
#define RT_ARG0   (*(volatile uint32_t *)0xFFFF0030u)
#define RT_ARG1   (*(volatile uint32_t *)0xFFFF0034u)
#define RT_RES0   (*(volatile uint32_t *)0xFFFF0050u)

#define RT_OP_FADD  0x01u
#define RT_OP_FSUB  0x02u
#define RT_OP_FMUL  0x03u
#define RT_OP_FDIV  0x04u
#define RT_OP_FSQRT 0x80u
#define RT_OP_FSIN  0x82u
#define RT_OP_FCOS  0x84u

/* Raw IEEE-754 f32 stored in uint32_t (avoids any soft-float runtime dependency). */
typedef uint32_t f32;

static inline f32 f_add(f32 a, f32 b) { RT_ARG0 = a; RT_ARG1 = b; RT_CMD = RT_OP_FADD; return RT_RES0; }
static inline f32 f_sub(f32 a, f32 b) { RT_ARG0 = a; RT_ARG1 = b; RT_CMD = RT_OP_FSUB; return RT_RES0; }
static inline f32 f_mul(f32 a, f32 b) { RT_ARG0 = a; RT_ARG1 = b; RT_CMD = RT_OP_FMUL; return RT_RES0; }
static inline f32 f_div(f32 a, f32 b) { RT_ARG0 = a; RT_ARG1 = b; RT_CMD = RT_OP_FDIV; return RT_RES0; }
static inline f32 f_sin(f32 a)        { RT_ARG0 = a; RT_CMD = RT_OP_FSIN; return RT_RES0; }
static inline f32 f_cos(f32 a)        { RT_ARG0 = a; RT_CMD = RT_OP_FCOS; return RT_RES0; }
static inline f32 f_neg(f32 a)        { return a ^ 0x80000000u; }

/* Exact integer -> IEEE-754 f32 */
static f32 i32_to_f32(int32_t v) {
    if (v == 0) return 0u;
    uint32_t sign = 0;
    uint32_t u;
    if (v < 0) { sign = 0x80000000u; u = (uint32_t)(-v); }
    else       { u = (uint32_t)v; }
    int32_t exp = 127 + 23;
    while (u >= (1u << 24)) { u >>= 1; exp++; }
    while (u <  (1u << 23)) { u <<= 1; exp--; }
    return sign | ((uint32_t)exp << 23) | (u & 0x7FFFFFu);
}

/* IEEE-754 f32 -> truncated int32_t (for screen coordinates / shading) */
static int32_t f32_to_i32(f32 bits) {
    uint32_t sign = bits >> 31;
    int32_t exp = (int32_t)((bits >> 23) & 0xFFu) - 127;
    if (exp < 0) return 0;
    if (exp > 30) return sign ? -2147483647 : 2147483647;
    uint32_t mant = (bits & 0x7FFFFFu) | (1u << 23);
    uint32_t mag = (exp >= 23) ? (mant << (uint32_t)(exp - 23))
                               : (mant >> (uint32_t)(23 - exp));
    return sign ? -(int32_t)mag : (int32_t)mag;
}

/* Screen: 160 x 120 Pixel32 (RES_PARAM = 39 -> 4*40 x 3*40) */
enum {
    RES_PARAM = 39,
    W = 160,
    H = 120,
    PIXELS = W * H,
    BG_COLOR = 0x0010141Eu,
};

static volatile uint32_t fb0[PIXELS];
static volatile uint32_t fb1[PIXELS];

static void clear_buf(volatile uint32_t *buf) {
    for (uint32_t i = 0; i < PIXELS; ++i) {
        buf[i] = BG_COLOR;
    }
}

static inline void put_px(volatile uint32_t *buf, int32_t x, int32_t y, uint32_t col) {
    if ((uint32_t)x < (uint32_t)W && (uint32_t)y < (uint32_t)H) {
        buf[(uint32_t)y * W + (uint32_t)x] = col;
    }
}

/* Bresenham line */
static void draw_line(volatile uint32_t *buf, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                      uint32_t col) {
    int32_t dx = x1 - x0; if (dx < 0) dx = -dx;
    int32_t dy = y1 - y0; if (dy < 0) dy = -dy;
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx - dy;
    for (;;) {
        put_px(buf, x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = err << 1;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

/* Half-space integer triangle rasterizer (bounding box + edge functions) */
static void fill_tri(volatile uint32_t *buf,
                     int32_t x0, int32_t y0,
                     int32_t x1, int32_t y1,
                     int32_t x2, int32_t y2,
                     uint32_t col) {
    int32_t area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0) return;
    if (area < 0) {
        int32_t tx = x1; x1 = x2; x2 = tx;
        int32_t ty = y1; y1 = y2; y2 = ty;
    }

    int32_t minx = x0; if (x1 < minx) minx = x1; if (x2 < minx) minx = x2;
    int32_t maxx = x0; if (x1 > maxx) maxx = x1; if (x2 > maxx) maxx = x2;
    int32_t miny = y0; if (y1 < miny) miny = y1; if (y2 < miny) miny = y2;
    int32_t maxy = y0; if (y1 > maxy) maxy = y1; if (y2 > maxy) maxy = y2;

    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= W) maxx = W - 1;
    if (maxy >= H) maxy = H - 1;

    int32_t dx01 = y0 - y1, dy01 = x1 - x0;
    int32_t dx12 = y1 - y2, dy12 = x2 - x1;
    int32_t dx20 = y2 - y0, dy20 = x0 - x2;

    int32_t w0_row = (x2 - x1) * (miny - y1) - (y2 - y1) * (minx - x1);
    int32_t w1_row = (x0 - x2) * (miny - y2) - (y0 - y2) * (minx - x2);
    int32_t w2_row = (x1 - x0) * (miny - y0) - (y1 - y0) * (minx - x0);

    for (int32_t y = miny; y <= maxy; ++y) {
        int32_t w0 = w0_row;
        int32_t w1 = w1_row;
        int32_t w2 = w2_row;
        volatile uint32_t *row_ptr = buf + (uint32_t)y * W;
        for (int32_t x = minx; x <= maxx; ++x) {
            if ((w0 | w1 | w2) >= 0) {
                row_ptr[x] = col;
            }
            w0 += dx12;
            w1 += dx20;
            w2 += dx01;
        }
        w0_row += dy12;
        w1_row += dy20;
        w2_row += dy01;
    }
}

static uint32_t shade_rgb(uint32_t rgb, int32_t bright256) {
    if (bright256 < 48)  bright256 = 48;
    if (bright256 > 255) bright256 = 255;
    uint32_t b = (uint32_t)bright256;
    uint32_t r = (((rgb >> 16) & 0xFFu) * b) >> 8;
    uint32_t g = (((rgb >> 8)  & 0xFFu) * b) >> 8;
    uint32_t bl = ((rgb        & 0xFFu) * b) >> 8;
    return (r << 16) | (g << 8) | bl;
}

/* Unit cube vertices: (+/-1, +/-1, +/-1) */
static const int8_t VX[8] = { -1,  1,  1, -1, -1,  1,  1, -1 };
static const int8_t VY[8] = { -1, -1,  1,  1, -1, -1,  1,  1 };
static const int8_t VZ[8] = { -1, -1, -1, -1,  1,  1,  1,  1 };

/* 6 faces (CCW outward when viewed from outside) */
static const uint8_t FACES[6][4] = {
    { 4, 5, 6, 7 }, /* +Z front  */
    { 1, 0, 3, 2 }, /* -Z back   */
    { 5, 1, 2, 6 }, /* +X right  */
    { 0, 4, 7, 3 }, /* -X left   */
    { 7, 6, 2, 3 }, /* +Y bottom */
    { 0, 1, 5, 4 }, /* -Y top    */
};

/* Outward face normals */
static const int8_t NX[6] = {  0,  0,  1, -1,  0,  0 };
static const int8_t NY[6] = {  0,  0,  0,  0,  1, -1 };
static const int8_t NZ[6] = {  1, -1,  0,  0,  0,  0 };

/* Vibrant face base colors */
static const uint32_t FACE_COL[6] = {
    0x00FF5964u, /* coral red  */
    0x0035A7FFu, /* sky blue   */
    0x00FFE74Cu, /* amber gold */
    0x0038E54Du, /* emerald    */
    0x00B983FFu, /* violet     */
    0x0000F5D4u, /* mint cyan  */
};

/* IEEE-754 constants */
#define F32_ONE      0x3F800000u /* 1.0f   */
#define F32_ZERO     0x00000000u /* 0.0f   */
#define F32_SENS     0x3CF5C28Fu /* 0.03f  (radians per mouse pixel) */
#define F32_SPIN_Y   0x3C23D70Au /* 0.01f  */
#define F32_SPIN_X   0x3BA3D70Au /* 0.005f */
#define F32_ZOOM_STEP 0x3E99999Au /* 0.3f  */
#define F32_Z_MIN    0x40200000u /* 2.5f   */
#define F32_Z_MAX    0x41000000u /* 8.0f   */
#define F32_FOV      0x430C0000u /* 140.0f */
#define F32_LIGHT_X  0x3EC00000u /*  0.375f */
#define F32_LIGHT_Y  0xBEF00000u /* -0.46875f */
#define F32_LIGHT_Z  0x3F4CCCCDu /*  0.8f  */
#define F32_180      0x43340000u /* 180.0f */
#define F32_75       0x42960000u /*  75.0f */

int main(void) {
    symphony_screen(0, SYMPHONY_PIXEL32);
    symphony_screen(2, RES_PARAM);
    symphony_screen(1, (uintptr_t)fb0);

    symphony_set_events(
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_RIGHT_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_SCROLL_UP) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_SCROLL_DOWN) |
        SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_MOVE));

    f32 yaw   = 0x3F000000u; /* 0.5f */
    f32 pitch = 0x3ECCCCCDu; /* 0.4f */
    f32 cam_z = 0x40800000u; /* 4.0f */

    uint32_t dragging = 0;
    uint32_t auto_spin = 1;
    int32_t last_mx = 0, last_my = 0;
    uint32_t cur_buf = 0;

    int32_t px[8], py[8];

    for (;;) {
        /* 1. Drain all queued mouse events */
        for (;;) {
            uint32_t ev = symphony_read_event();
            uint32_t type = SYMPHONY_EVENT_TYPE(ev);
            if (type == SYMPHONY_EVENT_NONE) break;

            int32_t mx = (int32_t)SYMPHONY_EVENT_MOUSE_X(ev);
            int32_t my = (int32_t)SYMPHONY_EVENT_MOUSE_Y(ev);

            if (type == SYMPHONY_EVENT_MOUSE_LEFT_DOWN) {
                dragging = 1;
                last_mx = mx;
                last_my = my;
            } else if (type == SYMPHONY_EVENT_MOUSE_LEFT_UP) {
                dragging = 0;
            } else if (type == SYMPHONY_EVENT_MOUSE_RIGHT_DOWN) {
                auto_spin ^= 1u;
            } else if (type == SYMPHONY_EVENT_MOUSE_SCROLL_UP) {
                f32 nz = f_sub(cam_z, F32_ZOOM_STEP);
                if (f32_to_i32(f_sub(nz, F32_Z_MIN)) >= 0) cam_z = nz;
            } else if (type == SYMPHONY_EVENT_MOUSE_SCROLL_DOWN) {
                f32 nz = f_add(cam_z, F32_ZOOM_STEP);
                if (f32_to_i32(f_sub(F32_Z_MAX, nz)) >= 0) cam_z = nz;
            } else if (type == SYMPHONY_EVENT_MOUSE_MOVE && dragging) {
                int32_t dx = mx - last_mx;
                int32_t dy = my - last_my;
                last_mx = mx;
                last_my = my;
                yaw   = f_add(yaw,   f_mul(i32_to_f32(dx), F32_SENS));
                pitch = f_add(pitch, f_mul(i32_to_f32(dy), F32_SENS));
            }
        }

        if (!dragging && auto_spin) {
            yaw   = f_add(yaw,   F32_SPIN_Y);
            pitch = f_add(pitch, F32_SPIN_X);
        }

        /* 2. Rotation matrix terms via mmiort hardware sinf/cosf */
        f32 sy = f_sin(yaw),   cy = f_cos(yaw);
        f32 sp = f_sin(pitch), cp = f_cos(pitch);

        /* 3. Transform & perspective-project 8 vertices */
        for (uint32_t i = 0; i < 8; ++i) {
            f32 x = i32_to_f32(VX[i]);
            f32 y = i32_to_f32(VY[i]);
            f32 z = i32_to_f32(VZ[i]);

            /* Rotate around Y (yaw) */
            f32 x1 = f_add(f_mul(x, cy), f_mul(z, sy));
            f32 z1 = f_sub(f_mul(z, cy), f_mul(x, sy));

            /* Rotate around X (pitch) */
            f32 y2 = f_sub(f_mul(y, cp), f_mul(z1, sp));
            f32 z2 = f_add(f_mul(y, sp), f_mul(z1, cp));

            f32 inv_z = f_div(F32_FOV, f_sub(cam_z, z2));
            px[i] = (W / 2) + f32_to_i32(f_mul(x1, inv_z));
            py[i] = (H / 2) + f32_to_i32(f_mul(y2, inv_z));
        }

        /* 4. Render into back buffer */
        volatile uint32_t *back = cur_buf ? fb0 : fb1;
        clear_buf(back);

        for (uint32_t f = 0; f < 6; ++f) {
            uint32_t i0 = FACES[f][0], i1 = FACES[f][1], i2 = FACES[f][2], i3 = FACES[f][3];
            int32_t x0 = px[i0], y0 = py[i0];
            int32_t x1 = px[i1], y1 = py[i1];
            int32_t x2 = px[i2], y2 = py[i2];
            int32_t x3 = px[i3], y3 = py[i3];

            /* 2D signed area backface culling */
            int32_t cross = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
            if (cross <= 0) continue;

            /* Rotate face normal for directional lighting */
            f32 nx = i32_to_f32(NX[f]);
            f32 ny = i32_to_f32(NY[f]);
            f32 nz = i32_to_f32(NZ[f]);

            f32 nx1 = f_add(f_mul(nx, cy), f_mul(nz, sy));
            f32 nz1 = f_sub(f_mul(nz, cy), f_mul(nx, sy));
            f32 ny2 = f_sub(f_mul(ny, cp), f_mul(nz1, sp));
            f32 nz2 = f_add(f_mul(ny, sp), f_mul(nz1, cp));

            f32 dot = f_add(f_add(f_mul(nx1, F32_LIGHT_X), f_mul(ny2, F32_LIGHT_Y)),
                            f_mul(nz2, F32_LIGHT_Z));
            int32_t bright = f32_to_i32(f_add(f_mul(dot, F32_180), F32_75));
            uint32_t col = shade_rgb(FACE_COL[f], bright);

            fill_tri(back, x0, y0, x1, y1, x2, y2, col);
            fill_tri(back, x0, y0, x2, y2, x3, y3, col);

            /* Crisp white wireframe outline */
            draw_line(back, x0, y0, x1, y1, 0x00FFFFFFu);
            draw_line(back, x1, y1, x2, y2, 0x00FFFFFFu);
            draw_line(back, x2, y2, x3, y3, 0x00FFFFFFu);
            draw_line(back, x3, y3, x0, y0, 0x00FFFFFFu);
        }

        /* 5. Present back buffer (tear-free double buffering) */
        symphony_screen(1, (uintptr_t)back);
        cur_buf ^= 1u;

        /* Cap at ~60 FPS using hardware nanosecond timer (~16 ms per frame) */
        uint32_t t0 = symphony_time_low();
        while ((uint32_t)(symphony_time_low() - t0) < 16000000u) {
        }
    }
    return 0;
}
