/*
 * The console UI, EOS style (CMD.md section 6, DESIGN_QA U1-U12, F25-F27).
 *
 *   y   0  tab strip                      F1 Live | F2 Cue List | F3 Patch | F4 DMX Output
 *   y  24  status bar                     link, current/next cue, fade, selection, uptime, DMX rate
 *   y  52  tab content
 *   y 640  command area                   tip / reply, command line, raw keys (F10)
 *
 * Live tab color code (F26): magenta = driven by an effect (the value shown is
 * the output), red = manual value, blue = fading up, green = fading down,
 * white = unchanged; selected channel numbers are highlighted, and channels
 * with an effect have "fx" in their header.
 */
#include "gui_engine.h"
#include "gui_config.h"
#include "keys.h"
#include "sb.h"

/* ---- colors ---- */
#define C_BG 0x000000
#define C_PANEL 0x161616
#define C_LINE 0x3a3a3a
#define C_TEXT 0xE0E0E0
#define C_DIM 0x808080
#define C_FAINT 0x4a4a4a
#define C_MANUAL 0xFF4040
#define C_UP 0x50A0FF
#define C_DOWN 0x40E040
#define C_SEL_BG 0xD8B000
#define C_SEL_FG 0x000000
#define C_CUR_BG 0x3a3000
#define C_CUR_FG 0xFFE040
#define C_NEXT_FG 0x60E8FF
#define C_OK 0x40E040
#define C_WARN 0xFFD030
#define C_ERR 0xFF4040
#define C_OFFLINE_BG 0xA01818
#define C_ONLINE_BG 0x1A7A2A
#define C_BUSY_BG 0x8A6A00
#define C_FX 0xE070FF

/* ---- layout ---- */
#define FW GUI_FONT_W
#define FH GUI_FONT_H
#define TABS_Y 0
#define STATUS_Y 24
#define CONTENT_Y 52
#define CMD_Y 640
#define CONTENT_H (CMD_Y - 4 - CONTENT_Y)
#define MARGIN 16

/* Live tiles */
#define LIVE_LEGEND_W 64
#define TILE_PITCH_X 76
#define TILE_W 72
#define TILE_PITCH_Y 72
#define TILES_PER_ROW ((RAW_FB_W - LIVE_LEGEND_W) / TILE_PITCH_X)

/* tables */
#define ROW_H 20

/* DMX grid */
#define DMX_COLS 32
#define DMX_LABEL_W 48
#define DMX_CELL_W 37
#define DMX_CELL_H 34

static const char *tab_names[TAB_COUNT] = {"Live", "Cue List", "Patch", "DMX Output"};

/* ---- small helpers ---- */

static int clampi(int v, int lo, int hi)
{
    if (v > hi)
        v = hi;
    if (v < lo)
        v = lo;
    return v;
}

static uint32_t pct(uint8_t v) { return ((uint32_t)v * 100 + 127) / 255; }

static uint32_t degrees(uint8_t v, uint32_t range) { return ((uint32_t)v * range + 127) / 255; }

static void sb_pad2(sb_t *sb, uint32_t v)
{
    if (v < 10)
        sb_putc(sb, '0');
    sb_putu(sb, v);
}

static void sb_intensity(sb_t *sb, uint8_t v)
{
    if (v == 255)
        sb_puts(sb, "FL");
    else
        sb_putu(sb, pct(v));
}

/* Draw `s` right-aligned so that it ends at x + w. */
static void text_right(const char *s, int x, int w, int y, uint32_t color)
{
    gui_draw_string_align_right(s, x + w, y, color);
}

static uint32_t status_color(cmd_status_t s)
{
    switch (s)
    {
    case CR_OK: return C_OK;
    case CR_WARN:
    case CR_CONFIRM: return C_WARN;
    case CR_INCOMPLETE: return C_DIM;
    case CR_EMPTY: return C_DIM;
    default: return C_ERR;
    }
}

/* Color of a value made of the props in `mask` (F26). A value that is
 * actually moving wins while its fade runs (a fade to the same value does not
 * count); otherwise a manual value stays red until the next cue. */
static uint32_t prop_color(const device_t *d, uint32_t mask)
{
    if (d->fx_mask & mask)
        return C_FX;
    uint32_t fading = d->fading & mask;
    for (int p = 0; p < PROP_COUNT; p++)
        if ((fading & (1u << p)) && d->fade[p].target != d->fade[p].start)
            return d->fade[p].target > d->fade[p].start ? C_UP : C_DOWN;
    if (d->manual & mask)
        return C_MANUAL;
    return C_TEXT;
}

static uint32_t scroll_slot(const gui_t *g)
{
    return g->tab == TAB_PATCH && g->patch_view ? TAB_COUNT + g->patch_view - 1 : (uint32_t)g->tab;
}

/* Clamp the current tab's scroll for `total` rows with `visible` on screen. */
static int scroll_rows(gui_t *g, int total, int visible)
{
    int32_t *s = &g->scroll[scroll_slot(g)];
    *s = clampi(*s, 0, total > visible ? total - visible : 0);
    g->page_rows = visible;
    return *s;
}

/* "rows a-b of n" hint at the top of the content area, ending at right_x. */
static void scroll_hint_at(int first, int shown, int total, int right_x)
{
    if (total <= shown)
        return;
    char buf[48];
    sb_t sb;
    sb_init(&sb, buf, sizeof(buf));
    sb_putu(&sb, first + 1);
    sb_putc(&sb, '-');
    sb_putu(&sb, first + shown > total ? total : first + shown);
    sb_puts(&sb, " of ");
    sb_putu(&sb, total);
    sb_puts(&sb, "  (Up/Down, Ctrl+F/B)");
    gui_draw_string_align_right(buf, right_x, CONTENT_Y, C_DIM);
}

static void scroll_hint(int first, int shown, int total) { scroll_hint_at(first, shown, total, RAW_FB_W - MARGIN); }

/* ---- public: state and keys ---- */

void gui_init(gui_t *g)
{
    memset(g, 0, sizeof(*g));
    g->tab = TAB_LIVE;
    g->page_rows = 1;
}

int gui_key(gui_t *g, int key)
{
    int32_t *s = &g->scroll[scroll_slot(g)];
    switch (key)
    {
    case KEY_F(1):
    case KEY_F(2):
    case KEY_F(3):
    case KEY_F(4):
    {
        gui_tab_t t = (gui_tab_t)(key - KEY_F(1));
        if (t == TAB_PATCH && g->tab == TAB_PATCH)
            g->patch_view = (uint8_t)((g->patch_view + 1) % PV_COUNT); /* F3 again: next sub-view */
        g->tab = t;
        return 1;
    }
    case KEY_F(10):
        g->debug_keys = !g->debug_keys;
        return 1;
    case KEY_LEFT:
    case KEY_RIGHT:
        if (g->tab == TAB_PATCH)
        {
            int v = (int)g->patch_view + (key == KEY_RIGHT ? 1 : -1);
            g->patch_view = (uint8_t)clampi(v, 0, PV_COUNT - 1);
        }
        return 1;
    case KEY_UP:
        *s -= 1;
        return 1;
    case KEY_DOWN:
        *s += 1;
        return 1;
    case KEY_PAGE_BACK:
        *s -= g->page_rows > 1 ? g->page_rows - 1 : 1;
        return 1;
    case KEY_PAGE_FWD:
        *s += g->page_rows > 1 ? g->page_rows - 1 : 1;
        return 1;
    }
    return 0; /* left to the platform (F12 boot, ...) */
}

/* ---- tab strip and status bar ---- */

static void render_tabs(gui_t *g)
{
    gui_draw_rect(0, TABS_Y, RAW_FB_W, 24, C_PANEL);
    int x = MARGIN;
    for (int t = 0; t < TAB_COUNT; t++)
    {
        char buf[32];
        sb_t sb;
        sb_init(&sb, buf, sizeof(buf));
        sb_puts(&sb, "F");
        sb_putu(&sb, t + 1);
        sb_puts(&sb, " ");
        sb_puts(&sb, tab_names[t]);
        if (t == TAB_PATCH)
        {
            static const char *pv[PV_COUNT] = {": Channels", ": Types", ": Effects"};
            sb_puts(&sb, pv[g->patch_view]);
        }
        int w = gui_text_width(buf) + 2 * FW;
        int active = (int)g->tab == t;
        if (active)
            gui_draw_rect(x, TABS_Y + 2, w, 22, 0x2c2c2c);
        gui_draw_rect(x, TABS_Y + 2, w, 2, active ? C_SEL_BG : C_FAINT);
        gui_draw_string(buf, x + FW, TABS_Y + 5, active ? C_TEXT : C_DIM);
        x += w + 4;
    }
    const char *right = g->debug_keys ? "F10 raw keys: on   F12 boot Pi" : "F10 raw keys   F12 boot Pi";
    gui_draw_string_align_right(right, RAW_FB_W - MARGIN, TABS_Y + 5, C_FAINT);
}

/* Overall progress of the running fades, 0..100, or -1 if none. */
static int fade_progress(show_engine_t *e)
{
    if (e->xf_active)
        return e->xf_pos / 10; /* the master fader's position */
    uint32_t start = 0, end = 0;
    int any = 0;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        device_t *d = e->chan[c];
        if (!d || !d->fading)
            continue;
        for (int p = 0; p < PROP_COUNT; p++)
        {
            if (!(d->fading & (1u << p)))
                continue;
            fade_t *f = &d->fade[p];
            if (!any || (int32_t)(f->start_ms - start) < 0)
                start = f->start_ms;
            if (!any || (int32_t)(f->end_ms - end) > 0)
                end = f->end_ms;
            any = 1;
        }
    }
    if (!any)
        return -1;
    if (end == start)
        return 100;
    int32_t done = (int32_t)(e->now_ms - start);
    if (done <= 0)
        return 0;
    uint32_t span = end - start;
    if ((uint32_t)done >= span)
        return 100;
    return (int)((uint32_t)done * 100u / span); /* fades are far below 42e6 ms */
}

/* Selection as written, with ascending runs collapsed: "1-5 7 12-10". */
static void sb_selection(sb_t *sb, show_engine_t *e, uint32_t max_len)
{
    uint32_t i = 0;
    while (i < e->sel_n)
    {
        if (sb->len > max_len)
        {
            sb_puts(sb, " ...");
            return;
        }
        uint32_t j = i;
        while (j + 1 < e->sel_n && e->sel[j + 1] == e->sel[j] + 1)
            j++;
        if (i)
            sb_putc(sb, ' ');
        sb_putu(sb, e->sel[i]);
        if (j > i)
        {
            sb_putc(sb, '-');
            sb_putu(sb, e->sel[j]);
        }
        i = j + 1;
    }
}

static void render_status(gui_t *g, show_engine_t *e)
{
    gui_draw_rect(0, STATUS_Y, RAW_FB_W, 24, C_BG);
    int y = STATUS_Y + 4;

    /* link pill (U10: unmistakable when there is no Pi) */
    const char *label;
    uint32_t bg;
    switch (g->link.state)
    {
    case LINK_ONLINE: label = " PI ONLINE "; bg = C_ONLINE_BG; break;
    case LINK_SYNCING: label = " SYNCING "; bg = C_BUSY_BG; break;
    case LINK_BOOTING: label = " BOOTING PI "; bg = C_BUSY_BG; break;
    default: label = " OFFLINE: local engine "; bg = C_OFFLINE_BG; break;
    }
    int w = gui_text_width(label);
    gui_draw_rect(MARGIN, STATUS_Y + 1, w, 22, bg);
    gui_draw_string(label, MARGIN, y, 0xFFFFFF);
    int x = MARGIN + w + 2 * FW;
    if (g->link.detail)
    {
        gui_draw_string(g->link.detail, x, y, C_DIM);
        x += gui_text_width(g->link.detail) + 2 * FW;
    }

    char buf[160];
    sb_t sb;
    sb_init(&sb, buf, sizeof(buf));
    sb_puts(&sb, "Cue " GUI_SGR("93"));
    if (e->current_cue)
        sb_cue(&sb, e->current_cue);
    else
        sb_puts(&sb, "-");
    sb_puts(&sb, GUI_SGR("0"));
    if (engine_is_modified(e))
        sb_puts(&sb, GUI_SGR("91") " (modified)" GUI_SGR("0"));
    sb_puts(&sb, "   Next " GUI_SGR("96"));
    cue_t *next = engine_next_cue(e, e->current_cue);
    if (next)
        sb_cue(&sb, next->number);
    else
        sb_puts(&sb, "-");
    sb_puts(&sb, GUI_SGR("0"));
    sb_puts(&sb, e->xf_active ? "   Master " : "   Fade ");
    gui_draw_string(buf, x, y, C_TEXT);
    x += gui_text_width(buf);

    /* fade bar */
    int prog = fade_progress(e);
    gui_draw_frame(x, y + 2, 102, 12, C_LINE);
    if (prog >= 0)
        gui_draw_rect(x + 1, y + 3, prog, 10, C_UP);
    x += 102 + FW;
    sb_init(&sb, buf, sizeof(buf));
    if (prog >= 0)
    {
        sb_putu(&sb, (uint32_t)prog);
        sb_puts(&sb, "%");
    }
    sb_puts(&sb, "   Sel ");
    if (e->sel_n)
        sb_selection(&sb, e, 40);
    else
        sb_puts(&sb, "-");
    gui_draw_string(buf, x, y, C_TEXT);

    /* right side: Pi uptime and DMX rate */
    sb_init(&sb, buf, sizeof(buf));
    sb_puts(&sb, "Uptime ");
    if (g->link.pi_uptime_ms)
    {
        uint32_t s = g->link.pi_uptime_ms / 1000;
        sb_putu(&sb, s / 3600);
        sb_putc(&sb, ':');
        sb_pad2(&sb, s / 60 % 60);
        sb_putc(&sb, ':');
        sb_pad2(&sb, s % 60);
    }
    else
        sb_puts(&sb, "--");
    sb_puts(&sb, "   DMX ");
    if (g->link.dmx_hz)
    {
        sb_putu(&sb, g->link.dmx_hz);
        sb_puts(&sb, " Hz");
    }
    else
        sb_puts(&sb, "--");
    gui_draw_string_align_right(buf, RAW_FB_W - MARGIN, y, C_DIM);

    /* the tempo, left of the uptime, with a square that lights on each beat */
    int left = RAW_FB_W - MARGIN - gui_text_width(buf) - 2 * FW;
    {
        char tb[24];
        sb_t ts;
        sb_init(&ts, tb, sizeof(tb));
        sb_putu(&ts, e->bpm_milli / 1000);
        sb_putc(&ts, '.');
        sb_putu(&ts, e->bpm_milli / 100 % 10);
        sb_puts(&ts, " BPM");
        int tw = gui_text_width(tb);
        left -= tw;
        gui_draw_string(tb, left, y, C_DIM);
        int64_t bm = (int64_t)(int32_t)(e->now_ms - e->beat_origin) * (int64_t)e->bpm_milli / 60000;
        int lit = ((bm % 1000) + 1000) % 1000 < 200;
        left -= FW + 12;
        gui_draw_rect(left, STATUS_Y + 7, 12, 12, lit ? 0xFFD040 : C_LINE);
        left -= 2 * FW;
    }

    /* blackout: as loud as the offline pill, left of the tempo */
    if (e->blackout)
    {
        static const char bo[] = " BLACKOUT ";
        int bw = gui_text_width(bo), bx = left - bw;
        gui_draw_rect(bx, STATUS_Y + 1, bw, 22, C_OFFLINE_BG);
        gui_draw_string(bo, bx, y, 0xFFFFFF);
    }

    gui_draw_rect(0, STATUS_Y + 24, RAW_FB_W, 1, g->link.state == LINK_OFFLINE ? C_OFFLINE_BG : C_LINE);
}

/* ---- F1 Live ---- */

static void render_tile(show_engine_t *e, uint32_t chan, device_t *d, int x, int y)
{
    char buf[24];
    sb_t sb;
    const fixture_type_t *t = engine_dev_type(e, d);

    /* channel number header */
    int sel = engine_is_selected(e, chan);
    gui_draw_rect(x, y, TILE_W, FH, sel ? C_SEL_BG : 0x262626);
    sb_init(&sb, buf, sizeof(buf));
    sb_putu(&sb, chan);
    gui_draw_string(buf, x + 4, y, sel ? C_SEL_FG : C_DIM);
    if (d->fx_mask)
        text_right("fx", x, TILE_W - 4, y, sel ? C_SEL_FG : C_FX);
    y += FH;
    gui_draw_rect(x, y, TILE_W, 3 * FH, C_PANEL);

    if (!t)
    {
        sb_init(&sb, buf, sizeof(buf));
        sb_puts(&sb, "type ");
        sb_putu(&sb, d->type);
        gui_draw_string(buf, x + 4, y, C_ERR);
        gui_draw_string("undef", x + 4, y + FH, C_ERR);
        return;
    }

    /* intensity */
    if (engine_has_prop(t, P_DIM))
    {
        sb_init(&sb, buf, sizeof(buf));
        sb_intensity(&sb, engine_out(d, P_DIM));
        text_right(buf, x, TILE_W - 4, y, prop_color(d, 1u << P_DIM));
    }
    else
        text_right("--", x, TILE_W - 4, y, C_FAINT);
    y += FH;

    /* color swatch and focus */
    uint32_t cmask = (1u << P_RED) | (1u << P_GREEN) | (1u << P_BLUE) | (1u << P_WHITE);
    if (engine_has_prop(t, P_RED) || engine_has_prop(t, P_GREEN) || engine_has_prop(t, P_BLUE) ||
        engine_has_prop(t, P_WHITE))
    {
        uint32_t w = engine_out(d, P_WHITE), rgb = 0;
        for (int k = 0; k < 3; k++)
        {
            uint32_t v = engine_out(d, (prop_t)(P_RED + k)) + w;
            rgb = (rgb << 8) | (v > 255 ? 255 : v);
        }
        int wi = engine_wheel_pick(t, d);
        if (wi >= 0 && !t->offset[P_RED] && !t->offset[P_GREEN] && !t->offset[P_BLUE])
        {
            /* wheel-only fixture: show the color it is really on */
            const wheel_slot_t *ws = &t->wheel[wi];
            rgb = ((uint32_t)ws->r << 16) | ((uint32_t)ws->g << 8) | ws->b;
        }
        uint32_t c = prop_color(d, cmask);
        gui_draw_rect(x + 4, y + 2, 28, 12, rgb);
        gui_draw_frame(x + 3, y + 1, 30, 14, c == C_TEXT ? C_LINE : c);
    }
    if (engine_has_prop(t, P_FOCUS))
    {
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, pct(engine_out(d, P_FOCUS)));
        text_right(buf, x, TILE_W - 4, y, prop_color(d, 1u << P_FOCUS));
    }
    y += FH;

    /* position, degrees */
    if (engine_has_prop(t, P_PAN) || engine_has_prop(t, P_TILT))
    {
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, degrees(engine_out(d, P_PAN), t->pan_range));
        sb_putc(&sb, '/');
        sb_putu(&sb, degrees(engine_out(d, P_TILT), t->tilt_range));
        text_right(buf, x, TILE_W - 4, y, prop_color(d, (1u << P_PAN) | (1u << P_TILT)));
    }
}

static void render_live(gui_t *g, show_engine_t *e)
{
    uint32_t n = 0;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        n += e->chan[c] != 0;
    if (!n)
    {
        gui_draw_string("Nothing patched. Define a type (p1c8a1 ...) and patch channels (pc1 1a1) - F3 shows the patch.",
                        MARGIN, CONTENT_Y + FH, C_DIM);
        return;
    }

    int total_rows = (int)((n + TILES_PER_ROW - 1) / TILES_PER_ROW);
    int visible = (CONTENT_H - FH) / TILE_PITCH_Y;
    int first = scroll_rows(g, total_rows, visible);
    scroll_hint(first, visible, total_rows);

    uint32_t idx = 0;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        device_t *d = e->chan[c];
        if (!d)
            continue;
        int row = (int)(idx / TILES_PER_ROW) - first, col = (int)(idx % TILES_PER_ROW);
        idx++;
        if (row < 0)
            continue;
        if (row >= visible)
            break;
        int y = CONTENT_Y + FH + row * TILE_PITCH_Y;
        if (col == 0)
        {
            gui_draw_string("Chan", MARGIN - 8, y, C_FAINT);
            gui_draw_string("Int", MARGIN - 8, y + FH, C_FAINT);
            gui_draw_string("Col Foc", MARGIN - 8, y + 2 * FH, C_FAINT);
            gui_draw_string("Pos", MARGIN - 8, y + 3 * FH, C_FAINT);
        }
        render_tile(e, c, d, LIVE_LEGEND_W + col * TILE_PITCH_X, y);
    }
}

/* ---- F2 Cue List ---- */

static void sb_chans(sb_t *sb, const uint16_t *c, uint32_t n, uint32_t max_len);
static void sb_num(sb_t *sb, double v);
static void sb_slot_name(sb_t *sb, show_engine_t *e, uint32_t slot);

#define FX_PANEL_X 720

/* the current cue's record of this running effect, or NULL */
static const cue_fx_t *cue_record(show_engine_t *e, const fx_inst_t *x)
{
    cue_t *c = e->current_cue ? engine_find_cue(e, e->current_cue) : 0;
    for (uint32_t r = 0; c && r < c->n_fx; r++)
    {
        const cue_fx_t *f = &c->fx[r];
        if (f->slot != x->slot || f->n != x->n)
            continue;
        uint32_t k = 0;
        while (k < f->n && f->chans[k] == x->chans[k])
            k++;
        if (k == f->n)
            return f;
    }
    return 0;
}

/* Cue List, right half: the effects running now, in stacking order, two
 * lines each, compared with the current cue (what an Update would store). */
static void render_fx_panel(show_engine_t *e, int x, int y, int bottom)
{
    gui_draw_rect(x - 12, y, 1, bottom - y, C_LINE);
    gui_draw_string("Running effects", x, y, C_DIM);
    gui_draw_string("(F3 Patch > Effects for definitions)", x + 17 * FW, y, C_FAINT);
    gui_draw_rect(x, y + FH + 1, RAW_FB_W - MARGIN - x, 1, C_LINE);
    y += ROW_H + 4;
    if (!e->n_fxi)
    {
        gui_draw_string("None. Chan ... Effect n starts one (c1t8e1).", x, y, C_DIM);
        return;
    }
    char buf[200];
    sb_t sb;
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        if (y + 2 * ROW_H > bottom)
        {
            sb_init(&sb, buf, sizeof(buf));
            sb_puts(&sb, "+");
            sb_putu(&sb, e->n_fxi - i);
            sb_puts(&sb, " more (F3 Patch > Effects)");
            gui_draw_string(buf, x, y, C_DIM);
            return;
        }
        const fx_inst_t *f = &e->fxi[i];
        const fx_def_t *d = &e->fx[f->slot];
        double pv[FX_MAX_PARAMS];
        engine_fx_params(f, e->now_ms, pv);

        /* line 1: effect, channels, state */
        sb_init(&sb, buf, sizeof(buf));
        sb_slot_name(&sb, e, f->slot);
        gui_draw_string(buf, x, y, f->failed ? C_ERR : f->stopping ? C_DIM : C_FX);
        sb_init(&sb, buf, sizeof(buf));
        sb_puts(&sb, "chan ");
        sb_chans(&sb, f->chans, f->n, 24);
        gui_draw_string(buf, x + 15 * FW, y, C_TEXT);
        int lv_fading = f->lvl_end_ms != f->lvl_start_ms && (int32_t)(e->now_ms - f->lvl_end_ms) < 0;
        const cue_fx_t *rec = cue_record(e, f);
        int changed = 0;
        for (int k = 0; rec && d->ok && k < d->info.n_params; k++)
        {
            double a = rec->params[k], b = f->params[k];
            if (a - b > 1e-9 || b - a > 1e-9)
                changed = 1;
        }
        sb_init(&sb, buf, sizeof(buf));
        if (f->failed)
            sb_puts(&sb, GUI_SGR("91") "stopped: error");
        else if (f->stopping)
            sb_puts(&sb, GUI_SGR("90") "fading out");
        else
        {
            sb_puts(&sb, lv_fading ? "fading in" : "running");
            if (e->current_cue && !rec)
                sb_puts(&sb, GUI_SGR("91") ", not in cue");
            else if (changed)
                sb_puts(&sb, GUI_SGR("91") ", changed");
        }
        gui_draw_string_align_right(buf, RAW_FB_W - MARGIN, y, C_TEXT);
        y += ROW_H;

        /* line 2: parameters now */
        sb_init(&sb, buf, sizeof(buf));
        sb_puts(&sb, "  ");
        for (int k = 0; d->ok && k < d->info.n_params; k++)
        {
            if (k)
                sb_puts(&sb, ", ");
            sb_puts(&sb, d->info.param[k].name);
            sb_putc(&sb, ' ');
            sb_num(&sb, pv[k]);
            if (d->info.param[k].unit[0])
            {
                sb_putc(&sb, ' ');
                sb_puts(&sb, d->info.param[k].unit);
            }
        }
        if (d->ok && !d->info.n_params)
            sb_puts(&sb, "no parameters");
        gui_draw_string(buf, x, y, C_DIM);
        y += ROW_H + 4;
    }
}

static void render_cues(gui_t *g, show_engine_t *e)
{
    static const int cx[] = {MARGIN, 48, 200, 320, 440};
    int y = CONTENT_Y;
    gui_draw_string("Cue", cx[1], y, C_DIM);
    gui_draw_string("Time", cx[2], y, C_DIM);
    gui_draw_string("Values", cx[3], y, C_DIM);
    gui_draw_rect(MARGIN, y + FH + 1, FX_PANEL_X - 12 - 4 - MARGIN, 1, C_LINE);
    render_fx_panel(e, FX_PANEL_X, y, CMD_Y - 4);

    int total = (int)engine_cue_count(e);
    if (!total)
    {
        gui_draw_string("No cues. Set levels, then record: rq1 (or rq1T5 for a 5 s fade).", cx[1], y + ROW_H + 4,
                        C_DIM);
        return;
    }
    int visible = (CONTENT_H - ROW_H - 4) / ROW_H;
    int first = scroll_rows(g, total, visible);
    scroll_hint_at(first, visible, total, FX_PANEL_X - 16);

    cue_t *next = engine_next_cue(e, e->current_cue);
    int prog = fade_progress(e);
    int i = 0;
    for (struct list_head *pos = e->cues.next; pos != &e->cues; pos = pos->next, i++)
    {
        if (i < first)
            continue;
        if (i >= first + visible)
            break;
        cue_t *c = container_of(pos, cue_t, list);
        int ry = y + ROW_H + 4 + (i - first) * ROW_H;
        int cur = c->number == e->current_cue, nxt = next == c;
        uint32_t fg = cur ? C_CUR_FG : nxt ? C_NEXT_FG : C_TEXT;
        if (cur)
            gui_draw_rect(MARGIN, ry - 2, FX_PANEL_X - 12 - 4 - MARGIN, ROW_H, C_CUR_BG);

        char buf[64];
        sb_t sb;
        if (cur || nxt)
            gui_draw_string(cur ? ">" : "N", cx[0] + 4, ry, fg);
        sb_init(&sb, buf, sizeof(buf));
        sb_cue(&sb, c->number);
        gui_draw_string(buf, cx[1], ry, fg);
        sb_init(&sb, buf, sizeof(buf));
        sb_secs(&sb, c->time_ms);
        sb_putc(&sb, 's');
        gui_draw_string(buf, cx[2], ry, fg);
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, c->n_vals);
        if (c->n_fx)
        {
            sb_puts(&sb, GUI_SGR("95") " +");
            sb_putu(&sb, c->n_fx);
            sb_puts(&sb, " fx");
        }
        gui_draw_string(buf, cx[3], ry, fg);

        if (cur)
        {
            sb_init(&sb, buf, sizeof(buf));
            sb_puts(&sb, "current");
            if (e->xf_active)
            {
                sb_puts(&sb, ", master ");
                sb_putu(&sb, (uint32_t)prog);
                sb_putc(&sb, '%');
            }
            else if (prog >= 0)
            {
                sb_puts(&sb, ", fading ");
                sb_putu(&sb, (uint32_t)prog);
                sb_putc(&sb, '%');
            }
            if (engine_is_modified(e))
                sb_puts(&sb, GUI_SGR("91") ", modified" GUI_SGR("0"));
            gui_draw_string(buf, cx[4], ry, fg);
        }
        else if (nxt)
            gui_draw_string("next (PgDn)", cx[4], ry, fg);
    }
}

/* ---- F3 Patch ---- */

static const char *prop_short[PROP_COUNT] = {"Int", "R", "G", "B", "W", "Pan", "Tilt", "Foc"};

static void render_patch_header(gui_t *g)
{
    static const char *names[PV_COUNT] = {"Channels", "Types", "Effects"};
    int y = CONTENT_Y, x = MARGIN;
    for (int v = 0; v < PV_COUNT; v++)
    {
        char buf[32];
        sb_t sb;
        sb_init(&sb, buf, sizeof(buf));
        if (v == g->patch_view)
            sb_puts(&sb, GUI_SGR("93") "[");
        else
            sb_putc(&sb, ' ');
        sb_puts(&sb, names[v]);
        sb_puts(&sb, v == g->patch_view ? "]" : " ");
        gui_draw_string(buf, x, y, C_DIM);
        x += ((int)strlen(names[v]) + 3) * FW;
    }
    gui_draw_string("Left/Right or F3 to switch", x + FW, y, C_FAINT);
}

static void render_patch_channels(gui_t *g, show_engine_t *e)
{
    static const int cx[] = {MARGIN, 96, 176, 280, 400};
    int y = CONTENT_Y + ROW_H + 4;
    gui_draw_string("Chan", cx[0], y, C_DIM);
    gui_draw_string("Type", cx[1], y, C_DIM);
    gui_draw_string("Address", cx[2], y, C_DIM);
    gui_draw_string("Slots", cx[3], y, C_DIM);
    gui_draw_string("Properties", cx[4], y, C_DIM);
    gui_draw_rect(MARGIN, y + FH + 1, RAW_FB_W - 2 * MARGIN, 1, C_LINE);
    y += ROW_H + 4;

    int total = 0;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        total += e->chan[c] != 0;
    if (!total)
    {
        gui_draw_string("No channels patched: pc<chan> <type>a<address>, e.g. pc1 1a1", cx[0], y, C_DIM);
        return;
    }
    int visible = (CMD_Y - 4 - y) / ROW_H;
    int first = scroll_rows(g, total, visible);
    scroll_hint(first, visible, total);

    int i = 0;
    for (uint32_t c = 1; c <= MAX_CHAN && i < first + visible; c++)
    {
        device_t *d = e->chan[c];
        if (!d)
            continue;
        if (i++ < first)
            continue;
        const fixture_type_t *t = engine_dev_type(e, d);
        uint32_t fg = t ? C_TEXT : C_FAINT;
        char buf[96];
        sb_t sb;
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, c);
        gui_draw_string(buf, cx[0], y, engine_is_selected(e, c) ? C_CUR_FG : fg);
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, d->type);
        gui_draw_string(buf, cx[1], y, t ? fg : C_ERR);
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, d->address);
        gui_draw_string(buf, cx[2], y, fg);
        sb_init(&sb, buf, sizeof(buf));
        if (t)
        {
            sb_putu(&sb, d->address);
            sb_putc(&sb, '-');
            sb_putu(&sb, d->address + t->chan_count - 1);
            gui_draw_string(buf, cx[3], y, fg);
            sb_init(&sb, buf, sizeof(buf));
            for (int p = 0; p < PROP_COUNT; p++)
                if (engine_has_prop(t, (prop_t)p))
                {
                    sb_puts(&sb, prop_short[p]);
                    sb_putc(&sb, ' ');
                }
            gui_draw_string(buf, cx[4], y, fg);
        }
        else
            gui_draw_string("type undefined: ignored in output", cx[3], y, C_ERR);
        y += ROW_H;
    }
}

static void render_patch_types(gui_t *g, show_engine_t *e)
{
    /* Type | Chans | Int R G B W Pan Tilt Foc (offsets) | Range | Defaults */
    int y = CONTENT_Y + ROW_H + 4;
    int x_off = 160, x_range = x_off + PROP_COUNT * 48 + 16, x_def = x_range + 112;
    gui_draw_string("Type", MARGIN, y, C_DIM);
    gui_draw_string("Chans", 80, y, C_DIM);
    for (int p = 0; p < PROP_COUNT; p++)
        gui_draw_string(prop_short[p], x_off + p * 48, y, C_DIM);
    gui_draw_string("Range", x_range, y, C_DIM);
    gui_draw_string("Defaults (slot=value)", x_def, y, C_DIM);
    gui_draw_rect(MARGIN, y + FH + 1, RAW_FB_W - 2 * MARGIN, 1, C_LINE);
    y += ROW_H + 4;

    int total = 0;
    for (int t = 1; t <= MAX_TYPE; t++)
        total += e->types[t].defined;
    if (!total)
    {
        gui_draw_string("No types: p<type>c<count>a<int offset>i<r g b>l<pan tilt>k<focus>D<slot value>w<slot dmx r g b+...>", MARGIN, y,
                        C_DIM);
        return;
    }
    int visible = (CMD_Y - 4 - y) / ROW_H;
    int first = scroll_rows(g, total, visible);
    scroll_hint(first, visible, total);

    int i = 0;
    for (int tn = 1; tn <= MAX_TYPE && i < first + visible; tn++)
    {
        const fixture_type_t *t = &e->types[tn];
        if (!t->defined)
            continue;
        if (i++ < first)
            continue;
        char buf[160];
        sb_t sb;
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, (uint32_t)tn);
        gui_draw_string(buf, MARGIN, y, C_TEXT);
        sb_init(&sb, buf, sizeof(buf));
        if (t->chan_count)
            sb_putu(&sb, t->chan_count);
        else
            sb_puts(&sb, GUI_SGR("91") "unset");
        gui_draw_string(buf, 80, y, C_TEXT);
        for (int p = 0; p < PROP_COUNT; p++)
        {
            sb_init(&sb, buf, sizeof(buf));
            if (t->offset[p])
                sb_putu(&sb, t->offset[p]);
            else
                sb_puts(&sb, "-");
            gui_draw_string(buf, x_off + p * 48, y, t->offset[p] ? C_TEXT : C_FAINT);
        }
        if (t->offset[P_PAN] || t->offset[P_TILT])
        {
            sb_init(&sb, buf, sizeof(buf));
            sb_putu(&sb, t->pan_range);
            sb_putc(&sb, 'x');
            sb_putu(&sb, t->tilt_range);
            gui_draw_string(buf, x_range, y, C_TEXT);
        }
        sb_init(&sb, buf, sizeof(buf));
        for (int k = 0; k < t->n_defaults; k++)
        {
            sb_putu(&sb, t->defaults[k].offset);
            sb_putc(&sb, '=');
            sb_putu(&sb, t->defaults[k].value);
            sb_putc(&sb, ' ');
        }
        if (engine_has_wheel(t))
        {
            sb_puts(&sb, GUI_SGR("96") " wheel@");
            sb_putu(&sb, t->wheel_offset);
            sb_puts(&sb, ": ");
            sb_putu(&sb, t->n_wheel);
            sb_puts(&sb, " colors");
        }
        gui_draw_string(buf, x_def, y, C_TEXT);
        /* the wheel's colors as small swatches, after the text */
        int sx = x_def + gui_text_width(buf) + FW;
        for (int k = 0; k < t->n_wheel && sx + 12 < RAW_FB_W - MARGIN; k++, sx += 12)
            gui_draw_rect(sx, y + 3, 10, 10, ((uint32_t)t->wheel[k].r << 16) | ((uint32_t)t->wheel[k].g << 8) | t->wheel[k].b);
        y += ROW_H;
    }
}

/* Channel list with ascending runs collapsed: "1-5 7 12-10" */
static void sb_chans(sb_t *sb, const uint16_t *c, uint32_t n, uint32_t max_len)
{
    uint32_t i = 0;
    while (i < n)
    {
        if (sb->len > max_len)
        {
            sb_puts(sb, " ...");
            return;
        }
        uint32_t j = i;
        while (j + 1 < n && c[j + 1] == c[j] + 1)
            j++;
        if (i)
            sb_putc(sb, ' ');
        sb_putu(sb, c[i]);
        if (j > i)
        {
            sb_putc(sb, '-');
            sb_putu(sb, c[j]);
        }
        i = j + 1;
    }
}

/* a parameter value with up to 2 decimals */
static void sb_num(sb_t *sb, double v)
{
    if (v < 0)
    {
        sb_putc(sb, '-');
        v = -v;
    }
    uint32_t c = (uint32_t)(v * 100.0 + 0.5);
    sb_putu(sb, c / 100);
    if (c % 100)
    {
        sb_putc(sb, '.');
        sb_putc(sb, (char)('0' + c / 10 % 10));
        if (c % 10)
            sb_putc(sb, (char)('0' + c % 10));
    }
}

static void sb_slot_name(sb_t *sb, show_engine_t *e, uint32_t slot)
{
    sb_putu(sb, slot);
    sb_putc(sb, ' ');
    sb_puts(sb, e->fx[slot].ok ? e->fx[slot].info.name : e->fx[slot].src ? "(not loaded)" : "(empty)");
}

/* Patch > Effects (FX.md §9): the loaded definitions, then the running
 * effects in stacking order. One scrolling list of rows. */
static void render_patch_effects(gui_t *g, show_engine_t *e)
{
    static const char *mode_names[] = {"", "add", "replace", "scale"};
    int y0 = CONTENT_Y + ROW_H + 4;
    int visible = (CMD_Y - 4 - y0) / ROW_H;

    uint32_t ndef = 0;
    for (uint32_t s = 1; s <= MAX_FX; s++)
        ndef += e->fx[s].src != 0;
    /* rows: title, column header, defs (or a hint), blank, title, header, instances (or a hint) */
    int total = 2 + (ndef ? (int)ndef : 1) + 1 + 2 + (e->n_fxi ? (int)e->n_fxi : 1);
    int first = scroll_rows(g, total, visible);
    scroll_hint(first, visible, total);

    int row = 0;
#define ROW_Y (y0 + (row - first) * ROW_H)
#define SHOWN (row >= first && row < first + visible)
    char buf[200];
    sb_t sb;

    /* definitions */
    if (SHOWN)
        gui_draw_string(GUI_SGR("93") "Definitions" GUI_SGR("0") "  (Load Effect n reads fx/NN-name.lua)", MARGIN, ROW_Y,
                        C_TEXT);
    row++;
    if (SHOWN)
    {
        gui_draw_string("Effect", MARGIN, ROW_Y, C_DIM);
        gui_draw_string("File", 176, ROW_Y, C_DIM);
        gui_draw_string("Writes", 368, ROW_Y, C_DIM);
        gui_draw_string("Parameters (default, min-max)", 640, ROW_Y, C_DIM);
    }
    row++;
    if (!ndef)
    {
        if (SHOWN)
            gui_draw_string("No effects loaded: put a script in fx/ (e.g. fx/01-wave.lua) and type E1", MARGIN, ROW_Y,
                            C_DIM);
        row++;
    }
    for (uint32_t s = 1; s <= MAX_FX; s++)
    {
        const fx_def_t *d = &e->fx[s];
        if (!d->src)
            continue;
        if (!SHOWN)
        {
            row++;
            continue;
        }
        int y = ROW_Y;
        sb_init(&sb, buf, sizeof(buf));
        sb_slot_name(&sb, e, s);
        gui_draw_string(buf, MARGIN, y, d->ok ? C_TEXT : C_ERR);
        gui_draw_string(d->file, 176, y, C_DIM);
        if (!d->ok)
            gui_draw_string("does not compile here: fix the file and Load Effect again", 368, y, C_ERR);
        else
        {
            sb_init(&sb, buf, sizeof(buf));
            for (int p = 0; p < PROP_COUNT; p++)
                if (d->info.mode[p])
                {
                    sb_puts(&sb, prop_short[p]);
                    sb_putc(&sb, ' ');
                    sb_puts(&sb, mode_names[d->info.mode[p]]);
                    sb_puts(&sb, "  ");
                }
            if (d->info.retrigger)
                sb_puts(&sb, GUI_SGR("95") "retrigger");
            gui_draw_string(buf, 368, y, C_TEXT);
            sb_init(&sb, buf, sizeof(buf));
            for (int k = 0; k < d->info.n_params; k++)
            {
                const fx_param_t *pa = &d->info.param[k];
                if (k)
                    sb_puts(&sb, ",  ");
                sb_puts(&sb, pa->name);
                sb_putc(&sb, ' ');
                sb_num(&sb, pa->def);
                if (pa->unit[0])
                {
                    sb_putc(&sb, ' ');
                    sb_puts(&sb, pa->unit);
                }
                if (pa->min > -1e8 && pa->max < 1e8)
                {
                    sb_puts(&sb, GUI_SGR("90") " ");
                    sb_num(&sb, pa->min);
                    sb_putc(&sb, '-');
                    sb_num(&sb, pa->max);
                    sb_puts(&sb, GUI_SGR("0"));
                }
            }
            if (!d->info.n_params)
                sb_puts(&sb, GUI_SGR("90") "none");
            gui_draw_string(buf, 640, y, C_TEXT);
        }
        row++;
    }
    row++; /* blank */

    /* running effects */
    if (SHOWN)
        gui_draw_string(GUI_SGR("93") "Running" GUI_SGR("0") "  (stacking order: later ones apply on top)", MARGIN,
                        ROW_Y, C_TEXT);
    row++;
    if (SHOWN)
    {
        gui_draw_string("Effect", MARGIN, ROW_Y, C_DIM);
        gui_draw_string("Channels", 176, ROW_Y, C_DIM);
        gui_draw_string("Parameters now", 640, ROW_Y, C_DIM);
        gui_draw_string("State", 1080, ROW_Y, C_DIM);
    }
    row++;
    if (!e->n_fxi)
    {
        if (SHOWN)
            gui_draw_string("None. Start one with Chan ... Effect n (e.g. c1t8e1), stop with Effect Out (eo)", MARGIN,
                            ROW_Y, C_DIM);
        row++;
    }
    for (uint32_t i = 0; i < e->n_fxi; i++, row++)
    {
        if (!SHOWN)
            continue;
        const fx_inst_t *x = &e->fxi[i];
        const fx_def_t *d = &e->fx[x->slot];
        int y = ROW_Y;
        uint32_t fg = x->failed ? C_ERR : x->stopping ? C_DIM : C_FX;
        sb_init(&sb, buf, sizeof(buf));
        sb_slot_name(&sb, e, x->slot);
        gui_draw_string(buf, MARGIN, y, fg);
        sb_init(&sb, buf, sizeof(buf));
        sb_chans(&sb, x->chans, x->n, 50);
        gui_draw_string(buf, 176, y, C_TEXT);
        sb_init(&sb, buf, sizeof(buf));
        double pv[FX_MAX_PARAMS];
        engine_fx_params(x, e->now_ms, pv);
        for (int k = 0; d->ok && k < d->info.n_params; k++)
        {
            if (k)
                sb_puts(&sb, ", ");
            sb_puts(&sb, d->info.param[k].name);
            sb_putc(&sb, ' ');
            sb_num(&sb, pv[k]);
        }
        gui_draw_string(buf, 640, y, C_TEXT);
        sb_init(&sb, buf, sizeof(buf));
        uint32_t lvl = x->lvl_to;
        int fading = x->lvl_end_ms != x->lvl_start_ms && (int32_t)(e->now_ms - x->lvl_end_ms) < 0;
        if (x->failed)
            sb_puts(&sb, "stopped: error");
        else if (x->stopping)
            sb_puts(&sb, "fading out");
        else if (fading && lvl == 1000)
            sb_puts(&sb, "fading in");
        else if (!d->ok)
            sb_puts(&sb, "not loaded");
        else
            sb_puts(&sb, "running");
        gui_draw_string(buf, 1080, y, x->failed ? C_ERR : C_TEXT);
    }
#undef ROW_Y
#undef SHOWN
}

/* ---- F4 DMX Output ---- */

#define OWNER_CONFLICT 0xFFFF

static uint32_t owner_color(uint32_t chan)
{
    static const uint32_t bg[8] = {0x1f3560, 0x1f5030, 0x5a3418, 0x48245a,
                                   0x1c5058, 0x52521c, 0x5a1f38, 0x343a48};
    return bg[chan % 8];
}

static void render_dmx(gui_t *g, show_engine_t *e)
{
    static uint16_t owner[DMX_UNIVERSE + 1];
    memset(owner, 0, sizeof(owner));
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        device_t *d = e->chan[c];
        const fixture_type_t *t = d ? engine_dev_type(e, d) : 0;
        if (!t)
            continue;
        for (uint32_t s = d->address; s < d->address + t->chan_count && s <= DMX_UNIVERSE; s++)
            owner[s] = owner[s] ? OWNER_CONFLICT : (uint16_t)c;
    }
    g->page_rows = 1;

    gui_draw_string("Universe 1. Cells are colored by the owning channel; its number marks the first slot. "
                    GUI_SGR("91") "Red" GUI_SGR("0") " = two channels overlap.",
                    MARGIN, CONTENT_Y, C_DIM);
    int y0 = CONTENT_Y + ROW_H + 4;
    for (int row = 0; row < DMX_UNIVERSE / DMX_COLS; row++)
    {
        int y = y0 + row * DMX_CELL_H;
        char buf[16];
        sb_t sb;
        sb_init(&sb, buf, sizeof(buf));
        sb_putu(&sb, (uint32_t)(row * DMX_COLS + 1));
        text_right(buf, MARGIN, DMX_LABEL_W - MARGIN - FW, y + 8, C_DIM);
        for (int col = 0; col < DMX_COLS; col++)
        {
            uint32_t s = (uint32_t)(row * DMX_COLS + col + 1);
            int x = DMX_LABEL_W + col * DMX_CELL_W;
            uint32_t own = owner[s];
            uint32_t bg = own == OWNER_CONFLICT ? 0x701818 : own ? owner_color(own) : 0x141414;
            gui_draw_rect(x, y, DMX_CELL_W - 2, DMX_CELL_H - 2, bg);
            sb_init(&sb, buf, sizeof(buf));
            sb_putu(&sb, e->dmx[s]);
            text_right(buf, x, DMX_CELL_W - 5, y + 1, e->dmx[s] ? 0xFFFFFF : (own ? C_DIM : C_FAINT));
            if (own && own != OWNER_CONFLICT && (s == 1 || owner[s - 1] != own))
            {
                sb_init(&sb, buf, sizeof(buf));
                sb_putu(&sb, own);
                gui_draw_string(buf, x + 2, y + FH, C_CUR_FG);
            }
            else if (own == OWNER_CONFLICT)
                gui_draw_string("!!", x + 2, y + FH, C_ERR);
        }
    }
}

/* ---- command area ---- */

static void render_cmdline(gui_t *g, show_engine_t *e, cmdline_t *cl)
{
    gui_draw_rect(0, CMD_Y, RAW_FB_W, RAW_FB_H - CMD_Y, C_PANEL);
    gui_draw_rect(0, CMD_Y, RAW_FB_W, 1, C_LINE);

    /* tip / reply */
    const char *tip = cl->preview.msg;
    uint32_t color = status_color(cl->preview.status);
    if (cl->state == CL_WAIT)
    {
        tip = "waiting for the Pi...";
        color = C_DIM;
    }
    else if (cl->has_reply && (cl->state != CL_EDIT || cl->len == 0 || cl->reply_status >= CR_CONFIRM))
    {
        tip = cl->reply[0] ? cl->reply : cl->reply_status == CR_OK ? "OK" : "";
        color = status_color(cl->reply_status);
    }
    gui_draw_string(tip, MARGIN, CMD_Y + 8, color);

    /* the line, in words (U12) */
    const char *prompt;
    uint32_t pcolor;
    switch (cl->state)
    {
    case CL_CONFIRM: prompt = "Confirm (Enter/Esc): "; pcolor = C_WARN; break;
    case CL_WAIT: prompt = "Sending: "; pcolor = C_DIM; break;
    default: prompt = "Live: "; pcolor = C_DIM; break;
    }
    int y = CMD_Y + 36;
    gui_draw_string(prompt, MARGIN, y, pcolor);
    int x = MARGIN + gui_text_width(prompt);

    char display[CMD_MAX_LINE * 3];
    cmd_display(cl->buf, display, sizeof(display));
    uint32_t L = strlen(display);
    if (cl->state == CL_DONE && L + 2 < sizeof(display))
    {
        display[L++] = ' ';
        display[L++] = GUI_GLYPH_DIAMOND;
        display[L] = 0;
    }
    /* too long: keep the end, which is what is being typed */
    uint32_t room = (uint32_t)((RAW_FB_W - MARGIN - x) / FW);
    const char *shown = display;
    if (L > room)
    {
        shown = display + (L - room) + 1;
        gui_draw_char('<', x - FW, y, C_DIM);
    }
    gui_draw_string(shown, x, y, cl->state == CL_WAIT ? C_DIM : C_TEXT);
    if (cl->state == CL_DONE)
        gui_draw_char(GUI_GLYPH_DIAMOND, x + (int)(strlen(shown) - 1) * FW, y, C_NEXT_FG);

    /* F10: raw key bytes, for debugging (U12) */
    if (g->debug_keys)
    {
        char raw[CMD_MAX_LINE + 16];
        sb_t sb;
        sb_init(&sb, raw, sizeof(raw));
        sb_puts(&sb, "keys: ");
        sb_puts(&sb, cl->buf);
        sb_puts(&sb, "|");
        gui_draw_string(raw, MARGIN, y + 22, C_FAINT);
    }
    /* an effect stopped by a script error: say so until it is reloaded or stopped */
    else if (e->fx_msg[0])
    {
        int failed = 0;
        for (uint32_t i = 0; i < e->n_fxi; i++)
            failed |= e->fxi[i].failed;
        if (failed)
            gui_draw_string(e->fx_msg, MARGIN, y + 22, C_ERR);
    }
}

/* A centered box with one line per '\n'; the first line is the title. */
static void render_modal(const char *text)
{
    char line[160];
    int lines = 0, widest = 0, w = 0;
    for (const char *p = text;; p++)
    {
        if (*p == '\n' || !*p)
        {
            lines++;
            if (w > widest)
                widest = w;
            w = 0;
            if (!*p)
                break;
        }
        else
            w++;
    }
    int bw = widest * FW + 4 * FW, bh = lines * ROW_H + 2 * FH;
    int x0 = (RAW_FB_W - bw) / 2, y0 = (CMD_Y - bh) / 2;
    gui_draw_rect(x0, y0, bw, bh, 0x101828);
    gui_draw_frame(x0, y0, bw, bh, C_WARN);
    int y = y0 + FH, n = 0;
    for (const char *p = text; *p;)
    {
        uint32_t k = 0;
        while (p[k] && p[k] != '\n' && k + 1 < sizeof(line))
            k++;
        memcpy(line, p, k);
        line[k] = 0;
        gui_draw_string(line, x0 + 2 * FW, y, n == 0 ? C_WARN : C_TEXT);
        y += ROW_H;
        n++;
        p += k;
        if (*p == '\n')
            p++;
    }
}

void gui_render(gui_t *g, show_engine_t *e, cmdline_t *cl)
{
    gui_cls(C_BG);
    render_tabs(g);
    render_status(g, e);
    switch (g->tab)
    {
    case TAB_LIVE: render_live(g, e); break;
    case TAB_CUES: render_cues(g, e); break;
    case TAB_PATCH:
        render_patch_header(g);
        if (g->patch_view == PV_TYPES)
            render_patch_types(g, e);
        else if (g->patch_view == PV_EFFECTS)
            render_patch_effects(g, e);
        else
            render_patch_channels(g, e);
        break;
    case TAB_DMX: render_dmx(g, e); break;
    default: break;
    }
    if (cl)
        render_cmdline(g, e, cl);
    if (g->modal)
        render_modal(g->modal);
}
