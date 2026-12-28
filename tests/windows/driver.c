// Starts the window law, waits for each stage it prints and answers with real input.
// usage: driver PROGRAM; exits with the program's status, or 100 and up when a check here fails.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HWND window;

static _Noreturn void stop(int code, const char *why) {
    fprintf(stderr, "driver: %s (error %lu)\n", why, GetLastError());
    ExitProcess(code);
}

static void send(INPUT *input, UINT count) {
    if (SendInput(count, input, sizeof *input) != count) stop(101, "SendInput was refused");
}

static INPUT key(WORD scan, DWORD flags) {
    INPUT in = {.type = INPUT_KEYBOARD};
    in.ki.wScan = scan;
    in.ki.wVk = (WORD)MapVirtualKeyW(scan | (flags & KEYEVENTF_EXTENDEDKEY ? 0xe000 : 0), MAPVK_VSC_TO_VK_EX);
    in.ki.dwFlags = flags | KEYEVENTF_SCANCODE;
    return in;
}

static INPUT mouse(LONG x, LONG y, DWORD flags, DWORD data) {
    INPUT in = {.type = INPUT_MOUSE};
    in.mi.dx = x;
    in.mi.dy = y;
    in.mi.dwFlags = flags;
    in.mi.mouseData = data;
    return in;
}

static void check_pixel(void) {
    POINT at = {100, 100};
    ClientToScreen(window, &at);
    HDC screen = GetDC(NULL);
    COLORREF color = CLR_INVALID;
    // The compositor shows a presented frame at its next refresh.
    for (int i = 0; i < 200 && color != RGB(255, 0, 255); i++) {
        color = GetPixel(screen, at.x, at.y);
        Sleep(10);
    }
    ReleaseDC(NULL, screen);
    if (color != RGB(255, 0, 255)) {
        fprintf(stderr, "driver: the window shows %06lx\n", color);
        stop(102, "the presented frame is not on the screen");
    }
}

static void type_and_click(void) {
    POINT at = {40, 30}, got;
    ClientToScreen(window, &at);
    int wide = GetSystemMetrics(SM_CXSCREEN), high = GetSystemMetrics(SM_CYSCREEN);
    INPUT move = mouse((at.x * 65536 + wide - 1) / wide, (at.y * 65536 + high - 1) / high,
                       MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, 0);
    send(&move, 1);
    if (!GetCursorPos(&got) || got.x != at.x || got.y != at.y) stop(103, "the cursor is elsewhere");
    INPUT all[] = {
        key(0x1e, 0),
        key(0x1e, KEYEVENTF_KEYUP),
        mouse(0, 0, MOUSEEVENTF_LEFTDOWN, 0),
        mouse(0, 0, MOUSEEVENTF_LEFTUP, 0),
        mouse(0, 0, MOUSEEVENTF_WHEEL, (DWORD)-120),
        key(0x4d, KEYEVENTF_EXTENDEDKEY),
        key(0x4d, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP),
    };
    send(all, sizeof all / sizeof *all);
}

static int cursor_is_confined(void) {
    RECT clip;
    if (!GetClipCursor(&clip)) stop(104, "GetClipCursor");
    return clip.right - clip.left < GetSystemMetrics(SM_CXVIRTUALSCREEN);
}

// The law placed the window on its display by id, which centres it in the work area.
static void check_centred(void) {
    MONITORINFO on = {.cbSize = sizeof on};
    RECT at;
    if (!GetWindowRect(window, &at) ||
        !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &on))
        stop(109, "GetWindowRect");
    LONG across = (at.left - on.rcWork.left) - (on.rcWork.right - at.right);
    LONG down = (at.top - on.rcWork.top) - (on.rcWork.bottom - at.bottom);
    if (labs(across) > 1 || labs(down) > 1) {
        fprintf(stderr, "driver: off centre by %ld, %ld\n", across, down);
        stop(114, "the window is not in the middle of its display");
    }
}

static void answer(const char *stage) {
    if (!strcmp(stage, "input")) {
        window = FindWindowW(NULL, L"gfx windows law");
        if (!window) stop(105, "no window has the title");
        check_pixel();
        type_and_click();
    } else if (!strcmp(stage, "motion")) {
        if (!cursor_is_confined()) stop(106, "the lock does not confine the cursor");
        INPUT moves[] = {mouse(5, -3, MOUSEEVENTF_MOVE, 0), mouse(2, 0, MOUSEEVENTF_MOVE, 0)};
        send(moves, 2);
    } else if (!strcmp(stage, "hold")) {
        INPUT down = key(0x30, 0);
        send(&down, 1);
    } else if (!strcmp(stage, "minimize")) {
        ShowWindowAsync(window, SW_MINIMIZE);
    } else if (!strcmp(stage, "restore")) {
        INPUT up = key(0x30, KEYEVENTF_KEYUP);
        send(&up, 1);
        if (cursor_is_confined()) stop(107, "losing focus kept the cursor confined");
        ShowWindowAsync(window, SW_RESTORE);
        SetForegroundWindow(window);
    } else if (!strcmp(stage, "flood")) {
        for (int i = 0; i < 600; i++) {
            INPUT tap[] = {key(0x1e, 0), key(0x1e, KEYEVENTF_KEYUP)};
            send(tap, 2);
        }
        HANDLE typed = CreateFileW(L"typed", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
        if (typed == INVALID_HANDLE_VALUE) stop(108, "CreateFile");
        CloseHandle(typed);
    } else if (!strcmp(stage, "settle")) {
        INPUT tap[] = {key(0x2e, 0), key(0x2e, KEYEVENTF_KEYUP)};
        send(tap, 2);
    } else if (!strcmp(stage, "close")) {
        check_centred();
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
}

int main(int argc, char **argv) {
    if (argc != 2) stop(110, "usage: driver PROGRAM");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
    HANDLE out_read, out_write;
    if (!CreatePipe(&out_read, &out_write, &inherit, 0)) stop(111, "CreatePipe");
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    DeleteFileW(L"typed");
    STARTUPINFOA start = {.cb = sizeof start, .dwFlags = STARTF_USESTDHANDLES};
    start.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    start.hStdOutput = out_write;
    start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child;
    if (!CreateProcessA(NULL, argv[1], NULL, NULL, TRUE, 0, NULL, NULL, &start, &child))
        stop(112, "CreateProcess");
    CloseHandle(out_write);
    char line[4096];
    DWORD used = 0, got;
    while (ReadFile(out_read, line + used, 1, &got, NULL) && got == 1) {
        if (line[used] != '\n' && used < sizeof line - 1) {
            if (line[used] != '\r') used++;
            continue;
        }
        line[used] = 0;
        printf("%s\n", line);
        fflush(stdout);
        answer(line);
        used = 0;
    }
    DWORD status;
    if (WaitForSingleObject(child.hProcess, 30000) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.hProcess, &status))
        stop(113, "the program does not end");
    return (int)status;
}
