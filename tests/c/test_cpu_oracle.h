#ifndef HGFX_TEST_CPU_ORACLE_H
#define HGFX_TEST_CPU_ORACLE_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hgfx.h"
#include "hgfx_cmd.h"

/*
 * Independent C99 CPU software rasterizer and wire-encoder oracle for Quad8
 * voxel scenes and the 17-opcode command stream. Used by both Linux Vulkan and
 * macOS Metal tests.
 */

typedef struct {
    uint32_t word0;
    uint32_t word1;
} OracleQuad8;

typedef struct {
    float    aabb_min[3];
    uint32_t quad_offset;
    float    aabb_max[3];
    uint32_t quad_count_and_dir;
    int32_t  chunk_origin[3];
    uint32_t flags;
} OracleBlockDesc;

typedef struct {
    float    planes[6][4];
    float    cam_pos[4];
    uint32_t block_count;
    uint32_t pad[3];
} OracleCullUniforms;

typedef struct {
    uint32_t visible_buf_id;
    uint32_t quad_pool_buf_id;
    uint32_t camera_ubo_buf_id;
    uint32_t camera_ubo_offset;
    float    sun_dir[3];
    float    ambient_scale;
} OracleVoxelPush;

typedef struct {
    uint32_t blocks_buf_id;
    uint32_t cull_ubo_buf_id;
    uint32_t visible_buf_id;
    uint32_t indirect_buf_id;
    uint32_t block_count;
    uint32_t pad[3];
} OracleCullPush;

static inline OracleQuad8 oracle_pack_quad8(
    uint32_t x, uint32_t y, uint32_t z,
    uint32_t w, uint32_t h, uint32_t dir,
    uint32_t ao0, uint32_t ao1, uint32_t ao2, uint32_t ao3,
    uint32_t mat_id, uint32_t sky_vis)
{
    OracleQuad8 q;
    q.word0 = (x & 31u)
            | ((y & 31u) << 5)
            | ((z & 31u) << 10)
            | (((w - 1u) & 31u) << 15)
            | (((h - 1u) & 31u) << 20)
            | ((dir & 7u) << 25);
    q.word1 = (ao0 & 3u)
            | ((ao1 & 3u) << 2)
            | ((ao2 & 3u) << 4)
            | ((ao3 & 3u) << 6)
            | ((mat_id & 4095u) << 8)
            | ((sky_vis & 15u) << 20);
    return q;
}

static inline void oracle_albedo(uint32_t mat_id, float out[3]) {
    switch (mat_id & 7u) {
        case 1u: out[0] = 0.85f; out[1] = 0.20f; out[2] = 0.20f; break;
        case 2u: out[0] = 0.20f; out[1] = 0.75f; out[2] = 0.30f; break;
        case 3u: out[0] = 0.20f; out[1] = 0.40f; out[2] = 0.85f; break;
        case 4u: out[0] = 0.85f; out[1] = 0.75f; out[2] = 0.25f; break;
        case 5u: out[0] = 0.75f; out[1] = 0.75f; out[2] = 0.78f; break;
        case 6u: out[0] = 0.60f; out[1] = 0.35f; out[2] = 0.20f; break;
        case 7u: out[0] = 0.85f; out[1] = 0.30f; out[2] = 0.80f; break;
        default: out[0] = 0.50f; out[1] = 0.50f; out[2] = 0.50f; break;
    }
}

static inline float oracle_clamp01(float x) {
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

/* Column-major orthographic projection mapping [l,r]x[b,t]x[n,f] -> NDC [-1,1]x[-1,1]x[0,1] */
static inline void oracle_mat4_ortho(
    float l, float r, float b, float t, float n, float f, float out[16])
{
    memset(out, 0, 16 * sizeof(float));
    out[0]  = 2.0f / (r - l);
    out[5]  = 2.0f / (t - b);
    out[10] = 1.0f / (f - n);
    out[12] = -(r + l) / (r - l);
    out[13] = -(t + b) / (t - b);
    out[14] = -n / (f - n);
    out[15] = 1.0f;
}

/* Column-major perspective projection (right-handed, looking down -Z, depth [0,1]) */
static inline void oracle_mat4_mul_vec4(const float m[16], const float v[4], float out[4]) {
    for (int row = 0; row < 4; ++row) {
        out[row] = m[0 * 4 + row] * v[0]
                 + m[1 * 4 + row] * v[1]
                 + m[2 * 4 + row] * v[2]
                 + m[3 * 4 + row] * v[3];
    }
}

static inline void oracle_unpack_corner(
    OracleQuad8 q, const int32_t origin[3], uint32_t local_corner,
    float pos[3], float normal[3], float *out_ao, uint32_t *out_mat, float *out_sky)
{
    uint32_t x   =  q.word0        & 31u;
    uint32_t y   = (q.word0 >>  5) & 31u;
    uint32_t z   = (q.word0 >> 10) & 31u;
    uint32_t w   = ((q.word0 >> 15) & 31u) + 1u;
    uint32_t h   = ((q.word0 >> 20) & 31u) + 1u;
    uint32_t dir = (q.word0 >> 25) & 7u;

    uint32_t ao0 =  q.word1        & 3u;
    uint32_t ao1 = (q.word1 >>  2) & 3u;
    uint32_t ao2 = (q.word1 >>  4) & 3u;
    uint32_t ao3 = (q.word1 >>  6) & 3u;
    *out_mat = (q.word1 >> 8) & 4095u;
    *out_sky = (float)((q.word1 >> 20) & 15u) / 15.0f;

    uint32_t flip = ((ao0 + ao2) < (ao1 + ao3)) ? 1u : 0u;
    uint32_t c = (local_corner + flip) & 3u;

    float u = (c == 1u || c == 2u) ? (float)w : 0.0f;
    float v = (c == 2u || c == 3u) ? (float)h : 0.0f;
    uint32_t aov = (c == 0u) ? ao0 : ((c == 1u) ? ao1 : ((c == 2u) ? ao2 : ao3));
    *out_ao = 0.25f + 0.25f * (float)aov;

    float bx = (float)origin[0] + (float)x;
    float by = (float)origin[1] + (float)y;
    float bz = (float)origin[2] + (float)z;

    if (dir == 0u) {
        normal[0] = 0; normal[1] = 1; normal[2] = 0;
        pos[0] = bx + u; pos[1] = by + 1.0f; pos[2] = bz + v;
    } else if (dir == 1u) {
        normal[0] = 0; normal[1] = -1; normal[2] = 0;
        pos[0] = bx + u; pos[1] = by; pos[2] = bz + (float)h - v;
    } else if (dir == 2u) {
        normal[0] = 1; normal[1] = 0; normal[2] = 0;
        pos[0] = bx + 1.0f; pos[1] = by + v; pos[2] = bz + u;
    } else if (dir == 3u) {
        normal[0] = -1; normal[1] = 0; normal[2] = 0;
        pos[0] = bx; pos[1] = by + v; pos[2] = bz + (float)w - u;
    } else if (dir == 4u) {
        normal[0] = 0; normal[1] = 0; normal[2] = 1;
        pos[0] = bx + u; pos[1] = by + v; pos[2] = bz + 1.0f;
    } else {
        normal[0] = 0; normal[1] = 0; normal[2] = -1;
        pos[0] = bx + (float)w - u; pos[1] = by + v; pos[2] = bz;
    }
}

static inline float oracle_edge(float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

/*
 * Independent C99 software rasterizer for Quad8 quads (1x sample, depth LEQ,
 * Y-up NDC matching Metal 3 and Vulkan 1.3 with negative viewport height).
 */
static inline void oracle_rasterize_quads(
    const OracleQuad8 *quads, uint32_t quad_count, const int32_t origin[3],
    const float view_proj[16], const float sun_dir[3], float ambient_scale,
    const float clear_rgba[4],
    uint32_t width, uint32_t height, uint8_t *rgba_out)
{
    float *zbuf = (float *)malloc((size_t)width * (size_t)height * sizeof(float));
    uint8_t cr = (uint8_t)lroundf(oracle_clamp01(clear_rgba[0]) * 255.0f);
    uint8_t cg = (uint8_t)lroundf(oracle_clamp01(clear_rgba[1]) * 255.0f);
    uint8_t cb = (uint8_t)lroundf(oracle_clamp01(clear_rgba[2]) * 255.0f);
    uint8_t ca = (uint8_t)lroundf(oracle_clamp01(clear_rgba[3]) * 255.0f);
    for (uint32_t i = 0; i < width * height; ++i) {
        rgba_out[i * 4 + 0] = cr;
        rgba_out[i * 4 + 1] = cg;
        rgba_out[i * 4 + 2] = cb;
        rgba_out[i * 4 + 3] = ca;
        zbuf[i] = 1.0f;
    }

    float slen = sqrtf(sun_dir[0] * sun_dir[0] + sun_dir[1] * sun_dir[1] + sun_dir[2] * sun_dir[2]);
    float sn[3] = { sun_dir[0] / slen, sun_dir[1] / slen, sun_dir[2] / slen };
    static const uint32_t kIdx[6] = { 0, 1, 2, 0, 2, 3 };

    for (uint32_t qi = 0; qi < quad_count; ++qi) {
        float sx[4], sy[4], sz[4], col[4][3];
        for (uint32_t ci = 0; ci < 4; ++ci) {
            float pos[3], nrm[3], ao, sky;
            uint32_t mat_id;
            oracle_unpack_corner(quads[qi], origin, ci, pos, nrm, &ao, &mat_id, &sky);
            float v4[4] = { pos[0], pos[1], pos[2], 1.0f };
            float clip[4];
            oracle_mat4_mul_vec4(view_proj, v4, clip);
            float invw = 1.0f / clip[3];
            float ndcx = clip[0] * invw;
            float ndcy = clip[1] * invw;
            float ndcz = clip[2] * invw;
            /* Y-up NDC: ndcy = +1 -> py = 0, ndcy = -1 -> py = height */
            sx[ci] = (ndcx * 0.5f + 0.5f) * (float)width;
            sy[ci] = (0.5f - ndcy * 0.5f) * (float)height;
            sz[ci] = ndcz;

            float alb[3];
            oracle_albedo(mat_id, alb);
            float ndotl = nrm[0] * sn[0] + nrm[1] * sn[1] + nrm[2] * sn[2];
            if (ndotl < 0.0f) ndotl = 0.0f;
            float light = (ambient_scale * (0.5f + 0.5f * sky) + 0.65f * ndotl) * ao;
            col[ci][0] = oracle_clamp01(alb[0] * light);
            col[ci][1] = oracle_clamp01(alb[1] * light);
            col[ci][2] = oracle_clamp01(alb[2] * light);
        }

        for (uint32_t tri = 0; tri < 2; ++tri) {
            uint32_t i0 = kIdx[tri * 3 + 0];
            uint32_t i1 = kIdx[tri * 3 + 1];
            uint32_t i2 = kIdx[tri * 3 + 2];
            float area = oracle_edge(sx[i0], sy[i0], sx[i1], sy[i1], sx[i2], sy[i2]);
            if (fabsf(area) < 1e-6f) continue;

            float minx = fminf(sx[i0], fminf(sx[i1], sx[i2]));
            float maxx = fmaxf(sx[i0], fmaxf(sx[i1], sx[i2]));
            float miny = fminf(sy[i0], fminf(sy[i1], sy[i2]));
            float maxy = fmaxf(sy[i0], fmaxf(sy[i1], sy[i2]));
            int x0 = (int)floorf(minx); if (x0 < 0) x0 = 0;
            int y0 = (int)floorf(miny); if (y0 < 0) y0 = 0;
            int x1 = (int)ceilf(maxx);  if (x1 > (int)width)  x1 = (int)width;
            int y1 = (int)ceilf(maxy);  if (y1 > (int)height) y1 = (int)height;

            float sign = area > 0.0f ? 1.0f : -1.0f;
            float inv_area = 1.0f / area;

            for (int py = y0; py < y1; ++py) {
                for (int px = x0; px < x1; ++px) {
                    float fx = (float)px + 0.5f;
                    float fy = (float)py + 0.5f;
                    float e0 = oracle_edge(sx[i1], sy[i1], sx[i2], sy[i2], fx, fy);
                    float e1 = oracle_edge(sx[i2], sy[i2], sx[i0], sy[i0], fx, fy);
                    float e2 = oracle_edge(sx[i0], sy[i0], sx[i1], sy[i1], fx, fy);
                    if (e0 * sign >= 0.0f && e1 * sign >= 0.0f && e2 * sign >= 0.0f) {
                        float w0 = e0 * inv_area;
                        float w1 = e1 * inv_area;
                        float w2 = e2 * inv_area;
                        float z = w0 * sz[i0] + w1 * sz[i1] + w2 * sz[i2];
                        uint32_t pidx = (uint32_t)py * width + (uint32_t)px;
                        if (z >= 0.0f && z <= zbuf[pidx]) {
                            zbuf[pidx] = z;
                            float r = w0 * col[i0][0] + w1 * col[i1][0] + w2 * col[i2][0];
                            float g = w0 * col[i0][1] + w1 * col[i1][1] + w2 * col[i2][1];
                            float b = w0 * col[i0][2] + w1 * col[i1][2] + w2 * col[i2][2];
                            rgba_out[pidx * 4 + 0] = (uint8_t)lroundf(oracle_clamp01(r) * 255.0f);
                            rgba_out[pidx * 4 + 1] = (uint8_t)lroundf(oracle_clamp01(g) * 255.0f);
                            rgba_out[pidx * 4 + 2] = (uint8_t)lroundf(oracle_clamp01(b) * 255.0f);
                            rgba_out[pidx * 4 + 3] = 255u;
                        }
                    }
                }
            }
        }
    }
    free(zbuf);
}

/* Wire encoder helper for tests & benchmarks (exact §2 little-endian layout) */
typedef struct {
    uint8_t *buf;
    size_t   len;
    size_t   cap;
} OracleCmdBuf;

static inline void cmd_init(OracleCmdBuf *b, size_t cap) {
    b->buf = (uint8_t *)malloc(cap);
    b->len = 0;
    b->cap = cap;
}
static inline void cmd_reset(OracleCmdBuf *b) { b->len = 0; }
static inline void cmd_free(OracleCmdBuf *b) { free(b->buf); b->buf = NULL; b->len = b->cap = 0; }

static inline void cmd_u16(OracleCmdBuf *b, uint16_t v) {
    b->buf[b->len++] = (uint8_t)(v & 0xFFu);
    b->buf[b->len++] = (uint8_t)((v >> 8) & 0xFFu);
}
static inline void cmd_u32(OracleCmdBuf *b, uint32_t v) {
    b->buf[b->len++] = (uint8_t)(v & 0xFFu);
    b->buf[b->len++] = (uint8_t)((v >> 8) & 0xFFu);
    b->buf[b->len++] = (uint8_t)((v >> 16) & 0xFFu);
    b->buf[b->len++] = (uint8_t)((v >> 24) & 0xFFu);
}
static inline void cmd_u64(OracleCmdBuf *b, uint64_t v) {
    cmd_u32(b, (uint32_t)(v & 0xFFFFFFFFu));
    cmd_u32(b, (uint32_t)(v >> 32));
}
static inline void cmd_f32(OracleCmdBuf *b, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    cmd_u32(b, u);
}

static inline void cmd_barrier(OracleCmdBuf *b, uint32_t flags) {
    cmd_u16(b, HGFX_OP_BARRIER); cmd_u16(b, 24u);
    cmd_u32(b, flags); cmd_u32(b, 0u); cmd_u32(b, 0u); cmd_u32(b, 0u); cmd_u32(b, 0u);
}
static inline void cmd_fill_zero(OracleCmdBuf *b, uint32_t buf_id, uint64_t off, uint64_t size) {
    cmd_u16(b, HGFX_OP_FILL_ZERO); cmd_u16(b, 24u);
    cmd_u32(b, buf_id); cmd_u64(b, off); cmd_u64(b, size);
}
static inline void cmd_bind_compute(OracleCmdBuf *b, uint32_t pso_id) {
    cmd_u16(b, HGFX_OP_BIND_COMPUTE); cmd_u16(b, 8u); cmd_u32(b, pso_id);
}
static inline void cmd_bind_graphics(OracleCmdBuf *b, uint32_t pso_id) {
    cmd_u16(b, HGFX_OP_BIND_GRAPHICS); cmd_u16(b, 8u); cmd_u32(b, pso_id);
}
static inline void cmd_push_const(OracleCmdBuf *b, uint16_t stage_mask, uint8_t off, const void *data, uint8_t len) {
    uint16_t pkt = (uint16_t)((8u + len + 7u) & ~7u);
    cmd_u16(b, HGFX_OP_PUSH_CONST); cmd_u16(b, pkt);
    cmd_u16(b, stage_mask);
    b->buf[b->len++] = off;
    b->buf[b->len++] = len;
    memcpy(b->buf + b->len, data, len);
    b->len += len;
    while (b->len & 7u) b->buf[b->len++] = 0u;
}
static inline void cmd_dispatch(OracleCmdBuf *b, uint32_t gx, uint32_t gy, uint32_t gz) {
    cmd_u16(b, HGFX_OP_DISPATCH); cmd_u16(b, 16u);
    cmd_u32(b, gx); cmd_u32(b, gy); cmd_u32(b, gz);
}
static inline void cmd_begin_render(
    OracleCmdBuf *b, uint32_t color_id, uint32_t resolve_id, uint32_t depth_id,
    uint32_t flags, const float clear_rgba[4], float clear_depth, uint16_t w, uint16_t h)
{
    cmd_u16(b, HGFX_OP_BEGIN_RENDER); cmd_u16(b, 48u);
    cmd_u32(b, color_id); cmd_u32(b, resolve_id); cmd_u32(b, depth_id); cmd_u32(b, flags);
    cmd_f32(b, clear_rgba[0]); cmd_f32(b, clear_rgba[1]); cmd_f32(b, clear_rgba[2]); cmd_f32(b, clear_rgba[3]);
    cmd_f32(b, clear_depth); cmd_u16(b, w); cmd_u16(b, h);
    cmd_u32(b, 0u);
}
static inline void cmd_set_viewport_scissor(OracleCmdBuf *b, uint32_t w, uint32_t h) {
    cmd_u16(b, HGFX_OP_SET_DYNAMIC_STATE); cmd_u16(b, 48u);
    cmd_u32(b, HGFX_DYN_VIEWPORT | HGFX_DYN_SCISSOR | HGFX_DYN_CULL_MODE);
    cmd_f32(b, 0.0f); cmd_f32(b, 0.0f); cmd_f32(b, (float)w); cmd_f32(b, (float)h);
    cmd_u32(b, 0u); cmd_u32(b, 0u); cmd_u32(b, w); cmd_u32(b, h);
    cmd_u32(b, 0u); /* cull = none, ccw */
    cmd_f32(b, 0.0f);
}
static inline void cmd_bind_index(OracleCmdBuf *b, uint32_t buf_id, uint64_t off, uint32_t idx_type) {
    cmd_u16(b, HGFX_OP_BIND_INDEX); cmd_u16(b, 24u);
    cmd_u32(b, buf_id); cmd_u64(b, off); cmd_u32(b, idx_type); cmd_u32(b, 0u);
}
static inline void cmd_draw_indexed_indirect(OracleCmdBuf *b, uint32_t buf_id, uint64_t off, uint32_t count, uint32_t stride) {
    cmd_u16(b, HGFX_OP_DRAW_INDEXED_INDIRECT); cmd_u16(b, 24u);
    cmd_u32(b, buf_id); cmd_u64(b, off); cmd_u32(b, count); cmd_u32(b, stride);
}
static inline void cmd_draw_indexed_indirect_count(
    OracleCmdBuf *b, uint32_t draw_buf_id, uint64_t draw_off,
    uint32_t count_buf_id, uint32_t max_count, uint64_t count_off, uint32_t stride)
{
    cmd_u16(b, HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT); cmd_u16(b, 40u);
    cmd_u32(b, draw_buf_id); cmd_u64(b, draw_off);
    cmd_u32(b, count_buf_id); cmd_u32(b, max_count);
    cmd_u64(b, count_off); cmd_u32(b, stride); cmd_u32(b, 0u);
}
static inline void cmd_end_render(OracleCmdBuf *b) {
    cmd_u16(b, HGFX_OP_END_RENDER); cmd_u16(b, 8u); cmd_u32(b, 0u);
}
static inline void cmd_copy_tex_to_buf(
    OracleCmdBuf *b, uint32_t tex_id, uint32_t buf_id, uint64_t off, uint32_t w, uint32_t h)
{
    cmd_u16(b, HGFX_OP_COPY_TEXTURE_TO_BUFFER); cmd_u16(b, 32u);
    cmd_u32(b, tex_id); cmd_u32(b, buf_id); cmd_u32(b, 0u);
    cmd_u64(b, off); cmd_u32(b, w); cmd_u32(b, h);
}

static inline uint8_t *oracle_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return NULL; }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

#endif /* HGFX_TEST_CPU_ORACLE_H */
