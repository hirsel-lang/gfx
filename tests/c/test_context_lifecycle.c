#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx.h"

static uint8_t *read_file(const char *path, uint64_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return NULL; }
    fclose(f);
    *out_len = (uint64_t)sz;
    return buf;
}

static int ends_with(const char *s, const char *suffix) {
    size_t sl = strlen(s), sufl = strlen(suffix);
    return sl >= sufl && strcmp(s + (sl - sufl), suffix) == 0;
}

int main(int argc, char **argv) {
    const char *shader_arg = (argc > 1 && argv[1][0] != '\0') ? argv[1] : NULL;
    int is_metallib = shader_arg && ends_with(shader_arg, ".metallib");
    uint8_t *lib_blob = NULL, *cs_spv = NULL, *vs_spv = NULL, *fs_spv = NULL;
    uint64_t lib_len = 0, cs_len = 0, vs_len = 0, fs_len = 0;

    if (shader_arg && is_metallib) {
        lib_blob = read_file(shader_arg, &lib_len);
        assert(lib_blob != NULL);
    } else if (shader_arg) {
        char path[512];
        snprintf(path, sizeof(path), "%s/voxel_cull.spv", shader_arg);
        cs_spv = read_file(path, &cs_len);
        assert(cs_spv != NULL);
        snprintf(path, sizeof(path), "%s/ui_vs.spv", shader_arg);
        vs_spv = read_file(path, &vs_len);
        assert(vs_spv != NULL);
        snprintf(path, sizeof(path), "%s/ui_fs.spv", shader_arg);
        fs_spv = read_file(path, &fs_len);
        assert(fs_spv != NULL);
    }

    /* 1. Out-of-order teardown: context released before child buffers, texture, and pipelines */
    HgfxContext *ctx = hgfx_create(16, 16, HGFX_FLAG_HEADLESS, NULL, 0, NULL, 0);
    assert(ctx != NULL);

    HgfxBuffer *first = hgfx_create_buffer(ctx, 32, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *last = hgfx_create_buffer(ctx, 64, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    const uint32_t tex_desc[] = {16, 16, 1, 1, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT, 1};
    HgfxTexture *texture = hgfx_create_texture(ctx, tex_desc, sizeof(tex_desc) / sizeof(tex_desc[0]));
    assert(first != NULL && last != NULL && texture != NULL);

    HgfxPipeline *cs_pso = NULL;
    HgfxPipeline *gfx_pso = NULL;
    if (is_metallib) {
        assert(hgfx_load_shader_library(ctx, lib_blob, lib_len) == HGFX_OK);
        const uint32_t cs_spec[] = {1};
        const char *cs_name = "cs_voxel_cull";
        cs_pso = hgfx_create_compute_pipeline(ctx, (const uint8_t *)cs_name, strlen(cs_name), cs_spec, 1, 32);
        const char *vs_name = "vs_ui";
        const char *fs_name = "fs_ui";
        const uint32_t gfx_desc[] = {
            2, HGFX_FORMAT_RGBA8_UNORM, 0, 1, 0, 128,
            (uint32_t)strlen(vs_name), (uint32_t)strlen(fs_name)
        };
        gfx_pso = hgfx_create_graphics_pipeline(
            ctx, (const uint8_t *)vs_name, strlen(vs_name),
            (const uint8_t *)fs_name, strlen(fs_name), gfx_desc, 8);
        assert(cs_pso != NULL && gfx_pso != NULL);
    } else if (shader_arg) {
        const uint32_t cs_spec[] = {1};
        cs_pso = hgfx_create_compute_pipeline(ctx, cs_spv, cs_len, cs_spec, 1, 128);
        const uint32_t gfx_desc[] = {2, HGFX_FORMAT_RGBA8_UNORM, 0, 1, 0, 128, 0, 0};
        gfx_pso = hgfx_create_graphics_pipeline(ctx, vs_spv, vs_len, fs_spv, fs_len, gfx_desc, 8);
        assert(cs_pso != NULL && gfx_pso != NULL);
    }

    assert(hgfx_destroy(ctx) == HGFX_OK);
    assert(hgfx_destroy_buffer(first) == HGFX_OK);
    assert(hgfx_destroy_texture(texture) == HGFX_OK);
    if (cs_pso) assert(hgfx_destroy_pipeline(cs_pso) == HGFX_OK);
    if (gfx_pso) assert(hgfx_destroy_pipeline(gfx_pso) == HGFX_OK);
    assert(hgfx_destroy_buffer(last) == HGFX_OK);

    /* 2. Normal teardown: child handles released before context */
    HgfxContext *ctx2 = hgfx_create(16, 16, HGFX_FLAG_HEADLESS, NULL, 0, NULL, 0);
    assert(ctx2 != NULL);
    HgfxBuffer *buf2 = hgfx_create_buffer(ctx2, 32, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxTexture *tex2 = hgfx_create_texture(ctx2, tex_desc, sizeof(tex_desc) / sizeof(tex_desc[0]));
    assert(buf2 != NULL && tex2 != NULL);
    assert(hgfx_destroy_texture(tex2) == HGFX_OK);
    assert(hgfx_destroy_buffer(buf2) == HGFX_OK);
    assert(hgfx_destroy(ctx2) == HGFX_OK);

    free(lib_blob);
    free(cs_spv);
    free(vs_spv);
    free(fs_spv);
    puts("PASS: child buffers, texture, and pipelines release cleanly before and after context release");
    return 0;
}
