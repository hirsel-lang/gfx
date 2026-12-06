/*
 * Input on a real macOS window, driven by synthesized CGEvents posted to the HID event tap (the CI
 * darwin-input job runs it on a hosted runner's GUI session). Each law states what Wayland sends
 * for the same input and checks that the Cocoa shim sends the same events through the public
 * hgfx_poll_input:
 *   - a pointer move gives EVENT_MOUSE_POS at the pointer's logical position from the surface's
 *     top-left corner;
 *   - typing `ab`, and Option-e then e on the US layout (a dead key), gives EVENT_TEXT_CHAR 'a',
 *     'b' and U+00E9, each after its key's EVENT_KEY_DOWN, and nothing for the dead key itself.
 */
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hgfx.h"

#define LOG_CAP 4096u

static void *g_ctx;
static HgfxInputEvent g_log[LOG_CAP];
static size_t g_count;

static const char *kind_name(uint32_t kind) {
    static const char *names[] = { "none", "close", "resize", "key_down", "key_up", "text",
                                   "button", "pos", "focus" };
    return kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "?";
}

static void dump_log(void) {
    for (size_t i = 0; i < g_count; ++i)
        fprintf(stderr, "  %4zu %-8s code %d value %d\n", i, kind_name(g_log[i].kind),
                (int32_t)g_log[i].code, (int32_t)g_log[i].value);
}

static void fail(const char *what) {
    fprintf(stderr, "FAIL: %s; events since the law started:\n", what);
    dump_log();
    exit(1);
}

static void poll_once(void) {
    HgfxInputEvent events[64];
    int32_t n = hgfx_poll_input(g_ctx, (uint8_t *)events, sizeof(events), NULL, 0u);
    if (n < 0) fail("hgfx_poll_input failed");
    for (int32_t i = 0; i < n && g_count < LOG_CAP; ++i) g_log[g_count++] = events[i];
}

/* Polls for `seconds`, or until done() holds. */
static int pump(double seconds, int (*done)(void)) {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:seconds];
    for (;;) {
        poll_once();
        if (done && done()) return 1;
        if ([deadline timeIntervalSinceNow] <= 0.0) return done ? done() : 1;
        usleep(5000);
    }
}

/* By kind, not by exact class: observing a window (KVO) gives it a subclass. */
static NSWindow *hgfx_window(void) {
    Class cls = objc_getClass("HgfxNSWindow");
    for (NSWindow *win in [NSApp windows])
        if (cls && [win isKindOfClass:cls]) return win;
    return nil;
}

/* A point in the window's content, in logical units from its top-left, as a CG global point. */
static CGPoint global_point(NSWindow *win, double x, double y) {
    NSRect content = [win contentRectForFrameRect:[win frame]];
    double main_h = NSMaxY([[[NSScreen screens] objectAtIndex:0] frame]);
    return CGPointMake(content.origin.x + x, main_h - NSMaxY(content) + y);
}

static void post(CGEventRef ev) {
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

static void move_to(CGPoint p) {
    post(CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, p, kCGMouseButtonLeft));
}

static void click_at(CGPoint p) {
    post(CGEventCreateMouseEvent(NULL, kCGEventLeftMouseDown, p, kCGMouseButtonLeft));
    post(CGEventCreateMouseEvent(NULL, kCGEventLeftMouseUp, p, kCGMouseButtonLeft));
}

static void key(CGKeyCode code, CGEventFlags flags) {
    CGEventRef down = CGEventCreateKeyboardEvent(NULL, code, true);
    CGEventRef up = CGEventCreateKeyboardEvent(NULL, code, false);
    CGEventSetFlags(down, flags);
    CGEventSetFlags(up, flags);
    post(down);
    post(up);
}

static int g_want_x, g_want_y;

static int at_wanted_position(void) {
    for (size_t i = g_count; i-- > 0;)
        if (g_log[i].kind == HGFX_EVENT_MOUSE_POS)
            return (int32_t)g_log[i].code == g_want_x && (int32_t)g_log[i].value == g_want_y;
    return 0;
}

static void law_pointer_position(NSWindow *win) {
    static const int points[][2] = { { 37, 41 }, { 211, 150 } };
    for (size_t k = 0; k < 2; ++k) {
        g_count = 0;
        g_want_x = points[k][0];
        g_want_y = points[k][1];
        move_to(global_point(win, g_want_x + 0.25, g_want_y + 0.25));
        if (!pump(3.0, at_wanted_position)) {
            char what[96];
            snprintf(what, sizeof(what), "a move to (%d, %d) gave no EVENT_MOUSE_POS there",
                     g_want_x, g_want_y);
            fail(what);
        }
    }
    printf("pointer position: moves to (37, 41) and (211, 150) arrived there\n");
}

static size_t g_texts_wanted;

static int have_texts(void) {
    size_t n = 0;
    for (size_t i = 0; i < g_count; ++i) n += g_log[i].kind == HGFX_EVENT_TEXT_CHAR;
    return n >= g_texts_wanted;
}

/* The text events of the log must be exactly `want`, each after a press of its key. */
static void expect_text(const uint32_t *want, const uint32_t *codes, size_t n, const char *what) {
    g_texts_wanted = n;
    pump(3.0, have_texts);
    pump(0.3, NULL); /* anything extra still in flight */
    size_t seen = 0;
    for (size_t i = 0; i < g_count; ++i) {
        if (g_log[i].kind != HGFX_EVENT_TEXT_CHAR) continue;
        if (seen >= n || g_log[i].value != want[seen] || g_log[i].code != codes[seen]) fail(what);
        int pressed = 0;
        for (size_t j = 0; j < i; ++j)
            pressed |= g_log[j].kind == HGFX_EVENT_KEY_DOWN && g_log[j].code == codes[seen];
        if (!pressed) fail(what);
        ++seen;
    }
    if (seen != n) fail(what);
}

static void law_text(void) {
    g_count = 0;
    key(kVK_ANSI_A, 0);
    key(kVK_ANSI_B, 0);
    const uint32_t ab[] = { 'a', 'b' }, ab_codes[] = { kVK_ANSI_A, kVK_ANSI_B };
    expect_text(ab, ab_codes, 2, "typing ab did not give the text 'a' 'b'");

    g_count = 0;
    key(kVK_ANSI_E, kCGEventFlagMaskAlternate); /* the US layout's acute dead key */
    key(kVK_ANSI_E, 0);
    const uint32_t e_acute[] = { 0xE9u }, e_codes[] = { kVK_ANSI_E };
    expect_text(e_acute, e_codes, 1, "Option-e then e did not give the one text U+00E9");
    printf("text: ab and the dead-key e-acute arrived as text\n");
}

static void print_session(NSWindow *win) {
    TISInputSourceRef source = TISCopyCurrentKeyboardInputSource();
    CFStringRef id = source ? TISGetInputSourceProperty(source, kTISPropertyInputSourceID) : NULL;
    char layout[128] = "?";
    if (id) CFStringGetCString(id, layout, sizeof(layout), kCFStringEncodingUTF8);
    if (source) CFRelease(source);
    uint32_t info[6] = { 0 };
    hgfx_get_surface_info(g_ctx, info, 6u);
    printf("post access %d, accessibility %d, layout %s, active %d, key %d, surface %ux%u at %u/120\n",
           (int)CGPreflightPostEventAccess(), (int)AXIsProcessTrusted(), layout,
           (int)[NSApp isActive], (int)[win isKeyWindow], info[0], info[1], info[2]);
}

static int window_is_key(void) {
    NSWindow *win = hgfx_window();
    return win && [win isKeyWindow] && [NSApp isActive];
}

int main(void) {
    @autoreleasepool {
        g_ctx = hgfx_create(480u, 320u, 0u, NULL, 0u, NULL, 0u);
        if (!g_ctx) fail("hgfx_create");
        NSWindow *win = hgfx_window();
        if (!win) fail("no HgfxNSWindow");
        pump(1.0, window_is_key);
        if (!window_is_key()) {
            click_at(global_point(win, 240.0, 160.0)); /* a click makes the window key */
            pump(3.0, window_is_key);
        }
        print_session(win);
        if (!window_is_key()) fail("the window never became key");
        pump(0.3, NULL);

        law_pointer_position(win);
        law_text();

        if (hgfx_destroy(g_ctx) != HGFX_OK) fail("hgfx_destroy");
    }
    printf("macOS driven input laws passed\n");
    return 0;
}
