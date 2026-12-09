/*
 * xfb.c - the PTC host console: X11 window (XShm framebuffer) running the GUI,
 * the command line, and the link to the Pi (host/ptclink.c).
 *
 * Connected, the engine here is a mirror of the Pi: lines go to the Pi and the
 * Pi's state comes back (F16, F19). Offline, lines run on this engine (F20);
 * on reconnect after offline changes the user picks whose show to keep.
 */
#define _GNU_SOURCE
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
#include <unistd.h>
#include <libgen.h>

#include "../gui/include/gui_config.h"
#include "engine.h"
#include "cmd.h"
#include "cmdline.h"
#include "keys.h"
#include "gui_engine.h"
#include "wire.h"
#include "ptclink.h"
#include "showdir.h"
#include "surface.h"
#include "xtouch.h"
#include "vizout.h"
/* Window scale (H4): --scale N or $PTC_SCALE; by default the largest of 1..2
 * that fits the screen. */
static int fb_scale = 2;
#define HOST_FB_W (RAW_FB_W * fb_scale)
#define HOST_FB_H (RAW_FB_H * fb_scale)

// ---- your ported program's entry points ----
static void app_render(uint32_t *fb, int w, int h, int pitch_px, uint64_t frame);
static void blit_rows(int y0, int y1);
static void app_key(XKeyEvent *ev);
static void app_keycode(int key);
static int script_step(uint32_t now);
static void surf_op(void *ctx, const uint8_t *op, uint32_t len);
static void surf_line(void *ctx, const char *line);
static void surf_midi(void *ctx, const uint8_t *b, uint32_t n);
static void surface_update(uint32_t now);
static surface_t surf;
static xtouch_t xt = {.fd = -1};
static const char *key_script; /* --keys */
static const char *shot_dir = ".";

/* The GUI draws into raw[] at 1x. Each frame, only the rows that changed
 * since the last upload (shown[]) are scaled into the shared image and sent,
 * and never while X is still reading the previous upload: sending the whole
 * 2560x1440 window 60 times a second kept Xorg and the compositor busy and
 * dropped the desktop's frame rate. */
static uint32_t raw[RAW_FB_W * RAW_FB_H], shown[RAW_FB_W * RAW_FB_H];
uint32_t *gui_fb;
int pitch_px;

show_engine_t engine; // offline: the show; connected: mirror of the Pi
cmdline_t cmdline;
gui_t gui;

static uint32_t host_now_ms(void) { return ptclink_now_ms(); }

/* ---- link ---- */

static ptclink_t pl;
static char repo[1024];
static int synced;       /* the mirror holds the Pi's show for this connection */
static int local_dirty;  /* offline changes not on the Pi */
static int line_seq = -1, imm_seq = -1;
static uint8_t live_dmx[DMX_UNIVERSE];
static uint32_t live_version, last_state_req_ms;
static int have_live;
static uint8_t *held_state; /* the Pi's show, waiting for the reconcile answer */
static uint32_t held_len;
static uint8_t *last_state; /* the Pi's latest STATE bytes: a connected Save keeps a copy (R8) */
static uint32_t last_state_len;
static char sent_line[CMD_MAX_LINE];

static const char reconcile_text[] =
    "Pi connected, and this computer has offline changes\n"
    "Enter: use the Pi's show (offline changes are discarded)\n"
    "F8:    upload this computer's show to the Pi (replaces the Pi's show)";

static void apply_state(const uint8_t *buf, uint32_t len)
{
    engine.now_ms = host_now_ms();
    if (engine_deserialize(&engine, buf, len) < 0)
        printf("[host] could not decode the Pi's state\n");
    cmdline_refresh(&cmdline, &engine);
}

static void on_state(link_host_t *lh, uint32_t version, const uint8_t *buf, uint32_t len)
{
    (void)lh, (void)version;
    free(last_state);
    last_state = malloc(len);
    memcpy(last_state, buf, len);
    last_state_len = len;
    if (!synced && local_dirty)
    {
        /* F20 (c): ask before replacing offline work */
        free(held_state);
        held_state = malloc(len);
        memcpy(held_state, buf, len);
        held_len = len;
        gui.modal = reconcile_text;
        return;
    }
    synced = 1;
    apply_state(buf, len);
}

static void on_result(link_host_t *lh, uint8_t seq, cmd_status_t st, uint32_t version, const char *msg)
{
    (void)lh, (void)version;
    if ((int)seq == line_seq)
    {
        line_seq = -1;
        char note[CMD_MSG_LEN];
        if (sent_line[0] == TOK_SAVE && (st == CR_OK || st == CR_WARN) && last_state)
        {
            /* R8: the STATE that preceded this RESULT is what the Pi just saved */
            uint32_t slot = (uint32_t)atoi(sent_line + 1);
            int ok = showdir_save(slot, last_state, last_state_len) == 0;
            snprintf(note, sizeof(note), "saved show %u on the Pi%s", slot,
                     ok ? " and in shows/" : "; local copy FAILED");
            if (!ok)
                st = CR_WARN;
            msg = msg[0] ? msg : note;
        }
        cmdline_reply(&cmdline, &engine, st, msg);
    }
    else if ((int)seq == imm_seq)
    {
        imm_seq = -1;
        cmdline_immediate_reply(&cmdline, st, msg);
    }
    else if (st != CR_OK)
        printf("[host] Pi: %s %s\n", cmd_status_name(st), msg);
}

static void on_live(link_host_t *lh, uint32_t version, uint32_t cue, const uint8_t *dmx, uint32_t n)
{
    (void)lh, (void)cue;
    memcpy(live_dmx, dmx, n > DMX_UNIVERSE ? DMX_UNIVERSE : n);
    live_version = version;
    have_live = 1;
}

static int online(void) { return pl.state == PL_UP && synced; }

static void link_update(uint32_t now)
{
    static ptclink_state_t prev = PL_CLOSED;
    ptclink_poll(&pl, now);
    if (pl.state != prev)
    {
        if (pl.state == PL_UP) /* (re)connected: fetch the Pi's show */
        {
            synced = 0;
            have_live = 0;
            linkhost_state_req(&pl.lh);
            last_state_req_ms = now;
        }
        else if (prev == PL_UP)
        {
            synced = 0;
            gui.modal = 0;
        }
        prev = pl.state;
    }
    /* the Pi moved on and its state did not reach us: ask again */
    if (online() && have_live && live_version != engine.version && now - last_state_req_ms > 1000)
    {
        last_state_req_ms = now;
        linkhost_state_req(&pl.lh);
    }

    gui.link.state = pl.state == PL_BOOTING ? LINK_BOOTING
                     : online()             ? LINK_ONLINE
                     : pl.state == PL_UP    ? LINK_SYNCING
                                            : LINK_OFFLINE;
    gui.link.detail = pl.detail;
    gui.link.pi_uptime_ms = pl.state == PL_UP ? pl.uptime_ms : 0;
    gui.link.dmx_hz = pl.state == PL_UP ? pl.dmx_hz : 0;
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
        else if (!strcmp(argv[i], "--keys") && i + 1 < argc)
            key_script = argv[++i];
        else if (!strcmp(argv[i], "--shots") && i + 1 < argc)
            shot_dir = argv[++i];
        else
        {
            fprintf(stderr,
                    "usage: %s [--scale N] [--keys SCRIPT] [--shots DIR]\n"
                    "  --scale N      window scale (or PTC_SCALE=N)\n"
                    "  --keys SCRIPT  play keys after start: plain characters are typed; {Enter} {Esc} {Bksp}\n"
                    "                 {PgUp} {PgDn} {Pause} {Up} {Down} {F1}..{F12} {wait MS} {shot NAME} {quit}\n"
                    "  --shots DIR    where {shot NAME} writes NAME.ppm (default .)\n",
                    argv[0]);
            return 2;
        }
    }

    engine_init(&engine);
    cmdline_init(&cmdline);
    gui_init(&gui);
    surface_init(&surf, (surface_io_t){surf_op, surf_line, surf_midi, 0});
    engine_tick(&engine, host_now_ms());

    char exe[900];
    ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    exe[k > 0 ? k : 0] = 0;
    snprintf(repo, sizeof(repo), "%s", dirname(exe));
    char probe[1100];
    snprintf(probe, sizeof(probe), "%s/main.bin", repo);
    if (access(probe, F_OK) != 0) /* running host/xfb.host.elf */
        strncat(repo, "/..", sizeof(repo) - strlen(repo) - 1);
    char log_path[1100];
    snprintf(log_path, sizeof(log_path), "%s/pi.log", repo);
    ptclink_init(&pl, (link_host_cb_t){on_result, on_state, on_live, 0, 0}, 0, log_path);
    showdir_init(repo);
    showdir_install(); /* offline Save / Load, and the connected preview's "exists" check */
    ptclink_connect(&pl);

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

    int shm_done = use_shm ? XShmGetEventBase(dpy) + ShmCompletion : -1;
    int put_pending = 0; /* an XShmPutImage X hasn't finished reading */
    int full = 1;        /* send everything (first frame, Expose) */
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
            case Expose:
                full = 1;
                break;
            default:
                if (e.type == shm_done)
                    put_pending = 0;
                break;
            }
        }

        uint32_t now = host_now_ms();
        link_update(now);
        engine_tick(&engine, now);
        if (online() && have_live) /* show the Pi's real output */
            memcpy(engine.dmx + 1, live_dmx, DMX_UNIVERSE);
        cmdline_poll(&cmdline, now);
        surface_update(now);
        vizout_poll(&engine, now);
        app_render(fb, RAW_FB_W, RAW_FB_H, pitch_px, frame++);
        if (!script_step(now))
            running = 0;

        if (!put_pending)
        {
            int y0 = 0, y1 = RAW_FB_H; /* changed rows [y0, y1) */
            if (!full)
            {
                size_t row = sizeof(raw[0]) * RAW_FB_W;
                while (y0 < RAW_FB_H && !memcmp(raw + y0 * RAW_FB_W, shown + y0 * RAW_FB_W, row))
                    y0++;
                while (y1 > y0 && !memcmp(raw + (y1 - 1) * RAW_FB_W, shown + (y1 - 1) * RAW_FB_W, row))
                    y1--;
            }
            full = 0;
            if (y0 < y1)
            {
                memcpy(shown + y0 * RAW_FB_W, raw + y0 * RAW_FB_W, sizeof(raw[0]) * RAW_FB_W * (y1 - y0));
                blit_rows(y0, y1);
                int sy = y0 * fb_scale, sh = (y1 - y0) * fb_scale;
                if (use_shm)
                {
                    XShmPutImage(dpy, win, gc, img, 0, sy, 0, sy, HOST_FB_W, sh, True);
                    put_pending = 1;
                }
                else
                    XPutImage(dpy, win, gc, img, 0, sy, 0, sy, HOST_FB_W, sh);
                XFlush(dpy);
            }
        }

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
    raw[y * RAW_FB_W + x] = color;
}

/* Scale rows [y0, y1) of raw[] into the window image. */
static void blit_rows(int y0, int y1)
{
    for (int y = y0; y < y1; y++)
    {
        const uint32_t *src = raw + y * RAW_FB_W;
        uint32_t *dst = gui_fb + y * fb_scale * pitch_px;
        if (fb_scale == 1)
            memcpy(dst, src, sizeof(raw[0]) * RAW_FB_W);
        else
        {
            for (int x = 0; x < RAW_FB_W; x++)
                for (int k = 0; k < fb_scale; k++)
                    dst[x * fb_scale + k] = src[x];
            for (int k = 1; k < fb_scale; k++)
                memcpy(dst + k * pitch_px, dst, sizeof(dst[0]) * RAW_FB_W * fb_scale);
        }
    }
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
    case XK_Pause: return KEY_PAUSE;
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

/* Online: send to the Pi. Offline (F20): execute on the local engine. */
static void execute(const char *line, uint32_t flags, int immediate)
{
    if (online())
    {
        uint8_t lf = (flags & CMD_CONFIRMED ? LINK_CMD_CONFIRMED : 0) | (immediate ? LINK_CMD_IMMEDIATE : 0);
        char err[CMD_MSG_LEN];
        int seq = linkhost_line(&pl.lh, line, lf, err, sizeof(err)); /* Load Effect sends the file */
        if (seq == -2)
        {
            cmdline_reply(&cmdline, &engine, CR_ERROR, err);
            return;
        }
        snprintf(sent_line, sizeof(sent_line), "%s", immediate ? "" : line);
        if (immediate)
            imm_seq = seq;
        else
            line_seq = seq; /* the reply unlocks the line; cmdline_poll times out after 1 s */
        return;
    }
    cmd_result_t r;
    uint32_t before = engine.version;
    cmd_eval(&engine, line, CMD_EXEC | flags, &r);
    if (engine.version != before)
        local_dirty = 1;
    printf("[host] offline: '%s' -> %s %s\n", line, cmd_status_name(r.status), r.msg);
    if (immediate)
        cmdline_immediate_reply(&cmdline, r.status, r.msg);
    else
        cmdline_reply(&cmdline, &engine, r.status, r.msg);
    cmdline_refresh(&cmdline, &engine);
}

/* ---- the X-Touch (CMD.md section 8) ---- */

/* A live operation: on the Pi when connected (and at once on the mirror, so
 * the screen and the motors don't wait for the next STATE), else locally. */
static void surf_op(void *ctx, const uint8_t *op, uint32_t len)
{
    (void)ctx;
    engine.now_ms = host_now_ms();
    if (online())
        linkhost_op(&pl.lh, op, len);
    else if (engine_op(&engine, op, len) == 0)
        local_dirty = 1;
    if (online())
        engine_op(&engine, op, len);
    cmdline_refresh(&cmdline, &engine);
}

static void surf_line(void *ctx, const char *line)
{
    (void)ctx;
    if (gui.modal || cmdline.state == CL_WAIT)
        return;
    execute(line, 0, 1);
}

static void surf_midi(void *ctx, const uint8_t *b, uint32_t n)
{
    (void)ctx;
    xtouch_write(&xt, b, n);
}

static void surface_update(uint32_t now)
{
    xtouch_poll(&xt, now);
    if (xt.connected)
    {
        xt.connected = 0;
        surface_resync(&surf);
    }
    uint8_t buf[256];
    int n;
    while ((n = xtouch_read(&xt, buf, sizeof(buf))) > 0)
        surface_midi_in(&surf, &engine, buf, (uint32_t)n);
    if (xt.fd >= 0)
        surface_poll(&surf, &engine, now);
}

/* The reconcile prompt (F20 c) takes Enter and F8; everything else waits. */
static void modal_key(int key)
{
    if (key == KEY_ENTER && held_state)
    {
        apply_state(held_state, held_len);
        cmdline_immediate_reply(&cmdline, CR_OK, "using the Pi's show");
    }
    else if (key == KEY_F(8))
    {
        static uint8_t buf[1 << 20];
        engine.now_ms = host_now_ms();
        int len = engine_serialize(&engine, buf, sizeof(buf));
        if (len < 0 || linkhost_upload(&pl.lh, buf, (uint32_t)len) < 0)
        {
            cmdline_immediate_reply(&cmdline, CR_ERROR, "upload failed");
            return;
        }
        cmdline_immediate_reply(&cmdline, CR_OK, "uploading this computer's show to the Pi");
    }
    else
        return;
    free(held_state);
    held_state = 0;
    gui.modal = 0;
    local_dirty = 0;
    synced = 1;
}

static void app_key(XKeyEvent *ev)
{
    int key = translate_key(ev);
    if (key >= 0)
        app_keycode(key);
}

/* ---- --keys: scripted input, for demos and tests without a keyboard ---- */

static void write_shot(const char *name)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.ppm", shot_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", RAW_FB_W, RAW_FB_H);
    for (int y = 0; y < RAW_FB_H; y++)
        for (int x = 0; x < RAW_FB_W; x++)
        {
            uint32_t c = raw[y * RAW_FB_W + x];
            unsigned char px[3] = {c >> 16, c >> 8, c};
            fwrite(px, 1, 3, f);
        }
    fclose(f);
    printf("[host] wrote %s\n", path);
}

/* Run the next script item. Returns 0 to quit. */
static int script_step(uint32_t now)
{
    static uint32_t wait_until;
    if (!key_script || !*key_script || (int32_t)(now - wait_until) < 0)
        return 1;
    if (*key_script != '{')
    {
        app_keycode((unsigned char)*key_script++);
        wait_until = now + 30;
        return 1;
    }
    const char *end = strchr(key_script, '}');
    if (!end)
    {
        key_script = 0;
        return 1;
    }
    char item[64];
    snprintf(item, sizeof(item), "%.*s", (int)(end - key_script - 1), key_script + 1);
    key_script = end + 1;
    static const struct
    {
        const char *name;
        int key;
    } names[] = {{"Enter", KEY_ENTER}, {"Esc", KEY_ESC},   {"Bksp", KEY_BKSP}, {"PgUp", KEY_PGUP},
                 {"PgDn", KEY_PGDN},   {"Up", KEY_UP},     {"Down", KEY_DOWN}, {"Left", KEY_LEFT},
                 {"Right", KEY_RIGHT}, {"Pause", KEY_PAUSE}};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcmp(item, names[i].name))
        {
            app_keycode(names[i].key);
            wait_until = now + 30;
            return 1;
        }
    if (item[0] == 'F' && atoi(item + 1) >= 1 && atoi(item + 1) <= 12)
        app_keycode(KEY_F(atoi(item + 1)));
    else if (!strncmp(item, "wait ", 5))
        wait_until = now + (uint32_t)atoi(item + 5);
    else if (!strncmp(item, "shot ", 5))
        write_shot(item + 5);
    else if (!strcmp(item, "quit"))
        return 0;
    else
        printf("[host] --keys: unknown item {%s}\n", item);
    return 1;
}

static void app_keycode(int key)
{
    if (gui.modal)
    {
        modal_key(key);
        return;
    }
    char out[CMD_MAX_LINE];
    switch (cmdline_key(&cmdline, &engine, key, host_now_ms(), out))
    {
    case CLA_SUBMIT:
        execute(out, 0, 0);
        break;
    case CLA_CONFIRM:
        execute(out, CMD_CONFIRMED, 0);
        break;
    case CLA_IMMEDIATE:
        execute(out, 0, 1);
        break;
    case CLA_KEY:
        if (key == KEY_F(9)) /* tap tempo, like the X-Touch's Click */
        {
            surf_op(0, (uint8_t[]){LO_TAP}, 1);
            break;
        }
        if (key == KEY_F(11)) /* the hit, like the X-Touch's F1 */
        {
            execute(HIT_LINE, 0, 1);
            break;
        }
        if (!gui_key(&gui, key) && key == KEY_F(12))
        {
            if (ptclink_boot(&pl, repo) == 0)
                cmdline_immediate_reply(&cmdline, CR_OK, "booting the Pi (output in the terminal)");
            else
                cmdline_immediate_reply(&cmdline, CR_ERROR, "boot already running");
        }
        break;
    default:
        break;
    }
}
