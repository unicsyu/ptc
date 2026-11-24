// xfb.c - minimal X11 host: fixed-size framebuffer + non-blocking key polling
// build: gcc xfb.c -o xfb -lX11 -lXext
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../gui/include/gui_config.h"
#include "engine.h"
#include "cmd.h"
#include "cmdline.h"
#include "keys.h"
#include "gui_engine.h"
/* Window scale (H4): --scale N or $PTC_SCALE; by default the largest of 1..2
 * that fits the screen. */
static int fb_scale = 2;
#define HOST_FB_W (RAW_FB_W * fb_scale)
#define HOST_FB_H (RAW_FB_H * fb_scale)

// ---- your ported program's entry points ----
static void app_render(uint32_t *fb, int w, int h, int pitch_px, uint64_t frame);
static void app_key(XKeyEvent *ev);

// Host-side dataflow: keys -> host side state machine update, based on current engine state -> enter sends the full command -> pos side update, local cmd cache clear
// Client-side dataflow: engine state start (magic sequence) -> full serialized engine state -> (magic sequence)

uint32_t *gui_fb;
int pitch_px;

show_engine_t engine; // offline: the show; connected (later): mirror of the Pi
cmdline_t cmdline;
gui_t gui;

static uint32_t host_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static int parse_scale(const char *s)
{
    int v = s ? atoi(s) : 0;
    return v >= 1 && v <= 8 ? v : 0;
}

int main(int argc, char **argv)
{
    int want_scale = parse_scale(getenv("PTC_SCALE"));
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--scale") && i + 1 < argc)
            want_scale = parse_scale(argv[++i]);
        else
        {
            fprintf(stderr, "usage: %s [--scale N]   (or PTC_SCALE=N)\n", argv[0]);
            return 2;
        }
    }

    engine_init(&engine);
    cmdline_init(&cmdline);
    gui_init(&gui);
    engine_tick(&engine, host_now_ms());
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy)
    {
        fprintf(stderr, "no display\n");
        return 1;
    }
    int scr = DefaultScreen(dpy);
    if (want_scale)
        fb_scale = want_scale;
    else
        for (fb_scale = 2; fb_scale > 1; fb_scale--)
            if (RAW_FB_W * fb_scale <= DisplayWidth(dpy, scr) && RAW_FB_H * fb_scale <= DisplayHeight(dpy, scr))
                break;
    Visual *vis = DefaultVisual(dpy, scr);
    int depth = DefaultDepth(dpy, scr);

    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0,
                                     HOST_FB_W, HOST_FB_H, 0,
                                     BlackPixel(dpy, scr), BlackPixel(dpy, scr));
    XStoreName(dpy, win, "PTC");

    // pin the size so the WM can't resize out from under a fixed-res buffer
    XSizeHints *sh = XAllocSizeHints();
    sh->flags = PMinSize | PMaxSize;
    sh->min_width = sh->max_width = HOST_FB_W;
    sh->min_height = sh->max_height = HOST_FB_H;
    XSetWMNormalHints(dpy, win, sh);
    XFree(sh);

    // let the close button produce an event instead of killing the connection
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wm_delete, 1);

    XSelectInput(dpy, win, KeyPressMask | KeyReleaseMask | ExposureMask);
    XMapWindow(dpy, win);

    // real key-up events instead of synthetic release/press repeat pairs
    Bool supported;
    XkbSetDetectableAutoRepeat(dpy, True, &supported);

    GC gc = XCreateGC(dpy, win, 0, NULL);

    // --- shared-memory XImage: img->data is the framebuffer ---
    int use_shm = XShmQueryExtension(dpy);
    XShmSegmentInfo shminfo;
    XImage *img;
    if (use_shm)
    {
        img = XShmCreateImage(dpy, vis, depth, ZPixmap, NULL, &shminfo, HOST_FB_W, HOST_FB_H);
        shminfo.shmid = shmget(IPC_PRIVATE,
                               (size_t)img->bytes_per_line * img->height,
                               IPC_CREAT | 0600);
        shminfo.shmaddr = img->data = shmat(shminfo.shmid, NULL, 0);
        shminfo.readOnly = False;
        XShmAttach(dpy, &shminfo);
        XSync(dpy, False);
        shmctl(shminfo.shmid, IPC_RMID, NULL); // reclaimed when everyone detaches
    }
    else
    {
        char *buf = calloc(1, (size_t)HOST_FB_W * HOST_FB_H * 4);
        img = XCreateImage(dpy, vis, depth, ZPixmap, 0, buf, HOST_FB_W, HOST_FB_H, 32, 0);
    }

    printf("bpp=%d bytes_per_line=%d masks R=%08lx G=%08lx B=%08lx\n",
           img->bits_per_pixel, img->bytes_per_line,
           img->red_mask, img->green_mask, img->blue_mask);

    uint32_t *fb = (uint32_t *)img->data; // <-- hand this to your program
    gui_fb = fb;
    pitch_px = img->bytes_per_line / 4; // may exceed HOST_FB_W; don't assume

    uint64_t frame = 0;
    int running = 1;
    while (running)
    {
        while (XPending(dpy))
        { // non-blocking drain
            XEvent e;
            XNextEvent(dpy, &e);
            switch (e.type)
            {
            case KeyPress:
                app_key(&e.xkey);
                break;
            case ClientMessage:
                if ((Atom)e.xclient.data.l[0] == wm_delete)
                    running = 0;
                break;
            }
        }

        engine_tick(&engine, host_now_ms());
        cmdline_poll(&cmdline, host_now_ms());
        app_render(fb, RAW_FB_W, RAW_FB_H, pitch_px, frame++);

        if (use_shm)
            XShmPutImage(dpy, win, gc, img, 0, 0, 0, 0, HOST_FB_W, HOST_FB_H, False);
        else
            XPutImage(dpy, win, gc, img, 0, 0, 0, 0, HOST_FB_W, HOST_FB_H);
        XFlush(dpy);

        struct timespec ts = {0, 16 * 1000 * 1000}; // crude ~60 Hz pacing
        nanosleep(&ts, NULL);
    }

    if (use_shm)
    {
        XShmDetach(dpy, &shminfo);
        shmdt(shminfo.shmaddr);
    }
    XCloseDisplay(dpy);
    return 0;
}

void render_put_pixel(int x, int y, uint32_t color)
{
    if ((unsigned)x >= RAW_FB_W || (unsigned)y >= RAW_FB_H)
        return;
    if (fb_scale == 1)
    {
        gui_fb[y * pitch_px + x] = color;
        return;
    }
    for (int dy = y * fb_scale; dy < (y + 1) * fb_scale; dy++)
        for (int dx = x * fb_scale; dx < (x + 1) * fb_scale; dx++)
            gui_fb[dy * pitch_px + dx] = color;
}

static void app_render(uint32_t *fb, int w, int h, int pitch_px, uint64_t frame)
{
    (void)fb, (void)w, (void)h, (void)pitch_px, (void)frame;
    gui_render(&gui, &engine, &cmdline);
}

/* X11 key event -> keys.h code, or -1 to ignore. */
static int translate_key(XKeyEvent *ev)
{
    char txt[8];
    KeySym ks;
    int n = XLookupString(ev, txt, sizeof(txt), &ks, NULL);

    switch (ks)
    {
    case XK_Return:
    case XK_KP_Enter: return KEY_ENTER;
    case XK_BackSpace: return KEY_BKSP;
    case XK_Escape: return KEY_ESC;
    case XK_Prior: return KEY_PGUP;
    case XK_Next: return KEY_PGDN;
    case XK_Up: return KEY_UP;
    case XK_Down: return KEY_DOWN;
    case XK_Left: return KEY_LEFT;
    case XK_Right: return KEY_RIGHT;
    }
    if (ks >= XK_F1 && ks <= XK_F12)
        return KEY_F(ks - XK_F1 + 1);
    if (ev->state & ControlMask)
    {
        KeySym base = XkbKeycodeToKeysym(ev->display, ev->keycode, 0, 0);
        if (base == XK_f)
            return KEY_PAGE_FWD;
        if (base == XK_b)
            return KEY_PAGE_BACK;
        return -1;
    }
    if (n == 1 && txt[0] >= 0x20 && txt[0] < 0x7f)
        return txt[0];
    return -1;
}

/* Offline mode (F20): execute on the local engine. */
static void execute_local(const char *line, uint32_t flags, int immediate)
{
    cmd_result_t r;
    cmd_eval(&engine, line, CMD_EXEC | flags, &r);
    printf("exec '%s' -> %s %s\n", line, cmd_status_name(r.status), r.msg);
    if (immediate)
        cmdline_immediate_reply(&cmdline, r.status, r.msg);
    else
        cmdline_reply(&cmdline, &engine, r.status, r.msg);
    cmdline_refresh(&cmdline, &engine);
}

static void app_key(XKeyEvent *ev)
{
    int key = translate_key(ev);
    if (key < 0)
        return;
    char out[CMD_MAX_LINE];
    switch (cmdline_key(&cmdline, &engine, key, host_now_ms(), out))
    {
    case CLA_SUBMIT:
        execute_local(out, 0, 0);
        break;
    case CLA_CONFIRM:
        execute_local(out, CMD_CONFIRMED, 0);
        break;
    case CLA_IMMEDIATE:
        execute_local(out, 0, 1);
        break;
    case CLA_KEY:
        if (!gui_key(&gui, key) && key == KEY_F(12))
            cmdline_immediate_reply(&cmdline, CR_WARN, "F12 boot: not wired up yet (UART step)");
        break;
    default:
        break;
    }
}
