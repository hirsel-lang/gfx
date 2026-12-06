/*
 * Clipboard text through the public API on the macOS backend (the CI darwin job runs it), checked
 * against another pasteboard client: text set through hgfx must read back through pbpaste, and
 * text written by pbcopy must read back through hgfx, byte for byte with non-ASCII included.
 * A buffer too small for the text must be told the full length.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx.h"

static const char SET[] = "clip h\xc3\xa9llo \xe2\x9c\x93 \xf0\x9f\x93\x8b";
static const char COPIED[] = "pb \xce\xbb \xe6\x97\xa5\xe6\x9c\xac";

static void expect(const char *what, const char *got, size_t len, const char *want) {
    if (len != strlen(want) || memcmp(got, want, len) != 0) {
        fprintf(stderr, "%s: %zu bytes \"%.*s\", expected \"%s\"\n", what, len, (int)len, got, want);
        exit(1);
    }
}

int main(void) {
    void *ctx = hgfx_create(320u, 200u, 0u, NULL, 0u, NULL, 0u);
    assert(ctx != NULL);

    assert(hgfx_set_clipboard_text(ctx, (const uint8_t *)SET, strlen(SET)) == HGFX_OK);
    FILE *paste = popen("LANG=en_US.UTF-8 pbpaste", "r");
    assert(paste != NULL);
    char buf[256];
    size_t len = fread(buf, 1u, sizeof(buf), paste);
    assert(pclose(paste) == 0);
    expect("pbpaste after hgfx_set_clipboard_text", buf, len, SET);

    FILE *copy = popen("LANG=en_US.UTF-8 pbcopy", "w");
    assert(copy != NULL);
    assert(fwrite(COPIED, 1u, strlen(COPIED), copy) == strlen(COPIED));
    assert(pclose(copy) == 0);
    uint64_t full = 0u;
    uint8_t small[4];
    assert(hgfx_get_clipboard_text(ctx, small, sizeof(small), &full, 1u) == HGFX_OK);
    assert(full == strlen(COPIED) && memcmp(small, COPIED, sizeof(small)) == 0);
    uint8_t out[256];
    assert(hgfx_get_clipboard_text(ctx, out, sizeof(out), &full, 1u) == HGFX_OK);
    expect("hgfx_get_clipboard_text after pbcopy", (const char *)out, (size_t)full, COPIED);

    assert(hgfx_destroy(ctx) == HGFX_OK);
    printf("macOS clipboard text through NSPasteboard passed\n");
    return 0;
}
