#include "hgfx.h"
#include "hgfx_abi.h"

/* The ABI section stores exactly the declaration bytes, without a NUL. */
#if defined(__clang__)
#pragma clang diagnostic push
#if __has_warning("-Wunterminated-string-initialization")
#pragma clang diagnostic ignored "-Wunterminated-string-initialization"
#endif
#endif
HIRSEL_ABI_TEXT
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

int32_t hgfx_validation_counts(void *ctx, uint64_t *out, uint64_t out_len) {
    if (!ctx || !out || out_len < 4u) return HGFX_ERR_INVALID_ARG;
    return HGFX_ERR_UNSUPPORTED;
}
