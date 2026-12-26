#ifndef HGFX_SCATTER_H
#define HGFX_SCATTER_H

/* Included after the backend's HgfxBuffer and HgfxContext definitions. */
void *hgfx_create_scatter_buffer(void *handle, uint64_t size, uint32_t usage,
    uint64_t slot, uint64_t *identity, uint64_t identity_len)
{
    HgfxContext *ctx = handle;
    if (!ctx || !size || slot >= HGFX_FRAMES_IN_FLIGHT || !identity || identity_len < 2 ||
        (usage & HGFX_USAGE_DEVICE_ONLY)) return NULL;

    /* A bindless id can be reused after a buffer is dropped. Tokens never repeat. */
    static _Atomic uint64_t serial;
    uint64_t last = atomic_load_explicit(&serial, memory_order_relaxed);
    do {
        if (last == UINT64_MAX) return NULL;
    } while (!atomic_compare_exchange_weak_explicit(&serial, &last, last + 1,
                 memory_order_relaxed, memory_order_relaxed));

    HgfxBuffer *buf = hgfx_create_buffer(ctx, size, usage | HGFX_USAGE_HOST_RING);
    if (!buf) return NULL;
    if (!buf->mapped) {
        hgfx_destroy_buffer(buf);
        return NULL;
    }
    buf->scatter_slot = (uint32_t)slot;
    buf->scatter_token = last + 1;
    identity[0] = buf->slot_id;
    identity[1] = buf->scatter_token;
    return buf;
}

int32_t hgfx_upload_scatter(void *handle, uint64_t frame_id, const uint64_t *spans, uint64_t spans_len,
    const uint8_t *a, uint64_t a_len, const uint8_t *b, uint64_t b_len,
    const uint8_t *c, uint64_t c_len, const uint32_t *words, uint64_t words_len)
{
    HgfxContext *ctx = handle;
    if (!ctx || !ctx->frame_active || ctx->frame_encoded || frame_id != ctx->pacer.frame_id ||
        (!spans && spans_len) || spans_len % 6 || spans_len > 6 * HGFX_SCATTER_MAX_SPANS ||
        words_len > SIZE_MAX / sizeof(*words)) return HGFX_ERR_INVALID_ARG;

    const uint8_t *sources[] = {a, b, c, (const uint8_t *)words};
    const uint64_t lengths[] = {a_len, b_len, c_len, words_len};
    struct Copy {
        uint8_t *dst;
        const uint8_t *src;
        size_t size;
    } copies[HGFX_SCATTER_MAX_SPANS];
    unsigned n = 0;
    for (uint64_t i = 0; i < spans_len; i += 6) {
        uint64_t id = spans[i], token = spans[i + 1], off = spans[i + 2];
        uint64_t source = spans[i + 3], first = spans[i + 4], count = spans[i + 5];
        if (id >= HGFX_MAX_BUFFERS || !token || source >= 4) return HGFX_ERR_INVALID_ARG;
        HgfxBuffer *buf = ctx->buffers[id];
        size_t width = source == 3 ? sizeof(*words) : 1;
        if (!buf || buf->ctx != ctx || buf->scatter_token != token ||
            buf->scatter_slot != ctx->frame_slot || !buf->mapped ||
            !(buf->usage_flags & HGFX_USAGE_HOST_RING) || (buf->usage_flags & HGFX_USAGE_DEVICE_ONLY) ||
            off > buf->size || count > (buf->size - off) / width ||
            first > lengths[source] || count > lengths[source] - first ||
            (!sources[source] && count)) return HGFX_ERR_INVALID_ARG;
        if (!count) continue;
        copies[n++] = (struct Copy){(uint8_t *)buf->mapped + off, sources[source] + first * width,
                                     count * width};
    }
    for (unsigned i = 0; i < n; ++i) {
        memcpy(copies[i].dst, copies[i].src, copies[i].size);
    }
    return HGFX_OK;
}

#endif
