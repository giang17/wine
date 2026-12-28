/* wheel.c -- posts mouse input to the VSTGUI window of a plug-in editor, without touching the X pointer or the focus.
 *   wheel.exe list                                   windows of the host, screen position of the VSTGUI window
 *   wheel.exe click <x> <y>                          left click at client coordinates of the VSTGUI window
 *   wheel.exe scroll <x> <y> <notches/s> <down> <up> <repeat>    paced WM_MOUSEWHEEL, prints start and end (Unix time)
 */
#define UNICODE
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
static HWND target; static int list;
static double now(void) { FILETIME f; ULARGE_INTEGER u; GetSystemTimePreciseAsFileTime(&f); u.LowPart = f.dwLowDateTime; u.HighPart = f.dwHighDateTime; return u.QuadPart / 1e7 - 11644473600.0; }
static BOOL CALLBACK child(HWND h, LPARAM l)
{
    WCHAR c[128]; RECT r; GetClassNameW(h, c, 128); GetClientRect(h, &r);
    if (list && !target) printf("    %p %ls %ldx%ld vis=%d\n", h, c, r.right, r.bottom, IsWindowVisible(h));
    if (!target && !wcsncmp(c, L"VSTGUI", 6) && IsWindowVisible(h) && r.right > 600) target = h;
    return TRUE;
}
static BOOL CALLBACK top(HWND h, LPARAM l)
{
    WCHAR t[256], c[128]; if (!IsWindowVisible(h)) return TRUE;
    GetWindowTextW(h, t, 256); GetClassNameW(h, c, 128);
    if (list) printf("%p [%ls] \"%ls\"\n", h, c, t);
    if (list || !wcsncmp(t, L"FX: ", 4)) EnumChildWindows(h, child, 0);
    return TRUE;
}
int main(int argc, char **argv)
{
    int x, y, i; POINT p;
    list = argc > 1 && !strcmp(argv[1], "list");
    EnumWindows(top, 0);
    if (list) { p.x = p.y = 0; if (target) ClientToScreen(target, &p); printf("origin %ld %ld\n", p.x, p.y); return 0; }
    if (!target || argc < 4) { printf("error no VSTGUI window\n"); return 1; }
    x = atoi(argv[2]); y = atoi(argv[3]); p.x = x; p.y = y; ClientToScreen(target, &p);
    if (!strcmp(argv[1], "click"))
    {
        PostMessageW(target, WM_MOUSEMOVE, 0, MAKELPARAM(x, y)); Sleep(100);
        PostMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y)); Sleep(60);
        PostMessageW(target, WM_LBUTTONUP, 0, MAKELPARAM(x, y)); return 0;
    }
    double rate = atof(argv[4]); int down = atoi(argv[5]), up = atoi(argv[6]), rep = atoi(argv[7]), n = (down + up) * rep, late = 0;
    LARGE_INTEGER f, a, b; timeBeginPeriod(1); QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    double t0 = now();
    for (i = 0; i < n; ++i)
    {
        double due = i / rate, el;
        for (;;) { QueryPerformanceCounter(&b); el = (double)(b.QuadPart - a.QuadPart) / f.QuadPart; if (el >= due) break; if (due - el > 0.002) Sleep(1); else YieldProcessor(); }
        if (el - due > 0.005) late++;
        if (!PostMessageW(target, WM_MOUSEWHEEL, MAKEWPARAM(0, (i % (down + up)) < down ? -WHEEL_DELTA : WHEEL_DELTA), MAKELPARAM(p.x, p.y))) { printf("error post %lu\n", GetLastError()); return 1; }
    }
    double t1 = now(); DWORD_PTR r; SendMessageTimeoutW(target, WM_NULL, 0, 0, SMTO_NORMAL, 20000, &r);
    printf("start=%.4f end=%.4f posted=%d late=%d\n", t0, t1, n, late); return 0;
}
