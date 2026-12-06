/*
 * Input on a real macOS window, driven by synthesized CGEvents posted to the HID event tap (the CI
 * darwin-input job runs it on a hosted runner's GUI session). Each law states what Wayland sends
 * for the same input and checks that the Cocoa shim sends the same events through the public
 * hgfx_poll_input:
 *   - a pointer move gives EVENT_MOUSE_POS at the pointer's logical position from the surface's
 *     top-left corner;
 *   - typing `ab`, and Option-e then e on the US layout (a dead key), gives EVENT_TEXT_CHAR 'a',
 *     'b' and U+00E9, each after its key's EVENT_KEY_DOWN, and nothing for the dead key itself;
 *   - another window becoming key gives EVENT_FOCUS 0, and the gfx window becoming key again
 *     gives EVENT_FOCUS 1 (wl_keyboard leave and enter);
 *   - a change of the surface size makes frame_begin return HGFX_STATUS_RESIZED exactly once;
 *   - after the green button's full screen, a windowed placement leaves full screen and gives
 *     the window the asked size;
 *   - a wheel turned down and right adds positive wheel_y and wheel_x (wl_pointer.axis);
 *   - a Command key event carrying only the generic Command flag is a press and its release;
 *   - Command-Q is a close request (EVENT_CLOSE), not a key press.
 */
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <IOKit/hidsystem/IOLLEvent.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hgfx.h"
#include "hgfx_display_layout.h"

#define LOG_CAP 4096u

static void *g_ctx;
static HgfxInputEvent g_log[LOG_CAP];
static size_t g_count;
static int64_t g_wheel_x, g_wheel_y; /* wheel fp16 summed over every poll */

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
    int64_t raw[6] = { 0 };
    int32_t n = hgfx_poll_input(g_ctx, (uint8_t *)events, sizeof(events), raw, 6u);
    if (n < 0) fail("hgfx_poll_input failed");
    g_wheel_x += raw[2];
    g_wheel_y += raw[3];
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

static int g_want_kind, g_want_value;

static int saw_wanted(void) {
    for (size_t i = 0; i < g_count; ++i)
        if (g_log[i].kind == (uint16_t)g_want_kind && (int)g_log[i].value == g_want_value) return 1;
    return 0;
}

static void law_focus(NSWindow *win) {
    NSWindow *other = [[NSWindow alloc] initWithContentRect:NSMakeRect(600.0, 400.0, 200.0, 120.0)
                                                  styleMask:NSWindowStyleMaskTitled
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    [other setReleasedWhenClosed:NO];
    g_count = 0;
    g_want_kind = HGFX_EVENT_FOCUS;
    g_want_value = 0;
    [other makeKeyAndOrderFront:nil];
    if (!pump(3.0, saw_wanted)) fail("another window becoming key gave no EVENT_FOCUS 0");
    g_count = 0;
    g_want_value = 1;
    [win makeKeyAndOrderFront:nil];
    if (!pump(3.0, saw_wanted)) fail("the window becoming key again gave no EVENT_FOCUS 1");
    [other close];
    [other release];
    pump(0.3, NULL);
    printf("focus: another key window gave focus 0, the window again gave focus 1\n");
}

/* Ends a begun frame with an empty command stream. */
static void end_frame(void) {
    if (hgfx_frame_encode(g_ctx, NULL, 0u) != HGFX_OK) fail("hgfx_frame_encode");
    if (hgfx_frame_latch_and_submit(g_ctx, NULL, 0u, NULL, 0u) != HGFX_OK)
        fail("hgfx_frame_latch_and_submit");
}

static int32_t begin(void) {
    uint64_t timing[7];
    poll_once();
    return hgfx_frame_begin(g_ctx, timing, 7u);
}

static void law_resized_once(NSWindow *win) {
    g_count = 0;
    int32_t rc = begin();
    if (rc != HGFX_OK) {
        fprintf(stderr, "first frame_begin: %d\n", rc);
        fail("frame_begin before any resize was not OK");
    }
    end_frame();
    [win setContentSize:NSMakeSize(360.0, 240.0)];
    pump(0.3, NULL);
    int32_t first = begin();
    if (first == HGFX_OK) end_frame();
    int32_t second = begin();
    if (second == HGFX_OK) end_frame();
    printf("frame_begin after a resize: %d, then %d\n", first, second);
    if (first != HGFX_STATUS_RESIZED || second != HGFX_OK)
        fail("a resize did not make frame_begin return RESIZED exactly once");
    printf("resize: frame_begin returned RESIZED once, then OK\n");
}

static int in_fullscreen(void) {
    return ([hgfx_window() styleMask] & NSWindowStyleMaskFullScreen) != 0;
}

static int out_of_fullscreen(void) {
    return !in_fullscreen();
}

static int g_want_w, g_want_h;

static int resized_to_wanted(void) {
    for (size_t i = g_count; i-- > 0;)
        if (g_log[i].kind == HGFX_EVENT_RESIZE)
            return (int)g_log[i].code == g_want_w && (int)g_log[i].value == g_want_h &&
                   out_of_fullscreen();
    return 0;
}

/* Placed during the enter animation (the style gains NSWindowStyleMaskFullScreen as it starts)
 * and again once fully in, the window must end windowed at the asked size and stay there. */
static void law_green_button(NSWindow *win) {
    uint32_t info[6] = { 0 };
    hgfx_get_surface_info(g_ctx, info, 6u);
    static const struct { double wait; uint32_t w, h; } cases[] = {
        { 0.0, 400u, 300u }, { 3.0, 420u, 280u } };
    for (size_t k = 0; k < 2; ++k) {
        [win toggleFullScreen:nil]; /* what the green button and ctrl-cmd-f do */
        if (!pump(6.0, in_fullscreen)) fail("the window did not enter full screen");
        pump(cases[k].wait, NULL);
        g_count = 0;
        g_want_w = (int)((cases[k].w * info[2] + 60u) / 120u);
        g_want_h = (int)((cases[k].h * info[2] + 60u) / 120u);
        int32_t rc = hgfx_set_window_placement(g_ctx, HGFX_PLACE_WINDOWED, CGMainDisplayID(),
                                               cases[k].w, cases[k].h, 0u);
        if (rc != HGFX_OK) fail("a windowed placement in full screen was refused");
        if (!pump(8.0, resized_to_wanted)) {
            NSRect c = [win contentRectForFrameRect:[win frame]];
            fprintf(stderr, "in full screen %d, content %.0fx%.0f\n", in_fullscreen(),
                    c.size.width, c.size.height);
            fail("a windowed placement in full screen did not leave it at the asked size");
        }
        pump(1.5, NULL);
        if (!resized_to_wanted()) fail("the window did not stay at the placed size");
        printf("full screen: placed %.1f s after entering, left it with a %dx%d surface\n",
               cases[k].wait, g_want_w, g_want_h);
    }
}

static void law_wheel(NSWindow *win) {
    __block int inverted = -1;
    __block double appkit_y = 0.0;
    id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskScrollWheel
                                                       handler:^NSEvent *(NSEvent *ev) {
        inverted = [ev isDirectionInvertedFromDevice];
        appkit_y = [ev scrollingDeltaY];
        return ev;
    }];
    move_to(global_point(win, 100.0, 100.0));
    pump(0.3, NULL);
    g_wheel_x = g_wheel_y = 0;
    /* CGEventCreateScrollWheelEvent: positive is up and left, so -3 is down and right. */
    post(CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitLine, 2, -3, -3));
    pump(1.0, NULL);
    [NSEvent removeMonitor:monitor];
    printf("wheel: wheel_x %lld wheel_y %lld (fp16), AppKit dy %.2f, inverted %d\n",
           (long long)g_wheel_x, (long long)g_wheel_y, appkit_y, inverted);
    /* With natural scrolling the system turns the deltas around, as libinput does on Wayland. */
    int sign = inverted == 1 ? -1 : 1;
    if (g_wheel_y * sign <= 0 || g_wheel_x * sign <= 0)
        fail("a wheel turned down and right did not add positive wheel_y and wheel_x");
}

/* Posted to the application queue, not the HID tap, so the flags arrive exactly as written:
 * the window server would add the device (sided) bits back. */
static void flags_changed(CGKeyCode code, CGEventFlags flags) {
    CGEventRef cg = CGEventCreateKeyboardEvent(NULL, code, true);
    CGEventSetType(cg, kCGEventFlagsChanged);
    CGEventSetFlags(cg, flags);
    NSEvent *ev = [NSEvent eventWithCGEvent:cg];
    CFRelease(cg);
    if (!ev || [ev type] != NSEventTypeFlagsChanged) fail("could not make a FlagsChanged event");
    [NSApp postEvent:ev atStart:NO];
}

static int have_key_up(void) {
    for (size_t i = 0; i < g_count; ++i)
        if (g_log[i].kind == HGFX_EVENT_KEY_UP && g_log[i].code == kVK_Command) return 1;
    return 0;
}

static void law_generic_modifier(void) {
    __block unsigned long long seen_flags = ~0ull;
    id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskFlagsChanged
                                                       handler:^NSEvent *(NSEvent *ev) {
        if (seen_flags == ~0ull) seen_flags = [ev modifierFlags];
        return ev;
    }];
    g_count = 0;
    flags_changed(kVK_Command, kCGEventFlagMaskCommand); /* no device (sided) bit */
    flags_changed(kVK_Command, 0);
    pump(2.0, have_key_up);
    [NSEvent removeMonitor:monitor];
    printf("generic modifier: AppKit flags 0x%llx\n", seen_flags);
    if (seen_flags != ~0ull && (seen_flags & (NX_DEVICELCMDKEYMASK | NX_DEVICERCMDKEYMASK)))
        fail("the Command event carried a sided bit, so the generic flag was not tested");
    size_t seen = 0;
    for (size_t i = 0; i < g_count; ++i) {
        HgfxInputEvent e = g_log[i];
        if ((e.kind != HGFX_EVENT_KEY_DOWN && e.kind != HGFX_EVENT_KEY_UP) || e.code != kVK_Command)
            continue;
        if (seen >= 2 || e.kind != (seen == 0 ? HGFX_EVENT_KEY_DOWN : HGFX_EVENT_KEY_UP)) seen = 9;
        else ++seen;
    }
    if (seen != 2) fail("Command with only the generic flag was not one press and one release");
}

static int have_close(void) {
    for (size_t i = 0; i < g_count; ++i)
        if (g_log[i].kind == HGFX_EVENT_CLOSE) return 1;
    return 0;
}

static void print_menu(void) {
    NSMenu *bar = [NSApp mainMenu];
    printf("main menu: %ld items, delegate %s\n", bar ? (long)[bar numberOfItems] : -1L,
           [NSApp delegate] ? object_getClassName([NSApp delegate]) : "none");
    for (NSMenuItem *top in [bar itemArray])
        for (NSMenuItem *item in [[top submenu] itemArray])
            printf("  %s: key '%s' mask 0x%lx action %s\n", [[item title] UTF8String],
                   [[item keyEquivalent] UTF8String], (unsigned long)[item keyEquivalentModifierMask],
                   [item action] ? sel_getName([item action]) : "-");
}

static void law_quit_is_close(void) {
    print_menu();
    __block unsigned long long key_flags = ~0ull;
    id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                       handler:^NSEvent *(NSEvent *ev) {
        if (key_flags == ~0ull) key_flags = [ev modifierFlags];
        return ev;
    }];
    g_count = 0;
    key(kVK_ANSI_Q, kCGEventFlagMaskCommand);
    int closed = pump(3.0, have_close);
    [NSEvent removeMonitor:monitor];
    printf("Command-Q key-down flags 0x%llx\n", key_flags);
    if (!closed) fail("Command-Q gave no EVENT_CLOSE");
    pump(0.3, NULL);
    for (size_t i = 0; i < g_count; ++i)
        if ((g_log[i].kind == HGFX_EVENT_KEY_DOWN || g_log[i].kind == HGFX_EVENT_KEY_UP ||
             g_log[i].kind == HGFX_EVENT_TEXT_CHAR) && g_log[i].code == kVK_ANSI_Q)
            fail("Command-Q also arrived as the Q key");
    printf("quit: Command-Q arrived as EVENT_CLOSE only\n");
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
    setvbuf(stdout, NULL, _IONBF, 0);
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
        law_focus(win);
        law_resized_once(win);
        law_wheel(win);
        law_generic_modifier();
        law_green_button(win);
        law_quit_is_close();

        if (hgfx_destroy(g_ctx) != HGFX_OK) fail("hgfx_destroy");
    }
    printf("macOS driven input laws passed\n");
    return 0;
}
