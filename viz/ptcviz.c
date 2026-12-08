/*
 * ptcviz: a 3D stage preview for PTC. It listens for Art-Net (universe 0) and
 * the patch packets host.elf sends (vizproto.h), decodes each fixture's DMX
 * through its type (dimmer, RGBW or color wheel, pan/tilt, zoom on Focus) and
 * draws the rig: floor pools, haze beams, fixture bodies, channel labels.
 *
 * Fixture positions come from a stage file (stage.txt next to this binary, or
 * the path given as the first argument), reloaded when it changes. Patched
 * channels it does not place hang on an automatic truss. Format in stage.txt.
 *
 * Mouse: left drag orbits, right drag pans, wheel zooms.
 * Keys: [ ] haze, - = exposure, , . house light, L labels, B beams, F front, T top,
 *       Home reset view, Esc quit.
 */
#include <GL/glew.h>
#include <SDL2/SDL.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "vizproto.h"
#include "../gui/include/font.h"

#define MAX_FIX 999
#define MAX_LIGHTS 128
#define PI_F 3.14159265f

enum { O_DIM, O_RED, O_GREEN, O_BLUE, O_WHITE, O_PAN, O_TILT, O_FOCUS };

/* ------------------------------------------------------------------ math */

typedef struct { float x, y, z; } v3;
static v3 V(float x, float y, float z) { v3 r = {x, y, z}; return r; }
static v3 add(v3 a, v3 b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static v3 sub(v3 a, v3 b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static v3 mul(v3 a, float s) { return V(a.x * s, a.y * s, a.z * s); }
static float dot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static v3 cross(v3 a, v3 b) { return V(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static v3 norm(v3 a)
{
    float l = sqrtf(dot(a, a));
    return l > 1e-6f ? mul(a, 1 / l) : V(0, -1, 0);
}
/* any two unit vectors perpendicular to d (and to each other) */
static void basis(v3 d, v3 *u, v3 *w)
{
    v3 h = fabsf(d.y) < 0.9f ? V(0, 1, 0) : V(1, 0, 0);
    *u = norm(cross(d, h));
    *w = cross(d, *u);
}

typedef float mat4[16]; /* column major */
static void mat_mul(mat4 r, const mat4 a, const mat4 b)
{
    mat4 t;
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++)
        {
            float s = 0;
            for (int k = 0; k < 4; k++)
                s += a[k * 4 + row] * b[c * 4 + k];
            t[c * 4 + row] = s;
        }
    memcpy(r, t, sizeof(t));
}
static void perspective(mat4 m, float fovy, float aspect, float zn, float zf)
{
    float f = 1 / tanf(fovy / 2);
    memset(m, 0, sizeof(mat4));
    m[0] = f / aspect, m[5] = f;
    m[10] = (zf + zn) / (zn - zf), m[11] = -1;
    m[14] = 2 * zf * zn / (zn - zf);
}
static void look_at(mat4 m, v3 eye, v3 at, v3 up)
{
    v3 f = norm(sub(at, eye)), s = norm(cross(f, up)), u = cross(s, f);
    float t[16] = {s.x, u.x, -f.x, 0, s.y, u.y, -f.y, 0, s.z, u.z, -f.z, 0,
                   -dot(s, eye), -dot(u, eye), dot(f, eye), 1};
    memcpy(m, t, sizeof(t));
}

/* ----------------------------------------------------------- patch + dmx */

typedef struct
{
    uint16_t chan, addr, count;
    uint16_t off[VIZ_PROPS];
    uint16_t pan_range, tilt_range, wheel_off;
    uint8_t n_wheel;
    uint8_t wheel[16][4];
} fix_t;

static fix_t patch[MAX_FIX], staging[MAX_FIX];
static int n_patch, n_staging;
static uint32_t staging_gen, have_gen;
static uint8_t parts_seen[256], parts_total;
static int patch_valid;

static uint8_t dmx[512];
static uint32_t dmx_last_ms, patch_last_ms;
static int sock = -1;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static void take_patch(const uint8_t *p, int len)
{
    if (len < VIZ_HDR || p[8] != VIZ_VERSION)
        return;
    uint32_t gen = p[9] | p[10] << 8 | p[11] << 16 | (uint32_t)p[12] << 24;
    uint8_t part = p[13], parts = p[14];
    int n = rd16(p + 15);
    if (!parts || part >= parts)
        return;
    patch_last_ms = SDL_GetTicks();
    if (patch_valid && gen == have_gen)
        return; /* the patch we show */
    if (gen != staging_gen || parts != parts_total)
    {
        staging_gen = gen, parts_total = parts, n_staging = 0;
        memset(parts_seen, 0, sizeof(parts_seen));
    }
    if (parts_seen[part])
        return;
    int at = VIZ_HDR;
    for (int i = 0; i < n && n_staging < MAX_FIX; i++)
    {
        if (at + 2 * 3 + 2 * VIZ_PROPS + 2 * 3 + 1 > len)
            return;
        fix_t *f = &staging[n_staging];
        memset(f, 0, sizeof(*f));
        f->chan = rd16(p + at), f->addr = rd16(p + at + 2), f->count = rd16(p + at + 4);
        at += 6;
        for (int k = 0; k < VIZ_PROPS; k++, at += 2)
            f->off[k] = rd16(p + at);
        f->pan_range = rd16(p + at), f->tilt_range = rd16(p + at + 2), f->wheel_off = rd16(p + at + 4);
        at += 6;
        f->n_wheel = p[at++];
        if (f->n_wheel > 16 || at + 4 * f->n_wheel > len)
            return;
        memcpy(f->wheel, p + at, 4u * f->n_wheel);
        at += 4 * f->n_wheel;
        n_staging++;
    }
    parts_seen[part] = 1;
    for (int k = 0; k < parts_total; k++)
        if (!parts_seen[k])
            return;
    memcpy(patch, staging, sizeof(fix_t) * (size_t)n_staging);
    n_patch = n_staging;
    have_gen = gen, patch_valid = 1;
    printf("[viz] patch: %d fixture%s\n", n_patch, n_patch == 1 ? "" : "s");
}

static void net_open(int port)
{
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&a, sizeof(a)) < 0)
    {
        fprintf(stderr, "[viz] can't listen on UDP %d: %s (another Art-Net program?)\n", port, strerror(errno));
        exit(1);
    }
    fcntl(sock, F_SETFL, O_NONBLOCK);
    printf("[viz] listening for Art-Net on UDP %d\n", port);
}

static void net_poll(void)
{
    uint8_t p[2048];
    int n;
    while ((n = (int)recv(sock, p, sizeof(p), 0)) > 0)
    {
        if (n >= 18 && !memcmp(p, "Art-Net", 8) && p[8] == 0x00 && p[9] == 0x50)
        {
            if (p[14] != 0 || p[15] != 0) /* universe 0 only */
                continue;
            int len = p[16] << 8 | p[17];
            if (len > 512)
                len = 512;
            if (len > n - 18)
                len = n - 18;
            memcpy(dmx, p + 18, (size_t)len);
            dmx_last_ms = SDL_GetTicks();
        }
        else if (n >= VIZ_HDR && !memcmp(p, VIZ_MAGIC, 8))
            take_patch(p, n);
    }
}

/* -------------------------------------------------------------- stage file */

typedef struct
{
    uint16_t chan;
    v3 pos;
    int floor;        /* stands on the floor (base down) instead of hanging */
    float rot;        /* degrees around the vertical */
    int has_aim;
    v3 aim;           /* fixtures without pan/tilt point here */
    float beam_min, beam_max; /* degrees; Focus moves between them */
} place_t;

static place_t places[MAX_FIX];
static int n_places;
static float stage_w = 12, stage_d = 8, truss_h = 6;
static int venue_classroom; /* `venue classroom`: the lecture room instead of the plain stage */
static char stage_path[512];
static time_t stage_mtime;

static void stage_load(void)
{
    struct stat st;
    if (stat(stage_path, &st) < 0)
    {
        n_places = 0;
        return;
    }
    stage_mtime = st.st_mtime;
    FILE *f = fopen(stage_path, "r");
    if (!f)
        return;
    n_places = 0;
    venue_classroom = 0;
    char line[256];
    int ln = 0;
    while (fgets(line, sizeof(line), f))
    {
        ln++;
        char *h = strchr(line, '#');
        if (h)
            *h = 0;
        char *tok = strtok(line, " \t\r\n");
        if (!tok)
            continue;
        if (!strcmp(tok, "venue"))
        {
            char *v = strtok(0, " \t\r\n");
            venue_classroom = v && !strcmp(v, "classroom");
            continue;
        }
        if (!strcmp(tok, "stage"))
        {
            char *a = strtok(0, " \t\r\n"), *b = strtok(0, " \t\r\n"), *c = strtok(0, " \t\r\n");
            if (a && b && c)
                stage_w = (float)atof(a), stage_d = (float)atof(b), truss_h = (float)atof(c);
            continue;
        }
        int chan = atoi(tok);
        char *x = strtok(0, " \t\r\n"), *y = strtok(0, " \t\r\n"), *z = strtok(0, " \t\r\n");
        if (chan < 1 || chan > MAX_FIX || !x || !y || !z || n_places >= MAX_FIX)
        {
            fprintf(stderr, "[viz] %s:%d: expected: chan x y z [options]\n", stage_path, ln);
            continue;
        }
        place_t *p = &places[n_places++];
        memset(p, 0, sizeof(*p));
        p->chan = (uint16_t)chan;
        p->pos = V((float)atof(x), (float)atof(y), (float)atof(z));
        p->beam_min = 6, p->beam_max = 40;
        while ((tok = strtok(0, " \t\r\n")))
        {
            if (!strcmp(tok, "floor"))
                p->floor = 1;
            else if (!strcmp(tok, "hang"))
                p->floor = 0;
            else if (!strcmp(tok, "rot") && (tok = strtok(0, " \t\r\n")))
                p->rot = (float)atof(tok);
            else if (!strcmp(tok, "aim"))
            {
                char *a = strtok(0, " \t\r\n"), *b = strtok(0, " \t\r\n"), *c = strtok(0, " \t\r\n");
                if (a && b && c)
                    p->has_aim = 1, p->aim = V((float)atof(a), (float)atof(b), (float)atof(c));
            }
            else if (!strcmp(tok, "beam"))
            {
                char *a = strtok(0, " \t\r\n"), *b = strtok(0, " \t\r\n");
                if (a)
                    p->beam_min = p->beam_max = (float)atof(a);
                if (b)
                    p->beam_max = (float)atof(b);
            }
            else
                fprintf(stderr, "[viz] %s:%d: unknown option %s\n", stage_path, ln, tok);
        }
    }
    fclose(f);
    printf("[viz] stage %s: %d placed\n", stage_path, n_places);
}

static const place_t *place_of(uint16_t chan)
{
    for (int i = 0; i < n_places; i++)
        if (places[i].chan == chan)
            return &places[i];
    return 0;
}

/* -------------------------------------------------------------- fixtures */

typedef struct
{
    uint16_t chan;
    v3 pos;       /* mounting point */
    v3 axis;      /* out of the base: down when hung */
    v3 dir;       /* beam direction */
    v3 lens;      /* beam origin */
    v3 color;     /* 0..1 */
    float level;  /* 0..1 */
    float half;   /* half beam angle, radians */
    int mover;
} light_t;

static light_t lights[MAX_FIX];
static int n_lights;

static int slot(const fix_t *f, int off) /* the DMX value at a 1-based offset, -1 = none */
{
    if (!off)
        return -1;
    int a = f->addr - 1 + off - 1;
    return a >= 0 && a < 512 ? dmx[a] : -1;
}

static void build_lights(void)
{
    /* automatic truss for what the stage file does not place */
    int n_auto = 0;
    for (int i = 0; i < n_patch; i++)
        if (!place_of(patch[i].chan))
            n_auto++;
    float spacing = n_auto > 1 ? fminf(1.2f, (stage_w - 1) / (float)(n_auto - 1)) : 0;
    float ax = -spacing * (float)(n_auto - 1) / 2;

    n_lights = 0;
    for (int i = 0; i < n_patch; i++)
    {
        const fix_t *f = &patch[i];
        const place_t *pl = place_of(f->chan);
        place_t def = {0};
        if (!pl)
        {
            def.chan = f->chan;
            def.pos = V(ax, truss_h, stage_d / 4);
            def.beam_min = 6, def.beam_max = 40;
            ax += spacing;
            pl = &def;
        }
        light_t *L = &lights[n_lights++];
        memset(L, 0, sizeof(*L));
        L->chan = f->chan;
        L->pos = pl->pos;
        L->axis = pl->floor ? V(0, 1, 0) : V(0, -1, 0);

        /* intensity and color */
        int dim = slot(f, f->off[O_DIM]);
        int r = slot(f, f->off[O_RED]), g = slot(f, f->off[O_GREEN]), b = slot(f, f->off[O_BLUE]);
        int w = slot(f, f->off[O_WHITE]);
        int wheel = f->wheel_off ? slot(f, f->wheel_off) : -1;
        v3 c = V(1, 1, 1);
        if (r >= 0 || g >= 0 || b >= 0 || w >= 0)
        {
            float wf = w >= 0 ? (float)w / 255 : 0;
            c = V((r > 0 ? (float)r / 255 : 0) + wf, (g > 0 ? (float)g / 255 : 0) + wf,
                  (b > 0 ? (float)b / 255 : 0) + wf);
        }
        else if (wheel >= 0 && f->n_wheel)
        {
            int best = -1; /* the entry at or below the value: its range starts there */
            for (int k = 0; k < f->n_wheel; k++)
                if (f->wheel[k][0] <= wheel && (best < 0 || f->wheel[k][0] > f->wheel[best][0]))
                    best = k;
            if (best < 0)
                best = 0;
            c = V(f->wheel[best][1] / 255.f, f->wheel[best][2] / 255.f, f->wheel[best][3] / 255.f);
        }
        float mx = fmaxf(c.x, fmaxf(c.y, c.z));
        if (mx > 1)
            c = mul(c, 1 / mx);
        L->color = c;
        L->level = dim >= 0 ? (float)dim / 255 : (mx > 0 ? 1 : 0);
        if (dim < 0 && mx <= 0)
            L->level = 0;

        /* direction */
        int pan = slot(f, f->off[O_PAN]), tilt = slot(f, f->off[O_TILT]);
        L->mover = pan >= 0 || tilt >= 0;
        if (L->mover)
        {
            float ph = pan >= 0 ? ((float)pan / 255 - 0.5f) * (float)(f->pan_range ? f->pan_range : 540) : 0;
            float th = tilt >= 0 ? ((float)tilt / 255 - 0.5f) * (float)(f->tilt_range ? f->tilt_range : 270) : 0;
            ph = (ph + pl->rot) * PI_F / 180, th = th * PI_F / 180;
            /* base axis +Y, front +Z; tilt leans toward the front, pan turns about the axis */
            v3 d = V(sinf(th) * sinf(ph), cosf(th), sinf(th) * cosf(ph));
            if (!pl->floor)
                d = V(-d.x, -d.y, d.z); /* hung: turned over about Z, front still faces the audience */
            L->dir = norm(d);
        }
        else
        {
            v3 aim = pl->has_aim ? pl->aim : V(pl->pos.x, 0, pl->pos.z - 3);
            L->dir = norm(sub(aim, pl->pos));
        }
        int focus = slot(f, f->off[O_FOCUS]);
        float beam = focus >= 0 ? pl->beam_min + (pl->beam_max - pl->beam_min) * (float)focus / 255
                                : (pl->beam_min + pl->beam_max) / 2;
        if (pl->beam_min == pl->beam_max)
            beam = pl->beam_min;
        L->half = beam / 2 * PI_F / 180;
        /* head center hangs 0.35 m from the mount; the lens is 0.15 m out along the beam */
        v3 head = add(L->pos, mul(L->axis, L->mover ? 0.35f : 0.2f));
        L->lens = add(head, mul(L->dir, 0.16f));
    }
}

/* -------------------------------------------------------------- geometry */

typedef struct { float *v; int n, cap, stride; } vbuf_t;
static vbuf_t surf_buf = {0, 0, 0, 13}, beam_buf = {0, 0, 0, 10}, text_buf = {0, 0, 0, 7};

static float *vb_add(vbuf_t *b)
{
    if (b->n == b->cap)
    {
        b->cap = b->cap ? b->cap * 2 : 4096;
        b->v = realloc(b->v, sizeof(float) * (size_t)b->cap * (size_t)b->stride);
    }
    return b->v + (size_t)b->n++ * (size_t)b->stride;
}

/* flags: 0 lit by the rig, 1 unlit (bodies), 2 lit floor with a grid */
static void sv(v3 p, v3 n, v3 c, v3 e, float flag)
{
    float *v = vb_add(&surf_buf);
    float t[13] = {p.x, p.y, p.z, n.x, n.y, n.z, c.x, c.y, c.z, e.x, e.y, e.z, flag};
    memcpy(v, t, sizeof(t));
}
static void quad(v3 a, v3 b, v3 c, v3 d, v3 n, v3 col, v3 em, float flag)
{
    sv(a, n, col, em, flag), sv(b, n, col, em, flag), sv(c, n, col, em, flag);
    sv(a, n, col, em, flag), sv(c, n, col, em, flag), sv(d, n, col, em, flag);
}
/* box around c with half extents along unit axes u, v, w */
static void box(v3 c, v3 u, v3 v, v3 w, float hu, float hv, float hw, v3 col, v3 em_front, float flag)
{
    v3 U = mul(u, hu), Vv = mul(v, hv), W = mul(w, hw), none = V(0, 0, 0);
    for (int s = -1; s <= 1; s += 2)
    {
        v3 cu = add(c, mul(U, (float)s));
        quad(add(cu, add(Vv, W)), add(cu, sub(W, Vv)), sub(cu, add(Vv, W)), add(cu, sub(Vv, W)), mul(u, (float)s), col, none, flag);
        v3 cv = add(c, mul(Vv, (float)s));
        quad(add(cv, add(U, W)), add(cv, sub(U, W)), sub(cv, add(U, W)), add(cv, sub(W, U)), mul(v, (float)s), col, none, flag);
        v3 cw = add(c, mul(W, (float)s));
        quad(add(cw, add(U, Vv)), add(cw, sub(Vv, U)), sub(cw, add(U, Vv)), add(cw, sub(U, Vv)), mul(w, (float)s), col,
             s > 0 ? em_front : none, flag);
    }
}

/* ------------------------------------------------------- classroom venue */

/* The tiered Y2E2 lecture room: the same model as viz/blender/classroom.py
 * (keep the two in step). Symmetric about x = 0; sizes estimated from photos.
 * Walls between the camera and the room are left out, so it can be seen from
 * outside. */
#define CR_W 12.0f
#define CR_D 11.0f
#define CR_H 3.8f
#define CR_ZC -4.5f /* center of the row arcs */
#define CR_RISE 0.2f
static const float cr_rows[] = {3.6f, 4.8f, 6.0f, 7.2f, 8.4f}; /* radius where each row's tier starts */
#define CR_NROWS 5

static v3 cam_eye;
static float house = 0.25f; /* ambient light; the ceiling panels glow with it */

static v3 C(float r, float g, float b) { return V(r / 255, g / 255, b / 255); }
static v3 polar(float r, float a, float y) { return V(r * sinf(a), y, CR_ZC + r * cosf(a)); }

/* distance from the arc center to the walls at angle a (0 = toward the back) */
static float cr_rmax(float a)
{
    float s = sinf(a), c = cosf(a), r = 1e9f;
    if (fabsf(s) > 1e-6f)
        r = fminf(r, (CR_W / 2) / fabsf(s));
    if (c > 1e-6f)
        r = fminf(r, (CR_D / 2 - CR_ZC) / c);
    return r;
}

/* an axis-aligned box between two corners; em lights its +z face */
static void abox(float x0, float y0, float z0, float x1, float y1, float z1, v3 col, v3 em)
{
    box(V((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2), V(1, 0, 0), V(0, 1, 0), V(0, 0, 1),
        fabsf(x1 - x0) / 2, fabsf(y1 - y0) / 2, fabsf(z1 - z0) / 2, col, em, 0);
}
static void xbox(float x0, float y0, float z0, float x1, float y1, float z1, v3 col) /* corners in any order */
{
    abox(fminf(x0, x1), y0, z0, fmaxf(x0, x1), y1, z1, col, V(0, 0, 0));
}

static void classroom(void)
{
    const float hw = CR_W / 2, hd = CR_D / 2, H = CR_H, step = PI_F / 180;
    v3 none = V(0, 0, 0), up = V(0, 1, 0);
    v3 concrete = C(110, 108, 104), carpet = C(70, 70, 72), riser = C(50, 50, 52), tan = C(214, 178, 132),
       white = C(225, 224, 218), board = C(240, 240, 238), dark = C(48, 38, 32), glass = C(30, 36, 44),
       orange = C(170, 80, 45), red = C(150, 45, 35), wood = C(222, 196, 150), seat = C(160, 82, 45),
       metal = C(150, 150, 155);
    int front = cam_eye.z > -hd, back = cam_eye.z < hd, ceiling = cam_eye.y < H;

    quad(V(-hw, 0, -hd), V(-hw, 0, hd), V(hw, 0, hd), V(hw, 0, -hd), up, concrete, none, 0);
    if (ceiling)
    {
        quad(V(-hw, H, -hd), V(hw, H, -hd), V(hw, H, hd), V(-hw, H, hd), V(0, -1, 0), white, none, 0);
        v3 glow = mul(V(1, .98f, .94f), 0.3f + 2.5f * house);
        for (float x = -3.6f; x < 4; x += 2.4f)
            for (float z = -4.0f; z < 4; z += 2.5f)
                quad(V(x - .3f, H - .01f, z - .6f), V(x + .3f, H - .01f, z - .6f), V(x + .3f, H - .01f, z + .6f),
                     V(x - .3f, H - .01f, z + .6f), V(0, -1, 0), none, glow, 1);
        box(V(0, 3.62f, 0.5f), V(1, 0, 0), V(0, 1, 0), V(0, 0, 1), 0.03f, 0.18f, 0.03f, metal, none, 0);
        box(V(0, 3.36f, 0.5f), V(1, 0, 0), V(0, 1, 0), V(0, 0, 1), 0.25f, 0.085f, 0.2f, white, none, 0);
    }

    /* front wall: tan, whiteboards and tray, the screen, speakers, a glass door and exit sign in each corner */
    if (front)
    {
        float fz = -hd + 0.02f;
        quad(V(-hw, 0, -hd), V(-hw, H, -hd), V(hw, H, -hd), V(hw, 0, -hd), V(0, 0, 1), tan, none, 0);
        abox(-4.2f, 0.85f, fz, 4.2f, 2.15f, fz + 0.03f, board, none);
        abox(-4.2f, 0.82f, fz, 4.2f, 0.86f, fz + 0.09f, metal, none);
        abox(-1.9f, 1.75f, -hd + 0.25f, 1.9f, 3.65f, -hd + 0.26f, C(235, 235, 235), none);
        abox(-2.0f, 3.65f, -hd + 0.15f, 2.0f, 3.8f, -hd + 0.35f, dark, none);
        for (int s = -1; s <= 1; s += 2)
        {
            float f = (float)s;
            xbox(f * 2.45f, 2.7f, fz, f * 2.75f, 3.1f, fz + 0.25f, white);
            xbox(f * 4.45f, 0, fz, f * 5.95f, 3.0f, fz + 0.06f, dark);
            xbox(f * 4.6f, 0.05f, fz + 0.06f, f * 5.5f, 2.3f, fz + 0.08f, glass);
            xbox(f * 5.6f, 0.05f, fz + 0.06f, f * 5.85f, 2.85f, fz + 0.08f, glass);
            xbox(f * 4.6f, 2.4f, fz + 0.06f, f * 5.5f, 2.85f, fz + 0.08f, glass);
            abox(fminf(f * 4.85f, f * 5.25f), 3.1f, fz, fmaxf(f * 4.85f, f * 5.25f), 3.3f, fz + 0.08f, C(120, 10, 5), V(1, .12f, .08f));
        }
    }
    /* side walls: white, an orange panel near the front, two windows toward the back */
    for (int s = -1; s <= 1; s += 2)
    {
        float f = (float)s, wx = f * hw;
        if (s < 0 ? cam_eye.x < -hw : cam_eye.x > hw)
            continue;
        quad(V(wx, 0, -hd), V(wx, H, -hd), V(wx, H, hd), V(wx, 0, hd), V(-f, 0, 0), white, none, 0);
        float x0 = wx - f * 0.05f, x1 = wx - f * 0.02f;
        xbox(x0, 1.0f, -4.6f, x1, 2.7f, -2.4f, orange);
        const float win[2][2] = {{0.6f, 2.4f}, {3.2f, 5.0f}};
        for (int k = 0; k < 2; k++)
        {
            float z0 = win[k][0], z1 = win[k][1], g0 = wx - f * 0.07f;
            xbox(x0, 1.25f, z0 - 0.08f, x1, 3.45f, z1 + 0.08f, dark);
            xbox(g0, 1.33f, z0, x0, 3.37f, z1, glass);
            xbox(g0 - f * 0.01f, 2.6f, z0, x0, 2.66f, z1, dark);
            xbox(g0 - f * 0.01f, 1.33f, (z0 + z1) / 2 - 0.03f, x0, 3.37f, (z0 + z1) / 2 + 0.03f, dark);
        }
    }
    /* back wall: white, the red panel above the top row */
    float top = (CR_NROWS - 1) * CR_RISE;
    if (back)
    {
        quad(V(-hw, 0, hd), V(hw, 0, hd), V(hw, H, hd), V(-hw, H, hd), V(0, 0, -1), white, none, 0);
        abox(-4.0f, top + 0.5f, hd - 0.05f, 4.0f, top + 2.1f, hd - 0.02f, red, none);
    }

    /* tiers: carpeted rings rising toward the back, clipped by the walls */
    for (int i = 0; i < CR_NROWS; i++)
    {
        float r0 = cr_rows[i], r1 = i + 1 < CR_NROWS ? cr_rows[i + 1] : 1e9f, h = (float)i * CR_RISE + 0.002f;
        for (int k = 0; k < 180; k++)
        {
            float a0 = -PI_F / 2 + (float)k * step, a1 = a0 + step, m0 = cr_rmax(a0), m1 = cr_rmax(a1);
            if (r0 >= m0 && r0 >= m1)
                continue;
            float ri0 = fminf(r0, m0), ri1 = fminf(r0, m1), ro0 = fminf(r1, m0), ro1 = fminf(r1, m1);
            quad(polar(ri0, a0, h), polar(ri1, a1, h), polar(ro1, a1, h), polar(ro0, a0, h), up, carpet, none, 0);
            if (i)
            {
                float am = (a0 + a1) / 2;
                quad(polar(ri0, a0, h - CR_RISE), polar(ri1, a1, h - CR_RISE), polar(ri1, a1, h), polar(ri0, a0, h),
                     V(-sinf(am), 0, -cosf(am)), riser, none, 0);
            }
        }
    }
    /* each row: a curved desk with a modesty panel, chairs behind it facing the front */
    for (int i = 0; i < CR_NROWS; i++)
    {
        float r = cr_rows[i], h = (float)i * CR_RISE, ri = r + 0.05f, ro = r + 0.52f;
        float top_y = h + 0.76f, bot = h + 0.72f;
        float amax = asinf(fminf(1, (hw - 1.1f) / ro));
        int n = (int)(2 * amax / step);
        for (int k = 0; k < n; k++)
        {
            float a0 = -amax + 2 * amax * (float)k / (float)n, a1 = -amax + 2 * amax * (float)(k + 1) / (float)n;
            float am = (a0 + a1) / 2;
            v3 out = V(sinf(am), 0, cosf(am));
            quad(polar(ri, a0, top_y), polar(ri, a1, top_y), polar(ro, a1, top_y), polar(ro, a0, top_y), up, wood, none, 0);
            quad(polar(ri, a0, h), polar(ri, a1, h), polar(ri, a1, top_y), polar(ri, a0, top_y), mul(out, -1), wood, none, 0);
            quad(polar(ro, a0, bot), polar(ro, a1, bot), polar(ro, a1, top_y), polar(ro, a0, top_y), out, wood, none, 0);
        }
        float rc = r + 0.95f;
        amax = asinf(fminf(1, (hw - 1.2f) / rc));
        int count = (int)(2 * amax * rc / 0.68f);
        for (int k = 0; k <= count; k++)
        {
            float a = count ? -amax + 2 * amax * (float)k / (float)count : 0;
            v3 out = V(sinf(a), 0, cosf(a)), side = V(cosf(a), 0, -sinf(a)), base = polar(rc, a, h);
            box(add(base, V(0, 0.46f, 0)), side, up, out, 0.23f, 0.035f, 0.22f, seat, none, 0);
            box(add(add(base, V(0, 0.76f, 0)), mul(out, 0.22f)), side, up, out, 0.22f, 0.22f, 0.025f, seat, none, 0);
            box(add(base, V(0, 0.22f, 0)), side, up, out, 0.025f, 0.22f, 0.025f, metal, none, 0);
        }
    }
    abox(0.5f, 0, -3.95f, 2.0f, 0.95f, -3.35f, white, none); /* lectern */
}

static void build_scene(void)
{
    surf_buf.n = 0;
    v3 up = V(0, 1, 0), dark = V(0.30f, 0.30f, 0.32f), none = V(0, 0, 0);
    float hw = stage_w / 2, hd = stage_d / 2;
    if (venue_classroom)
        classroom();
    else
    {
    /* stage floor (gridded), house floor, back wall, side walls */
    quad(V(-hw, 0, -hd), V(-hw, 0, hd), V(hw, 0, hd), V(hw, 0, -hd), up, dark, none, 2);
    quad(V(-hw - 8, -1, hd), V(-hw - 8, -1, hd + 12), V(hw + 8, -1, hd + 12), V(hw + 8, -1, hd), up, V(.12f, .12f, .13f), none, 0);
    quad(V(-hw, 0, hd), V(-hw, -1, hd), V(hw, -1, hd), V(hw, 0, hd), V(0, 0, 1), V(.15f, .15f, .16f), none, 0);
    quad(V(-hw - 8, 0, -hd), V(hw + 8, 0, -hd), V(hw + 8, 10, -hd), V(-hw - 8, 10, -hd), V(0, 0, 1), V(.42f, .42f, .44f), none, 0);
    quad(V(-hw - 8, 0, -hd), V(-hw - 8, 10, -hd), V(-hw - 8, 10, hd), V(-hw - 8, 0, hd), V(1, 0, 0), V(.2f, .2f, .21f), none, 0);
    quad(V(hw + 8, 0, -hd), V(hw + 8, 0, hd), V(hw + 8, 10, hd), V(hw + 8, 10, -hd), V(-1, 0, 0), V(.2f, .2f, .21f), none, 0);
    }

    /* truss bars over hung fixtures: one per row (same height and depth) */
    int done[MAX_FIX] = {0};
    for (int i = 0; i < n_lights; i++)
    {
        if (done[i] || lights[i].axis.y > 0)
            continue;
        float lo = lights[i].pos.x, hi = lo;
        for (int k = i; k < n_lights; k++)
            if (!done[k] && lights[k].axis.y < 0 && fabsf(lights[k].pos.y - lights[i].pos.y) < 0.05f &&
                fabsf(lights[k].pos.z - lights[i].pos.z) < 0.05f)
            {
                done[k] = 1;
                lo = fminf(lo, lights[k].pos.x), hi = fmaxf(hi, lights[k].pos.x);
            }
        v3 c = V((lo + hi) / 2, lights[i].pos.y + 0.15f, lights[i].pos.z);
        box(c, V(1, 0, 0), V(0, 1, 0), V(0, 0, 1), (hi - lo) / 2 + 0.6f, 0.15f, 0.15f, V(.5f, .5f, .52f), none, 1);
    }

    /* bodies */
    for (int i = 0; i < n_lights; i++)
    {
        light_t *L = &lights[i];
        v3 body = V(.16f, .16f, .17f), lensc = mul(L->color, 0.2f + 1.5f * L->level);
        v3 u, w;
        if (L->mover)
        {
            v3 ax = L->axis;
            box(add(L->pos, mul(ax, 0.06f)), V(1, 0, 0), ax, V(0, 0, 1), 0.2f, 0.06f, 0.16f, body, none, 1);
            v3 head = add(L->pos, mul(ax, 0.35f));
            /* yoke: two arms beside the head, turned with pan */
            v3 side = norm(cross(ax, L->dir));
            if (fabsf(dot(ax, L->dir)) > 0.999f)
                side = V(1, 0, 0);
            for (int s = -1; s <= 1; s += 2)
                box(add(add(L->pos, mul(ax, 0.22f)), mul(side, 0.17f * (float)s)), side, ax, norm(cross(side, ax)),
                    0.02f, 0.16f, 0.05f, body, none, 1);
            basis(L->dir, &u, &w);
            box(head, u, w, L->dir, 0.12f, 0.12f, 0.16f, body, lensc, 1);
        }
        else
        {
            basis(L->dir, &u, &w);
            box(add(L->pos, mul(L->axis, 0.2f)), u, w, L->dir, 0.11f, 0.11f, 0.17f, body, lensc, 1);
            box(add(L->pos, mul(L->axis, 0.08f)), V(1, 0, 0), L->axis, V(0, 0, 1), 0.02f, 0.08f, 0.02f, body, none, 1);
        }
    }
}

/* distance along the beam to the first wall, floor or ceiling */
static float beam_length(v3 o, v3 d)
{
    float t = 40;
    if (venue_classroom) /* the room's box; the rows clip the beam by depth */
    {
        if (d.y < -1e-4f)
            t = fminf(t, -o.y / d.y);
        if (d.y > 1e-4f)
            t = fminf(t, (CR_H - o.y) / d.y);
        if (fabsf(d.x) > 1e-4f)
            t = fminf(t, ((d.x > 0 ? CR_W : -CR_W) / 2 - o.x) / d.x);
        if (fabsf(d.z) > 1e-4f)
            t = fminf(t, ((d.z > 0 ? CR_D : -CR_D) / 2 - o.z) / d.z);
        return fmaxf(t, 0.1f);
    }
    float hw = stage_w / 2 + 8, hd = stage_d / 2;
    if (d.y < -1e-4f)
        t = fminf(t, (o.z + d.z * (0 - o.y) / d.y) > hd ? (-1 - o.y) / d.y : (0 - o.y) / d.y);
    if (d.z < -1e-4f)
        t = fminf(t, (-hd - o.z) / d.z);
    if (d.x < -1e-4f)
        t = fminf(t, (-hw - o.x) / d.x);
    if (d.x > 1e-4f)
        t = fminf(t, (hw - o.x) / d.x);
    return fmaxf(t, 0.1f);
}

static void bv(v3 p, v3 n, v3 c, float t)
{
    float *v = vb_add(&beam_buf);
    float a[10] = {p.x, p.y, p.z, n.x, n.y, n.z, c.x, c.y, c.z, t};
    memcpy(v, a, sizeof(a));
}

static void build_beams(void)
{
    beam_buf.n = 0;
    for (int i = 0; i < n_lights; i++)
    {
        light_t *L = &lights[i];
        if (L->level <= 0.003f || dot(L->color, L->color) < 1e-4f)
            continue;
        /* drawn on past the first surface (the depth test cuts it there), so a beam
         * landing at a slant ends on the surface instead of on a flat disk in the air */
        float hit = beam_length(L->lens, L->dir), len = hit * 1.8f + 1, r0 = 0.07f;
        float r1 = r0 + len * tanf(L->half), t1 = len / hit;
        /* the same light spread wider is dimmer per meter of haze */
        float k = 0.3f / (0.15f + tanf(L->half)) / (1 + 0.15f * (r0 + hit * tanf(L->half)));
        v3 c = mul(L->color, L->level * k);
        v3 u, w;
        basis(L->dir, &u, &w);
        v3 end = add(L->lens, mul(L->dir, len));
        const int SEG = 40;
        for (int s = 0; s < SEG; s++)
        {
            float a0 = 2 * PI_F * (float)s / SEG, a1 = 2 * PI_F * (float)(s + 1) / SEG;
            v3 n0 = add(mul(u, cosf(a0)), mul(w, sinf(a0))), n1 = add(mul(u, cosf(a1)), mul(w, sinf(a1)));
            v3 p0 = add(L->lens, mul(n0, r0)), p1 = add(L->lens, mul(n1, r0));
            v3 q0 = add(end, mul(n0, r1)), q1 = add(end, mul(n1, r1));
            bv(p0, n0, c, 0), bv(q0, n0, c, t1), bv(q1, n1, c, t1);
            bv(p0, n0, c, 0), bv(q1, n1, c, t1), bv(p1, n1, c, 0);
        }
    }
}

/* ---------------------------------------------------------------- shaders */

static const char *surf_vs =
    "#version 330 core\n"
    "layout(location=0) in vec3 p; layout(location=1) in vec3 n; layout(location=2) in vec3 c;\n"
    "layout(location=3) in vec3 e; layout(location=4) in float f;\n"
    "uniform mat4 mvp; out vec3 vp, vn, vc, ve; out float vf;\n"
    "void main(){ vp=p; vn=n; vc=c; ve=e; vf=f; gl_Position=mvp*vec4(p,1); }\n";
static const char *surf_fs =
    "#version 330 core\n"
    "#define MAXL 128\n"
    "in vec3 vp, vn, vc, ve; in float vf; out vec4 o;\n"
    "uniform int nl; uniform vec3 lpos[MAXL], ldir[MAXL], lcol[MAXL]; uniform vec2 lcos[MAXL];\n"
    "uniform float amb, expo;\n"
    "void main(){\n"
    "  vec3 n=normalize(vn), c=vc, acc=vec3(amb);\n"
    "  if (vf>1.5){ vec2 g=abs(fract(vp.xz+0.5)-0.5)/fwidth(vp.xz); float l=1.0-min(min(g.x,g.y),1.0); c*=1.0+0.35*l; }\n"
    "  if (vf>0.5&&vf<1.5) acc=vec3(0.35+0.9*max(dot(n,normalize(vec3(0.3,1.0,0.6))),0.0));\n"
    "  else for(int i=0;i<nl;i++){\n"
    "    vec3 L=vp-lpos[i]; float d2=dot(L,L); vec3 ln=L*inversesqrt(d2);\n"
    "    float s=smoothstep(lcos[i].x,lcos[i].y,dot(ln,ldir[i]));\n"
    "    acc+=lcol[i]*s*max(dot(n,-ln),0.0)/(d2+1.0);\n"
    "  }\n"
    "  vec3 col=(c*acc+ve)*expo; o=vec4(vec3(1.0)-exp(-col),1);\n"
    "}\n";
static const char *beam_vs =
    "#version 330 core\n"
    "layout(location=0) in vec3 p; layout(location=1) in vec3 n; layout(location=2) in vec3 c; layout(location=3) in float t;\n"
    "uniform mat4 mvp; out vec3 vp, vn, vc; out float vt;\n"
    "void main(){ vp=p; vn=n; vc=c; vt=t; gl_Position=mvp*vec4(p,1); }\n";
static const char *beam_fs =
    "#version 330 core\n"
    "in vec3 vp, vn, vc; in float vt; out vec4 o; uniform vec3 eye; uniform float haze;\n"
    "void main(){\n"
    "  float f=abs(dot(normalize(vn),normalize(eye-vp))); f=f*f;\n"
    "  float a=haze*f*max(1.0-0.75*vt,0.1)*smoothstep(0.0,0.04,vt+0.002);\n"
    "  o=vec4(vc*a,1);\n"
    "}\n";
static const char *text_vs =
    "#version 330 core\n"
    "layout(location=0) in vec2 p; layout(location=1) in vec2 uv; layout(location=2) in vec3 c;\n"
    "uniform vec2 screen; out vec2 vuv; out vec3 vc;\n"
    "void main(){ vuv=uv; vc=c; gl_Position=vec4(p.x/screen.x*2.0-1.0, 1.0-p.y/screen.y*2.0, 0, 1); }\n";
static const char *text_fs =
    "#version 330 core\n"
    "in vec2 vuv; in vec3 vc; out vec4 o; uniform sampler2D font;\n"
    "void main(){ float a=texture(font,vuv).r; if (vuv.x<0.0) a=0.6; o=vec4(vc*(vuv.x<0.0?0.0:1.0),a); }\n";

static GLuint compile(const char *vs, const char *fs)
{
    GLuint p = glCreateProgram();
    const char *src[2] = {vs, fs};
    GLenum kind[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    for (int i = 0; i < 2; i++)
    {
        GLuint s = glCreateShader(kind[i]);
        glShaderSource(s, 1, &src[i], 0);
        glCompileShader(s);
        GLint ok;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok)
        {
            char log[2048];
            glGetShaderInfoLog(s, sizeof(log), 0, log);
            fprintf(stderr, "[viz] shader: %s\n", log);
            exit(1);
        }
        glAttachShader(p, s);
    }
    glLinkProgram(p);
    GLint ok;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[2048];
        glGetProgramInfoLog(p, sizeof(log), 0, log);
        fprintf(stderr, "[viz] link: %s\n", log);
        exit(1);
    }
    return p;
}

static void make_vao(GLuint *vao, GLuint *vbo, int stride, const int *sizes, int n)
{
    glGenVertexArrays(1, vao);
    glGenBuffers(1, vbo);
    glBindVertexArray(*vao);
    glBindBuffer(GL_ARRAY_BUFFER, *vbo);
    int at = 0;
    for (int i = 0; i < n; i++)
    {
        glEnableVertexAttribArray((GLuint)i);
        glVertexAttribPointer((GLuint)i, sizes[i], GL_FLOAT, GL_FALSE, stride * 4, (void *)(intptr_t)(at * 4));
        at += sizes[i];
    }
}

static void upload(GLuint vao, GLuint vbo, const vbuf_t *b)
{
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * (size_t)b->n * (size_t)b->stride), b->v, GL_STREAM_DRAW);
}

/* ------------------------------------------------------------------- text */

static void glyph_quad(float x, float y, float w, float h, float u0, float u1, v3 c)
{
    float q[6][4] = {{x, y, u0, 0}, {x + w, y, u1, 0}, {x + w, y + h, u1, 1},
                     {x, y, u0, 0}, {x + w, y + h, u1, 1}, {x, y + h, u0, 1}};
    for (int i = 0; i < 6; i++)
    {
        float *v = vb_add(&text_buf);
        float a[7] = {q[i][0], q[i][1], q[i][2], q[i][3], c.x, c.y, c.z};
        memcpy(v, a, sizeof(a));
    }
}
/* text at (x, y) in pixels, `s` times the 8x16 font; with a dark box behind if bg */
static void text(float x, float y, float s, v3 c, int bg, const char *str)
{
    float w = 8 * s * (float)strlen(str), h = 16 * s;
    if (bg)
        glyph_quad(x - 3, y - 1, w + 6, h + 2, -1, -1, c);
    for (const char *p = str; *p; p++, x += 8 * s)
    {
        int g = (unsigned char)*p;
        if (g < 0x20 || g > 0x7f)
            g = '?';
        g -= 0x20;
        glyph_quad(x, y, 8 * s, h, (float)g / 96, (float)(g + 1) / 96, c);
    }
}

/* ------------------------------------------------------------------- main */

static float yaw, pitch, dist;
static v3 target;
static void view_reset(void)
{
    if (venue_classroom) /* standing behind the top row */
        yaw = 0, pitch = 0.1f, dist = 7.2f, target = V(0, 1.6f, -2.2f);
    else
        yaw = 0, pitch = 0.32f, dist = 17, target = V(0, 2, 0);
}

int main(int argc, char **argv)
{
    if (argc > 1)
        snprintf(stage_path, sizeof(stage_path), "%s", argv[1]);
    else
    {
        char exe[400] = "";
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        exe[n > 0 ? n : 0] = 0;
        char *slash = strrchr(exe, '/');
        if (slash)
            slash[1] = 0;
        snprintf(stage_path, sizeof(stage_path), "%sstage.txt", exe);
    }
    stage_load();
    const char *port = getenv("PTC_VIZ_PORT");
    net_open(port && *port ? atoi(port) : VIZ_PORT);

    if (SDL_Init(SDL_INIT_VIDEO) < 0)
    {
        fprintf(stderr, "[viz] SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_Window *win = SDL_CreateWindow("PTC stage preview", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win)
    {
        fprintf(stderr, "[viz] window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx)
    {
        fprintf(stderr, "[viz] GL 3.3: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    glewExperimental = GL_TRUE;
    glewInit();
    glGetError(); /* glew's harmless GL_INVALID_ENUM on core profiles */

    GLuint sp = compile(surf_vs, surf_fs), bp = compile(beam_vs, beam_fs), tp = compile(text_vs, text_fs);
    GLuint svao, svbo, bvao, bvbo, tvao, tvbo;
    int ss[] = {3, 3, 3, 3, 1}, bs[] = {3, 3, 3, 1}, ts[] = {2, 2, 3};
    make_vao(&svao, &svbo, 13, ss, 5);
    make_vao(&bvao, &bvbo, 10, bs, 4);
    make_vao(&tvao, &tvbo, 7, ts, 3);

    /* font atlas: 96 glyphs of 8x16 in a row */
    static uint8_t atlas[16][96 * 8];
    for (int g = 0; g < 96; g++)
        for (int row = 0; row < 16; row++)
        {
            uint8_t bits = (uint8_t)gui_font[2 + g * 16 + row];
            for (int x = 0; x < 8; x++)
                atlas[row][g * 8 + x] = (bits >> (7 - x)) & 1 ? 255 : 0;
        }
    GLuint font;
    glGenTextures(1, &font);
    glBindTexture(GL_TEXTURE_2D, font);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 96 * 8, 16, 0, GL_RED, GL_UNSIGNED_BYTE, atlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    view_reset();
    float haze = 0.6f, expo = 1.0f;
    int labels = 1, beams = 1, running = 1;
    uint32_t stage_check = 0;

    while (running)
    {
        SDL_Event ev;
        while (SDL_PollEvent(&ev))
        {
            if (ev.type == SDL_QUIT)
                running = 0;
            else if (ev.type == SDL_MOUSEMOTION)
            {
                if (ev.motion.state & SDL_BUTTON_LMASK)
                {
                    yaw -= (float)ev.motion.xrel * 0.006f;
                    pitch = fminf(1.5f, fmaxf(-0.2f, pitch + (float)ev.motion.yrel * 0.006f));
                }
                else if (ev.motion.state & (SDL_BUTTON_RMASK | SDL_BUTTON_MMASK))
                {
                    v3 right = V(cosf(yaw), 0, -sinf(yaw));
                    float k = dist * 0.0015f;
                    target = add(target, mul(right, -(float)ev.motion.xrel * k));
                    target.y = fmaxf(0, target.y + (float)ev.motion.yrel * k);
                }
            }
            else if (ev.type == SDL_MOUSEWHEEL)
                dist = fminf(60, fmaxf(2, dist * powf(0.9f, (float)ev.wheel.y)));
            else if (ev.type == SDL_KEYDOWN)
                switch (ev.key.keysym.sym)
                {
                case SDLK_ESCAPE: running = 0; break;
                case SDLK_LEFTBRACKET: haze = fmaxf(0, haze - 0.1f); break;
                case SDLK_RIGHTBRACKET: haze = fminf(3, haze + 0.1f); break;
                case SDLK_MINUS: expo = fmaxf(0.1f, expo / 1.25f); break;
                case SDLK_EQUALS: expo = fminf(10, expo * 1.25f); break;
                case SDLK_COMMA: house = fmaxf(0, house - 0.05f); break;
                case SDLK_PERIOD: house = fminf(1, house + 0.05f); break;
                case SDLK_l: labels = !labels; break;
                case SDLK_b: beams = !beams; break;
                case SDLK_HOME: view_reset(); break;
                case SDLK_f:
                    if (venue_classroom)
                        view_reset();
                    else
                        yaw = 0, pitch = 0.05f, dist = 15, target = V(0, 2.5f, 0);
                    break;
                case SDLK_t: yaw = 0, pitch = 1.5f, dist = 16, target = V(0, 0, 0); break;
                }
        }

        uint32_t now = SDL_GetTicks();
        net_poll();
        if (now - stage_check > 500)
        {
            stage_check = now;
            struct stat st;
            if (stat(stage_path, &st) == 0 ? st.st_mtime != stage_mtime : n_places > 0)
                stage_load();
        }

        cam_eye = add(target, V(dist * cosf(pitch) * sinf(yaw), dist * sinf(pitch), dist * cosf(pitch) * cosf(yaw)));
        build_lights();
        build_scene();
        build_beams();

        int w, h;
        SDL_GL_GetDrawableSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.02f, 0.02f, 0.025f, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        mat4 proj, view, mvp;
        perspective(proj, 50 * PI_F / 180, (float)w / (float)(h ? h : 1), 0.1f, 200);
        v3 eye = add(target, V(dist * cosf(pitch) * sinf(yaw), dist * sinf(pitch), dist * cosf(pitch) * cosf(yaw)));
        look_at(view, eye, target, V(0, 1, 0));
        mat_mul(mvp, proj, view);

        /* lights for the surfaces */
        static float lpos[MAX_LIGHTS * 3], ldir[MAX_LIGHTS * 3], lcol[MAX_LIGHTS * 3], lcos[MAX_LIGHTS * 2];
        int nl = 0;
        for (int i = 0; i < n_lights && nl < MAX_LIGHTS; i++)
        {
            light_t *L = &lights[i];
            if (L->level <= 0.003f)
                continue;
            /* same output into a wider cone: less light per square meter */
            float spread = (1 - cosf(12.5f * PI_F / 180)) / (1 - cosf(L->half));
            float k = 60 * L->level * fminf(spread, 8);
            memcpy(lpos + nl * 3, &L->lens, 12);
            memcpy(ldir + nl * 3, &L->dir, 12);
            lcol[nl * 3] = L->color.x * k, lcol[nl * 3 + 1] = L->color.y * k, lcol[nl * 3 + 2] = L->color.z * k;
            lcos[nl * 2] = cosf(L->half * 1.08f), lcos[nl * 2 + 1] = cosf(L->half * 0.8f);
            nl++;
        }

        glEnable(GL_DEPTH_TEST);
        glEnable(GL_MULTISAMPLE);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        glUseProgram(sp);
        glUniformMatrix4fv(glGetUniformLocation(sp, "mvp"), 1, GL_FALSE, mvp);
        glUniform1i(glGetUniformLocation(sp, "nl"), nl);
        glUniform3fv(glGetUniformLocation(sp, "lpos"), nl, lpos);
        glUniform3fv(glGetUniformLocation(sp, "ldir"), nl, ldir);
        glUniform3fv(glGetUniformLocation(sp, "lcol"), nl, lcol);
        glUniform2fv(glGetUniformLocation(sp, "lcos"), nl, lcos);
        glUniform1f(glGetUniformLocation(sp, "amb"), house);
        glUniform1f(glGetUniformLocation(sp, "expo"), expo);
        upload(svao, svbo, &surf_buf);
        glDrawArrays(GL_TRIANGLES, 0, surf_buf.n);

        if (beams && beam_buf.n)
        {
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
            glDepthMask(GL_FALSE);
            glUseProgram(bp);
            glUniformMatrix4fv(glGetUniformLocation(bp, "mvp"), 1, GL_FALSE, mvp);
            glUniform3f(glGetUniformLocation(bp, "eye"), eye.x, eye.y, eye.z);
            glUniform1f(glGetUniformLocation(bp, "haze"), haze * expo);
            upload(bvao, bvbo, &beam_buf);
            glDrawArrays(GL_TRIANGLES, 0, beam_buf.n);
            glDepthMask(GL_TRUE);
        }

        /* overlay */
        text_buf.n = 0;
        float sc = (float)w / 1280 < 1 ? 1 : floorf((float)w / 1280 + 0.25f);
        if (labels)
            for (int i = 0; i < n_lights; i++)
            {
                light_t *L = &lights[i];
                v3 p = add(L->pos, mul(L->axis, L->axis.y > 0 ? 0.8f : -0.45f)); /* above the head, or above the truss */
                float x = mvp[0] * p.x + mvp[4] * p.y + mvp[8] * p.z + mvp[12];
                float y = mvp[1] * p.x + mvp[5] * p.y + mvp[9] * p.z + mvp[13];
                float ww = mvp[3] * p.x + mvp[7] * p.y + mvp[11] * p.z + mvp[15];
                if (ww <= 0.1f)
                    continue;
                char s[24];
                snprintf(s, sizeof(s), "%u %d%%", L->chan, (int)(L->level * 100 + 0.5f));
                float px = (x / ww * 0.5f + 0.5f) * (float)w, py = (0.5f - y / ww * 0.5f) * (float)h;
                text(px - 4 * sc * (float)strlen(s), py - 8 * sc, sc, L->level > 0 ? V(1, .85f, .3f) : V(.6f, .6f, .6f), 1, s);
            }
        char status[160];
        int alive = dmx_last_ms && now - dmx_last_ms < 2500;
        if (!patch_valid)
            snprintf(status, sizeof(status), "waiting for host.elf (Art-Net + patch on UDP %d)", port && *port ? atoi(port) : VIZ_PORT);
        else
            snprintf(status, sizeof(status), "%d fixture%s   %s   haze %.1f  exposure %.2f  house %.2f", n_patch,
                     n_patch == 1 ? "" : "s", alive ? "DMX live" : "no DMX", haze, expo, house);
        text(10 * sc, 8 * sc, sc, alive || !patch_valid ? V(.9f, .9f, .9f) : V(1, .4f, .3f), 1, status);
        text(10 * sc, (float)h - 26 * sc, sc, V(.6f, .6f, .65f), 1,
             "drag: orbit  right-drag: pan  wheel: zoom  [ ] haze  - = exposure  , . house light  L labels  B beams  F front  T top  Home");

        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(tp);
        glUniform2f(glGetUniformLocation(tp, "screen"), (float)w, (float)h);
        glBindTexture(GL_TEXTURE_2D, font);
        upload(tvao, tvbo, &text_buf);
        glDrawArrays(GL_TRIANGLES, 0, text_buf.n);

        SDL_GL_SwapWindow(win);
    }
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
