/*
 * Clipboard text, shared by the Vulkan and Metal backends. A window context goes to its
 * platform shim; a headless context (NULL window) uses one in-memory clipboard per process,
 * so laws and games run without a window system. Like every hgfx entry point, these run on
 * the process's initial thread.
 */
#include <stdlib.h>
#include <string.h>

#include "hgfx_internal.h"

static uint8_t *g_text;
static uint64_t g_len;
static int g_has_text;

int32_t hgfx_clipboard_set(HgfxWindow *win, const uint8_t *text, uint64_t len) {
    if (!text && len != 0u) return HGFX_ERR_INVALID_ARG;
    if (win) return hgfx_win_set_clipboard_text(win, text, len);
    uint8_t *copy = malloc(len ? len : 1u);
    if (!copy) return HGFX_ERR_OOM;
    if (len) memcpy(copy, text, len);
    free(g_text);
    g_text = copy;
    g_len = len;
    g_has_text = 1;
    return HGFX_OK;
}

int32_t hgfx_clipboard_get(HgfxWindow *win, uint8_t *out, uint64_t out_len,
                           uint64_t *len_out, uint64_t len_words) {
    if (!len_out || len_words < 1u || (!out && out_len != 0u)) return HGFX_ERR_INVALID_ARG;
    uint8_t *text = NULL;
    uint64_t len = 0u;
    if (win) {
        int32_t rc = hgfx_win_get_clipboard_text(win, &text, &len);
        if (rc != HGFX_OK) return rc;
    } else if (!g_has_text) {
        return HGFX_STATUS_NO_TEXT;
    }
    const uint8_t *src = win ? text : g_text;
    if (!win) len = g_len;
    if (len && out_len) memcpy(out, src, len < out_len ? len : out_len);
    len_out[0] = len;
    free(text);
    return HGFX_OK;
}
