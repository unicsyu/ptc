/*
 * Mackie Control surface (X-Touch in MC mode) on the show. See surface.h
 * and CMD.md section 8 for the mapping.
 *
 * Mackie Control, as the X-Touch speaks it:
 *   faders     Pitch Bend on MIDI channel 1..8, 9 = master; 14 bit (the
 *              X-Touch moves in steps of 4). Sent back, it moves the motor.
 *   touch      Note 0x68 + fader, velocity 127 / 0
 *   buttons    Note On, velocity 127 pressed / 0 released; LEDs: Note On
 *              with 127 on, 1 blinking, 0 off
 *   jog wheel  CC 0x3c: 1..63 clockwise steps, 65..127 counter-clockwise
 *   strips     SysEx F0 00 00 66 14 12 offset text F7 (offset 0..55 top row,
 *              56..111 bottom, 7 characters per strip)
 *   colors     SysEx F0 00 00 66 14 72 c1..c8 F7, c = bit 0 red, 1 green, 2 blue
 *   7-segment  CC 0x40 + digit (0 = rightmost of the 10), value = character
 *              (0x30..0x39 digits, 0x20 blank), + 0x40 lights its dot;
 *              CC 0x4a/0x4b the two-digit "assignment" display
 */
#include "surface.h"
#include "keys.h"

#define FADER_MAX 16380 /* the X-Touch's top (7C 7F) */

void surface_init(surface_t *s, surface_io_t io)
{
    memset(s, 0, sizeof(*s));
    s->io = io;
}

void surface_resync(surface_t *s) { s->synced = 0; }

uint32_t surface_strip_chan(const surface_t *s, const show_engine_t *e, uint32_t i)
{
    if (s->sel_mode)
    {
        uint32_t k = s->sel_off + i;
        return k < e->sel_n ? e->sel[k] : 0;
    }
    uint32_t c = s->bank + i + 1;
    return c <= MAX_CHAN ? c : 0;
}

/* ---- input ---- */

static void op(surface_t *s, const uint8_t *b, uint32_t n) { s->io.op(s->io.ctx, b, n); }

static void op_level(surface_t *s, uint32_t chan, uint8_t v)
{
    uint8_t b[4] = {LO_LEVEL, (uint8_t)chan, (uint8_t)(chan >> 8), v};
    op(s, b, 4);
}

static int dim_chan(show_engine_t *e, uint32_t chan)
{
    return chan && e->chan[chan] && engine_has_prop(engine_dev_type(e, e->chan[chan]), P_DIM);
}

static int mute_find(surface_t *s, uint32_t chan)
{
    for (int i = 0; i < SURF_MUTES; i++)
        if (s->mute[i].chan == chan)
            return i;
    return -1;
}

static void fader(surface_t *s, show_engine_t *e, uint32_t i, uint32_t v14)
{
    if (!(s->touch & (1u << i)))
        return; /* only a hand moves the console: never a motor's echo */
    if (i < SURF_STRIPS)
    {
        uint32_t c = surface_strip_chan(s, e, i);
        if (!dim_chan(e, c))
            return;
        uint32_t v = (v14 * 255 + FADER_MAX / 2) / FADER_MAX;
        int m = mute_find(s, c);
        if (m >= 0)
            s->mute[m].chan = 0; /* moving a muted fader unmutes it */
        op_level(s, c, (uint8_t)(v > 255 ? 255 : v));
        return;
    }
    /* master: the manual crossfade */
    if (s->xf_done)
        return;
    uint32_t pos = (v14 * 1000 + FADER_MAX / 2) / FADER_MAX;
    if (pos > 1000)
        pos = 1000;
    if (!e->xf_active)
    {
        if (pos == 0)
            return;
        if (!(s->flip ? engine_prev_cue(e, e->current_cue) : engine_next_cue(e, e->current_cue)))
            return; /* nothing that way */
    }
    uint8_t b[4] = {LO_XFADE, s->flip, (uint8_t)pos, (uint8_t)(pos >> 8)};
    op(s, b, 4);
    if (pos == 1000)
        s->xf_done = 1;
}

static void page(surface_t *s, show_engine_t *e, int32_t by)
{
    if (s->sel_mode)
    {
        int32_t v = (int32_t)s->sel_off + by;
        if (v + SURF_STRIPS > (int32_t)e->sel_n)
            v = (int32_t)e->sel_n - SURF_STRIPS;
        s->sel_off = (uint16_t)(v < 0 ? 0 : v);
    }
    else
    {
        int32_t v = (int32_t)s->bank + by;
        if (v > MAX_CHAN - SURF_STRIPS)
            v = MAX_CHAN - SURF_STRIPS;
        s->bank = (uint16_t)(v < 0 ? 0 : v);
    }
}

static void button(surface_t *s, show_engine_t *e, uint32_t note, int down)
{
    if (note >= MC_TOUCH && note <= MC_TOUCH + SURF_STRIPS)
    {
        uint32_t i = note - MC_TOUCH;
        if (down)
            s->touch |= (uint16_t)(1u << i);
        else
        {
            s->touch &= (uint16_t)~(1u << i);
            s->fader_sent[i] = -1; /* where the hand left it is unknown: place it again */
            if (i == SURF_STRIPS)
                s->xf_done = 0;
        }
        return;
    }
    if (note == MC_SHIFT)
    {
        s->shift = (uint8_t)down;
        return;
    }
    if (!down)
        return;

    if (note >= MC_SELECT && note < MC_SELECT + SURF_STRIPS)
    {
        uint32_t c = surface_strip_chan(s, e, note - MC_SELECT);
        if (c && !s->sel_mode)
        {
            uint8_t b[4] = {LO_SELECT, (uint8_t)c, (uint8_t)(c >> 8), s->shift};
            op(s, b, 4);
        }
        return;
    }
    if (note >= MC_MUTE && note < MC_MUTE + SURF_STRIPS)
    {
        uint32_t c = surface_strip_chan(s, e, note - MC_MUTE);
        if (!dim_chan(e, c))
            return;
        int m = mute_find(s, c);
        if (m >= 0)
        {
            s->mute[m].chan = 0;
            op_level(s, c, s->mute[m].level);
        }
        else if ((m = mute_find(s, 0)) >= 0)
        {
            s->mute[m].chan = (uint16_t)c;
            s->mute[m].level = engine_target(e->chan[c], P_DIM);
            op_level(s, c, 0);
        }
        return;
    }
    switch (note)
    {
    case MC_BANK_LEFT: page(s, e, -SURF_STRIPS); break;
    case MC_BANK_RIGHT: page(s, e, SURF_STRIPS); break;
    case MC_CHAN_LEFT: page(s, e, -1); break;
    case MC_CHAN_RIGHT: page(s, e, 1); break;
    case MC_FLIP: s->flip ^= 1; break;
    case MC_SCRUB: s->scrub ^= 1; break;
    case MC_GLOBAL:
        s->sel_mode ^= 1;
        s->sel_off = 0;
        break;
    case MC_FFWD: s->io.line(s->io.ctx, (char[]){TOK_NEXT, 0}); break;
    case MC_REWIND: s->io.line(s->io.ctx, (char[]){TOK_PREV, 0}); break;
    case MC_PLAY: s->io.line(s->io.ctx, (char[]){TOK_BUMP, 0}); break;
    case MC_F1: s->io.line(s->io.ctx, HIT_LINE); break;
    case MC_STOP:
    {
        uint8_t b[2] = {LO_BLACKOUT, (uint8_t)!e->blackout};
        op(s, b, 2);
        break;
    }
    case MC_CLICK:
    {
        uint8_t b[1] = {LO_TAP};
        op(s, b, 1);
        break;
    }
    case MC_RECORD:
        if (e->current_cue != CUE_NONE)
        {
            char line[16] = {TOK_UPDATE, TOK_CUE};
            cue_format(e->current_cue, line + 2);
            s->io.line(s->io.ctx, line);
        }
        break;
    default: break;
    }
}

static void jog(surface_t *s, show_engine_t *e, uint32_t v)
{
    int32_t d = v < 64 ? (int32_t)v : -(int32_t)(v - 64);
    if (!d)
        return;
    if (s->shift) /* Shift + jog: the tempo, 0.1 BPM per step */
    {
        int32_t bpm = (int32_t)e->bpm_milli + d * 100;
        uint32_t u = bpm < 0 ? 0 : (uint32_t)bpm;
        uint8_t b[5] = {LO_BPM, (uint8_t)u, (uint8_t)(u >> 8), (uint8_t)(u >> 16), (uint8_t)(u >> 24)};
        op(s, b, 5);
        return;
    }
    uint8_t b[4] = {LO_NUDGE, (uint8_t)(s->scrub ? P_TILT : P_PAN), (uint8_t)d, (uint8_t)((uint16_t)d >> 8)};
    op(s, b, 4);
}

static void message(surface_t *s, show_engine_t *e)
{
    uint32_t ch = s->status & 0x0f;
    switch (s->status & 0xf0)
    {
    case 0x90:
        button(s, e, s->data[0], s->data[1] != 0);
        break;
    case 0x80:
        button(s, e, s->data[0], 0);
        break;
    case 0xe0:
        if (ch <= SURF_STRIPS)
            fader(s, e, ch, (uint32_t)s->data[0] | ((uint32_t)s->data[1] << 7));
        break;
    case 0xb0:
        if (s->data[0] == MC_JOG_CC)
            jog(s, e, s->data[1]);
        break;
    default: break;
    }
}

void surface_midi_in(surface_t *s, show_engine_t *e, const uint8_t *bytes, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
    {
        uint8_t b = bytes[i];
        if (b >= 0xf8)
            continue; /* real time: ignored, even inside other messages */
        if (b == 0xf0)
        {
            s->in_sysex = 1;
            continue;
        }
        if (b & 0x80)
        {
            s->in_sysex = 0;
            if (b >= 0xf0) /* F7 and other system common: no running status */
            {
                s->status = 0;
                continue;
            }
            s->status = b;
            s->n_data = 0;
            continue;
        }
        if (s->in_sysex || !s->status)
            continue;
        s->data[s->n_data++] = b;
        uint32_t need = ((s->status & 0xf0) == 0xc0 || (s->status & 0xf0) == 0xd0) ? 1 : 2;
        if (s->n_data == need)
        {
            message(s, e);
            s->n_data = 0; /* running status */
        }
    }
}

/* ---- feedback ---- */

static void send(surface_t *s, const uint8_t *b, uint32_t n) { s->io.midi(s->io.ctx, b, n); }

static void led(surface_t *s, uint32_t note, uint8_t v)
{
    if (s->synced && s->led_sent[note] == v)
        return;
    s->led_sent[note] = v;
    uint8_t b[3] = {0x90, (uint8_t)note, v};
    send(s, b, 3);
}

static void motor(surface_t *s, uint32_t i, uint32_t v14)
{
    if (s->touch & (1u << i))
        return; /* the hand wins */
    if (s->synced && s->fader_sent[i] == (int32_t)v14)
        return;
    s->fader_sent[i] = (int32_t)v14;
    uint8_t b[3] = {(uint8_t)(0xe0 | i), (uint8_t)(v14 & 0x7f), (uint8_t)(v14 >> 7)};
    send(s, b, 3);
}

static char *put_dec(char *o, uint32_t v)
{
    char t[10];
    int n = 0;
    do
        t[n++] = (char)('0' + v % 10);
    while (v /= 10);
    while (n)
        *o++ = t[--n];
    *o = 0;
    return o;
}

/* text centered in 7 columns */
static void center7(char *out, const char *text)
{
    uint32_t n = strlen(text);
    if (n > 7)
        n = 7;
    uint32_t pad = (7 - n) / 2;
    memset(out, ' ', 7);
    memcpy(out + pad, text, n);
}

static void strip_text(surface_t *s, show_engine_t *e, uint32_t i, char *top, char *bottom)
{
    uint32_t c = surface_strip_chan(s, e, i);
    char t[12];
    memset(top, ' ', 7);
    memset(bottom, ' ', 7);
    if (!c)
        return;
    put_dec(t, c);
    center7(top, t);
    device_t *d = e->chan[c];
    if (!d)
    {
        center7(bottom, "-");
        return;
    }
    if (mute_find(s, c) >= 0)
    {
        center7(bottom, "MUTE");
        return;
    }
    if (!engine_has_prop(engine_dev_type(e, d), P_DIM))
    {
        center7(bottom, "no dim");
        return;
    }
    uint32_t pct = (engine_out(d, P_DIM) * 100 + 127) / 255;
    char *o = put_dec(t, pct);
    o[0] = '%';
    o[1] = 0;
    center7(bottom, t);
}

/* backlight: the fixture's live color, roughly; white without color, off if empty */
static uint8_t strip_color(surface_t *s, show_engine_t *e, uint32_t i)
{
    uint32_t c = surface_strip_chan(s, e, i);
    device_t *d = c ? e->chan[c] : 0;
    const fixture_type_t *t = d ? engine_dev_type(e, d) : 0;
    if (!t)
        return 0;
    if (!engine_has_prop(t, P_RED))
        return 7;
    uint32_t r = engine_out(d, P_RED), g = engine_out(d, P_GREEN), b = engine_out(d, P_BLUE);
    uint32_t w = engine_has_prop(t, P_WHITE) ? engine_out(d, P_WHITE) : 0;
    r += w, g += w, b += w;
    uint32_t m = r > g ? r : g;
    m = m > b ? m : b;
    if (m < 20)
        return 7; /* no color set: white, readable */
    return (uint8_t)((r * 5 > m * 2 ? 1 : 0) | (g * 5 > m * 2 ? 2 : 0) | (b * 5 > m * 2 ? 4 : 0));
}

static int same7(const char *a, const char *b) /* the Pi's lib has no memcmp */
{
    for (int i = 0; i < 7; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static void lcd(surface_t *s, show_engine_t *e)
{
    for (uint32_t i = 0; i < SURF_STRIPS; i++)
    {
        char top[7], bottom[7];
        strip_text(s, e, i, top, bottom);
        for (uint32_t row = 0; row < 2; row++)
        {
            const char *txt = row ? bottom : top;
            char *sent = s->lcd_sent + row * SURF_STRIPS * 7 + i * 7;
            if (s->synced && same7(sent, txt))
                continue;
            memcpy(sent, txt, 7);
            uint8_t b[7 + 7] = {0xf0, 0x00, 0x00, 0x66, 0x14, 0x12, (uint8_t)(row * 56 + i * 7)};
            memcpy(b + 7, txt, 7);
            send(s, b, 14);
            uint8_t end = 0xf7;
            send(s, &end, 1);
        }
    }
    uint8_t col[SURF_STRIPS];
    int changed = !s->synced;
    for (uint32_t i = 0; i < SURF_STRIPS; i++)
    {
        col[i] = strip_color(s, e, i);
        changed |= col[i] != s->color_sent[i];
    }
    if (changed)
    {
        memcpy(s->color_sent, col, sizeof(col));
        uint8_t b[6 + SURF_STRIPS + 1] = {0xf0, 0x00, 0x00, 0x66, 0x14, 0x72};
        memcpy(b + 6, col, SURF_STRIPS);
        b[6 + SURF_STRIPS] = 0xf7;
        send(s, b, sizeof(b));
    }
}

/* the 10-digit display: the tempo (BPM) in the left three digits, the current
 * cue right-aligned in the other seven, dots between its parts;
 * the 2-digit one: the first channel on the faders (bank mode), or "SE" */
static void segments(surface_t *s, show_engine_t *e)
{
    char seg[12]; /* [0..9] digits right to left, [10] [11] assignment */
    memset(seg, ' ', sizeof(seg));
    if (e->current_cue != CUE_NONE)
    {
        char txt[16];
        cue_format(e->current_cue, txt);
        uint32_t k = 0;
        for (int32_t j = (int32_t)strlen(txt) - 1; j >= 0 && k < 7; j--)
        {
            if (txt[j] == '.')
                continue;
            seg[k] = txt[j];
            if (j + 1 < (int32_t)strlen(txt) && txt[j + 1] == '.')
                seg[k] = (char)(seg[k] | 0x80); /* dot after this digit */
            k++;
        }
    }
    /* the tempo in the three left digits (the "bars" group), whole BPM */
    uint32_t bpm = (e->bpm_milli + 500) / 1000;
    seg[9] = bpm >= 100 ? (char)('0' + bpm / 100) : ' ';
    seg[8] = (char)('0' + bpm / 10 % 10);
    seg[7] = (char)('0' + bpm % 10);
    if (s->sel_mode)
        seg[11] = 'S', seg[10] = 'E';
    else
    {
        uint32_t b = (s->bank / SURF_STRIPS + 1) % 100;
        seg[11] = b >= 10 ? (char)('0' + b / 10) : ' ';
        seg[10] = (char)('0' + b % 10);
    }
    for (uint32_t k = 0; k < 12; k++)
    {
        if (s->synced && s->seg_sent[k] == seg[k])
            continue;
        s->seg_sent[k] = seg[k];
        uint8_t ch = (uint8_t)(seg[k] & 0x7f);
        uint8_t v = ch >= 0x40 ? (uint8_t)(ch - 0x40) : ch; /* letters: 0x01.. */
        if (seg[k] & 0x80)
            v |= 0x40;
        uint8_t b[3] = {0xb0, (uint8_t)(0x40 + k), v};
        send(s, b, 3);
    }
}

void surface_poll(surface_t *s, show_engine_t *e, uint32_t now_ms)
{
    if (s->synced && (int32_t)(now_ms - s->next_ms) < 0)
        return;
    s->next_ms = now_ms + SURF_PERIOD_MS;

    for (uint32_t i = 0; i < SURF_STRIPS; i++)
    {
        uint32_t c = surface_strip_chan(s, e, i);
        uint32_t v = dim_chan(e, c) ? e->chan[c]->val[P_DIM] : 0;
        motor(s, i, v * FADER_MAX / 255);
        led(s, MC_SELECT + i, c && engine_is_selected(e, c) ? 0x7f : 0);
        led(s, MC_MUTE + i, c && mute_find(s, c) >= 0 ? 0x7f : 0);
    }
    /* the master shows the crossfade; otherwise it rests at the bottom */
    motor(s, SURF_STRIPS, e->xf_active ? (uint32_t)e->xf_pos * FADER_MAX / 1000 : 0);

    led(s, MC_FLIP, s->flip ? 0x7f : 0);
    led(s, MC_GLOBAL, s->sel_mode ? 0x7f : 0);
    led(s, MC_SCRUB, s->scrub ? 0x7f : 0);
    led(s, MC_STOP, e->blackout ? 0x01 : 0); /* blinking: blackout is on */
    led(s, MC_RECORD, engine_is_modified(e) ? 0x7f : 0);
    led(s, MC_FFWD, engine_next_cue(e, e->current_cue) ? 0x7f : 0);
    led(s, MC_REWIND, engine_prev_cue(e, e->current_cue) ? 0x7f : 0);
    led(s, MC_PLAY, e->n_fxi ? 0x7f : 0);
    /* Click (tap) flashes on each beat: lit for its first quarter */
    int64_t bm = (int64_t)(int32_t)(e->now_ms - e->beat_origin) * (int64_t)e->bpm_milli / 60000;
    led(s, MC_CLICK, ((bm % 1000) + 1000) % 1000 < 250 ? 0x7f : 0);

    lcd(s, e);
    segments(s, e);
    s->synced = 1;
}
