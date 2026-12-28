/* sampler.c -- samples a rectangle of an X11 window <hz> times per second through its composite pixmap (what the compositor
 * gets, also when the window is covered) and writes "<unix time> <hash> <ms for the read>" per sample.
 *   sampler <window> <x> <y> <w> <h> <seconds> <hz> [<ppm of the whole window at the end>] */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xcomposite.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return t.tv_sec + t.tv_nsec / 1e9; }
int main(int c, char **v)
{
    Display *d = XOpenDisplay(NULL); Window w = strtoul(v[1], 0, 0); int x = atoi(v[2]), y = atoi(v[3]), W = atoi(v[4]), H = atoi(v[5]);
    double sec = atof(v[6]), hz = atof(v[7]); XWindowAttributes a;
    /* a managed window is redirected through the frame of the window manager, the child of the root window */
    for (Window t = w, root, par, *kids; ; t = par) { unsigned int nk; int dx, dy; XQueryTree(d, t, &root, &par, &kids, &nk); if (par == root) { Window q; XTranslateCoordinates(d, w, t, 0, 0, &dx, &dy, &q); x += dx; y += dy; w = t; break; } }
    XGetWindowAttributes(d, w, &a);
    Pixmap p = XCompositeNameWindowPixmap(d, w); XShmSegmentInfo s;
    XImage *i = XShmCreateImage(d, a.visual, a.depth, ZPixmap, NULL, &s, W, H);
    s.shmid = shmget(IPC_PRIVATE, i->bytes_per_line * H, IPC_CREAT | 0600); s.shmaddr = i->data = shmat(s.shmid, 0, 0); s.readOnly = False;
    XShmAttach(d, &s); XSync(d, 0); shmctl(s.shmid, IPC_RMID, 0);
    double t0 = now();
    for (long n = 0; ; n++)
    {
        double due = t0 + n / hz, t = now(); if (due > t0 + sec) break;
        if (due > t) { struct timespec q = { 0, (long)((due - t) * 1e9) }; nanosleep(&q, 0); } else if (t - due > 1 / hz) continue;
        t = now(); XShmGetImage(d, p, i, x, y, AllPlanes); double e = now();
        uint64_t h = 1469598103934665603ull; for (int r = 0; r < H; r++) { uint32_t *q = (uint32_t *)(i->data + r * i->bytes_per_line); for (int k = 0; k < W; k++) h = (h ^ (q[k] & 0xffffff)) * 1099511628211ull; }
        printf("%.4f %016lx %.2f\n", t, h, (e - t) * 1e3);
    }
    if (c > 8)
    {
        XImage *f = XGetImage(d, p, 0, 0, a.width, a.height, AllPlanes, ZPixmap); FILE *o = fopen(v[8], "wb"); fprintf(o, "P6 %d %d 255\n", a.width, a.height);
        for (int r = 0; r < a.height; r++) for (int k = 0; k < a.width; k++) { uint32_t q = *(uint32_t *)(f->data + r * f->bytes_per_line + 4 * k); fputc(q >> 16 & 255, o); fputc(q >> 8 & 255, o); fputc(q & 255, o); }
        fclose(o);
    }
    return 0;
}
