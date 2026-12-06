/*
 * Command-line parser, validator and executor. See CMD.md for the grammar.
 *
 * cmd_eval() is the single state machine behind both preview and execution:
 *   parse   - token bytes -> cmd_t, or SYNTAX / INCOMPLETE (pure, no engine)
 *   check   - cmd_t against an engine state -> warnings, errors, confirms
 *   execute - only with CMD_EXEC, only if nothing above stopped it
 * The host runs it without CMD_EXEC on every keystroke; the Pi runs it with
 * CMD_EXEC on the received line. Because the parse step is shared, a line the
 * host lets through always parses the same way on the Pi.
 */
#include "cmd.h"
#include "keys.h"
#include "sb.h"
#include "wire.h"
#include "mem.h"

cmd_io_t cmd_io;

/* ------------------------------------------------------------------ */
/* parsed command                                                       */
/* ------------------------------------------------------------------ */

typedef enum
{
    K_NONE = 0,
    K_SELECT,
    K_ACTIONS,
    K_RECORD,
    K_UPDATE,
    K_GOTO,
    K_MOVE,
    K_NEXT,
    K_PREV,
    K_CLEARSEL,
    K_PATCH_CHAN,
    K_PATCH_TYPE,
    K_DEL_CHAN,
    K_DEL_CUE,
    K_DEL_TYPE,
    K_SAVE,
    K_LOAD,
    K_COPY_CUE,
    K_COPY_CHAN,
    K_EFFECT,
    K_FX_LOAD,
    K_BUMP,
} kind_t;

#define A_AT 1u
#define A_COLOR 2u
#define A_POS 4u
#define A_FOCUS 8u

#define TA_COUNT 1u
#define TA_AT 2u
#define TA_COLOR 4u
#define TA_POS 8u
#define TA_RANGE 16u
#define TA_FOCUS 32u
#define TA_WHEEL 64u

typedef struct
{
    kind_t kind;

    uint8_t has_chans;
    uint16_t n_chans;
    uint16_t chans[MAX_CHAN];

    uint8_t act;
    uint8_t at;       /* percent */
    uint8_t color[4]; /* percent */
    uint8_t n_color;
    uint16_t pan, tilt; /* degrees */
    uint8_t focus;      /* percent */

    uint8_t has_time;
    uint32_t time_ms;

    uint32_t cue_a, cue_b;
    uint32_t type, addr, slot;

    uint8_t tattr;
    uint16_t t_count, t_at, t_focus, t_pan, t_tilt, t_pan_range, t_tilt_range;
    uint16_t t_color[4];
    uint8_t t_ncolor;
    uint8_t t_ndef;
    type_default_t t_def[MAX_DEFAULTS];
    uint16_t t_wheel_off;
    uint8_t t_nwheel;
    wheel_slot_t t_wheel[MAX_WHEEL];

    /* Effect n [p ...] / Effect [n] Out / Load Effect n */
    uint8_t fx_slot, fx_out, fx_np;
    uint32_t fx_given; /* bit k: parameter k was typed (a lone '.' keeps it) */
    double fx_p[FX_MAX_PARAMS];
} cmd_t;

/* Static: cmd_t is ~2 KB and the Pi stack is small. Not reentrant. */
static cmd_t cmd;
static uint8_t seen[MAX_CHAN + 1];

/* ------------------------------------------------------------------ */
/* parser                                                               */
/* ------------------------------------------------------------------ */

#define MAX_EDITS 16

typedef struct
{
    const char *s;
    uint32_t n, i;
    cmd_result_t *r;
    int fail;
    struct
    {
        uint32_t start, end, value;
    } edits[MAX_EDITS];
    uint32_t n_edits;
} parser_t;

static int is_digit(int c) { return c >= '0' && c <= '9'; }

static void p_incomplete(parser_t *p, const char *expects)
{
    if (p->fail)
        return;
    p->fail = 1;
    p->r->status = CR_INCOMPLETE;
    p->r->err_pos = p->n;
    sb_t sb;
    sb_init(&sb, p->r->msg, CMD_MSG_LEN);
    sb_puts(&sb, "expects: ");
    sb_puts(&sb, expects);
}

static void p_syntax(parser_t *p, const char *a, const char *b)
{
    if (p->fail)
        return;
    p->fail = 1;
    p->r->status = CR_SYNTAX;
    p->r->err_pos = p->i;
    sb_t sb;
    sb_init(&sb, p->r->msg, CMD_MSG_LEN);
    sb_puts(&sb, a);
    if (b)
        sb_puts(&sb, b);
}

/* next non-space byte, without consuming; 0 at end */
static int peek(parser_t *p)
{
    uint32_t j = p->i;
    while (j < p->n && p->s[j] == ' ')
        j++;
    return j < p->n ? p->s[j] : 0;
}

static void skip_sp(parser_t *p)
{
    while (p->i < p->n && p->s[p->i] == ' ')
        p->i++;
}

static void consume(parser_t *p)
{
    skip_sp(p);
    if (p->i < p->n)
        p->i++;
}

static int accept(parser_t *p, int c)
{
    if (p->fail || peek(p) != c)
        return 0;
    consume(p);
    return 1;
}

static void expect(parser_t *p, int c, const char *name)
{
    if (p->fail)
        return;
    int ch = peek(p);
    if (!ch)
        p_incomplete(p, name);
    else if (ch != c)
    {
        skip_sp(p);
        p_syntax(p, "expected ", name);
    }
    else
        consume(p);
}

/* Integer in [lo, hi]. Out of range: clamp (recorded as an edit) or error. */
static uint32_t p_num(parser_t *p, uint32_t lo, uint32_t hi, int clamp, const char *what)
{
    if (p->fail)
        return lo;
    int ch = peek(p);
    if (!ch)
    {
        p_incomplete(p, what);
        return lo;
    }
    skip_sp(p);
    if (!is_digit(ch))
    {
        p_syntax(p, "expected ", what);
        return lo;
    }
    uint32_t start = p->i, v = 0;
    while (p->i < p->n && is_digit(p->s[p->i]))
    {
        if (v < 100000000u)
            v = v * 10 + (p->s[p->i] - '0');
        p->i++;
    }
    if (v < lo || v > hi)
    {
        if (clamp)
        {
            v = v < lo ? lo : hi;
            if (p->n_edits < MAX_EDITS)
            {
                p->edits[p->n_edits].start = start;
                p->edits[p->n_edits].end = p->i;
                p->edits[p->n_edits].value = v;
                p->n_edits++;
            }
        }
        else
        {
            char buf[CMD_MSG_LEN];
            sb_t sb;
            sb_init(&sb, buf, sizeof(buf));
            sb_puts(&sb, " must be ");
            sb_putu(&sb, lo);
            sb_puts(&sb, "-");
            sb_putu(&sb, hi);
            p->i = start;
            p_syntax(p, what, buf);
        }
    }
    return v;
}

/* Mandatory space between two numbers. */
static void p_sep(parser_t *p, const char *what)
{
    if (p->fail)
        return;
    if (p->i >= p->n)
    {
        char buf[64];
        sb_t sb;
        sb_init(&sb, buf, sizeof(buf));
        sb_puts(&sb, "space, then ");
        sb_puts(&sb, what);
        p_incomplete(p, buf);
        return;
    }
    if (p->s[p->i] != ' ')
    {
        p_syntax(p, "expected space before ", what);
        return;
    }
    skip_sp(p);
}

/* An optional extra tuple value follows: space(s) then a digit. */
static int p_more_num(parser_t *p)
{
    if (p->fail)
        return 0;
    uint32_t j = p->i;
    if (j >= p->n || p->s[j] != ' ')
        return 0;
    while (j < p->n && p->s[j] == ' ')
        j++;
    return j < p->n && is_digit(p->s[j]);
}

/* Seconds with optional decimals -> ms. */
static uint32_t p_secs(parser_t *p)
{
    uint32_t sec = p_num(p, 0, 86400, 0, "seconds");
    uint32_t frac = 0, scale = 100;
    if (p->fail)
        return 0;
    if (p->i < p->n && p->s[p->i] == '.')
    {
        p->i++;
        while (p->i < p->n && is_digit(p->s[p->i]))
        {
            frac += (p->s[p->i] - '0') * scale;
            scale /= 10;
            p->i++;
        }
    }
    return sec * 1000 + frac;
}

static uint32_t p_cue(parser_t *p)
{
    uint32_t x = p_num(p, 0, 999, 0, "cue number"), y = 0, z = 0;
    if (!p->fail && p->i < p->n && p->s[p->i] == '.')
    {
        p->i++;
        y = p_num(p, 0, 999, 0, "cue part");
        if (!p->fail && p->i < p->n && p->s[p->i] == '.')
        {
            p->i++;
            z = p_num(p, 0, 999, 0, "cue part");
        }
    }
    uint32_t v = CUE_MAKE(x, y, z);
    if (!p->fail && v == 0)
        p_syntax(p, "cue 0 is not valid", 0);
    return v;
}

static void add_chan(uint32_t ch)
{
    if (seen[ch] || cmd.n_chans >= MAX_CHAN)
        return;
    seen[ch] = 1;
    cmd.chans[cmd.n_chans++] = ch;
}

static void p_chanlist(parser_t *p)
{
    cmd.has_chans = 1;
    do
    {
        uint32_t a = p_num(p, 1, MAX_CHAN, 0, "channel");
        uint32_t b = a;
        if (accept(p, TOK_THRU))
            b = p_num(p, 1, MAX_CHAN, 0, "channel");
        if (p->fail)
            return;
        if (a <= b)
            for (uint32_t c = a; c <= b; c++)
                add_chan(c);
        else
            for (uint32_t c = a; c >= b; c--)
                add_chan(c);
    } while (accept(p, TOK_AND));
}

static int is_action(int ch)
{
    return ch == TOK_AT || ch == TOK_COLOR || ch == TOK_POS || ch == TOK_FOCUS;
}

static void p_time_opt(parser_t *p)
{
    if (accept(p, TOK_TIME))
    {
        cmd.has_time = 1;
        cmd.time_ms = p_secs(p);
    }
}

static void p_actions(parser_t *p)
{
    int any = 0;
    for (;;)
    {
        if (p->fail)
            return;
        int ch = peek(p);
        if (!ch)
        {
            if (!any)
                p_incomplete(p, "At Color Pos Focus");
            return;
        }
        if (ch == TOK_TIME)
        {
            if (!any)
            {
                skip_sp(p);
                p_syntax(p, "Time needs an action before it", 0);
                return;
            }
            p_time_opt(p);
            return; /* Time ends the line; trailing input is reported by the caller */
        }
        if (!is_action(ch))
        {
            if (!any)
            {
                skip_sp(p);
                p_syntax(p, "expected At Color Pos Focus", 0);
            }
            return;
        }
        consume(p);
        any = 1;
        switch (ch)
        {
        case TOK_AT:
        {
            int c2 = peek(p);
            if (c2 == TOK_FULL)
            {
                consume(p);
                cmd.at = 100;
            }
            else if (c2 == TOK_OUT)
            {
                consume(p);
                cmd.at = 0;
            }
            else if (!c2)
                p_incomplete(p, "level, Full or Out");
            else
                cmd.at = p_num(p, 0, 100, 1, "level");
            cmd.act |= A_AT;
            break;
        }
        case TOK_COLOR:
            cmd.color[0] = p_num(p, 0, 100, 1, "red");
            p_sep(p, "green");
            cmd.color[1] = p_num(p, 0, 100, 1, "green");
            p_sep(p, "blue");
            cmd.color[2] = p_num(p, 0, 100, 1, "blue");
            cmd.n_color = 3;
            if (p_more_num(p))
            {
                skip_sp(p);
                cmd.color[3] = p_num(p, 0, 100, 1, "white");
                cmd.n_color = 4;
            }
            cmd.act |= A_COLOR;
            break;
        case TOK_POS:
            cmd.pan = p_num(p, 0, 9999, 0, "pan degrees");
            p_sep(p, "tilt degrees");
            cmd.tilt = p_num(p, 0, 9999, 0, "tilt degrees");
            cmd.act |= A_POS;
            break;
        case TOK_FOCUS:
            cmd.focus = p_num(p, 0, 100, 1, "focus");
            cmd.act |= A_FOCUS;
            break;
        }
    }
}

static void p_typeattrs(parser_t *p)
{
    int any = 0;
    for (;;)
    {
        if (p->fail)
            return;
        int ch = peek(p);
        if (!ch)
        {
            if (!any)
                p_incomplete(p, "Chan At Color Pos Focus Default Wheel");
            return;
        }
        if (ch != TOK_CHAN && ch != TOK_AT && ch != TOK_COLOR && ch != TOK_POS &&
            ch != TOK_FOCUS && ch != TOK_DEFAULT && ch != TOK_WHEEL)
        {
            if (!any)
            {
                skip_sp(p);
                p_syntax(p, "expected Chan At Color Pos Focus Default Wheel", 0);
            }
            return;
        }
        consume(p);
        any = 1;
        switch (ch)
        {
        case TOK_CHAN:
            cmd.t_count = p_num(p, 1, DMX_UNIVERSE, 0, "channel count");
            cmd.tattr |= TA_COUNT;
            break;
        case TOK_AT:
            cmd.t_at = p_num(p, 1, DMX_UNIVERSE, 0, "dimmer offset");
            cmd.tattr |= TA_AT;
            break;
        case TOK_COLOR:
            cmd.t_color[0] = p_num(p, 1, DMX_UNIVERSE, 0, "red offset");
            p_sep(p, "green offset");
            cmd.t_color[1] = p_num(p, 1, DMX_UNIVERSE, 0, "green offset");
            p_sep(p, "blue offset");
            cmd.t_color[2] = p_num(p, 1, DMX_UNIVERSE, 0, "blue offset");
            cmd.t_ncolor = 3;
            if (p_more_num(p))
            {
                skip_sp(p);
                cmd.t_color[3] = p_num(p, 1, DMX_UNIVERSE, 0, "white offset");
                cmd.t_ncolor = 4;
            }
            cmd.tattr |= TA_COLOR;
            break;
        case TOK_POS:
            cmd.t_pan = p_num(p, 1, DMX_UNIVERSE, 0, "pan offset");
            p_sep(p, "tilt offset");
            cmd.t_tilt = p_num(p, 1, DMX_UNIVERSE, 0, "tilt offset");
            cmd.tattr |= TA_POS;
            if (accept(p, TOK_RANGE))
            {
                cmd.t_pan_range = p_num(p, 1, 9999, 0, "pan range");
                p_sep(p, "tilt range");
                cmd.t_tilt_range = p_num(p, 1, 9999, 0, "tilt range");
                cmd.tattr |= TA_RANGE;
            }
            break;
        case TOK_FOCUS:
            cmd.t_focus = p_num(p, 1, DMX_UNIVERSE, 0, "focus offset");
            cmd.tattr |= TA_FOCUS;
            break;
        case TOK_WHEEL:
            /* w <slot> <dmx> <r> <g> <b> { + <dmx> <r> <g> <b> }: replaces the table */
            cmd.t_wheel_off = p_num(p, 1, DMX_UNIVERSE, 0, "wheel offset");
            cmd.t_nwheel = 0;
            cmd.tattr |= TA_WHEEL;
            do
            {
                if (cmd.t_nwheel >= MAX_WHEEL)
                {
                    p_syntax(p, "too many wheel colors (16 max)", 0);
                    return;
                }
                wheel_slot_t *w = &cmd.t_wheel[cmd.t_nwheel];
                if (cmd.t_nwheel == 0)
                    p_sep(p, "wheel DMX value"); /* later entries follow a + */
                else
                    skip_sp(p);
                w->dmx = (uint8_t)p_num(p, 0, 255, 1, "wheel DMX value");
                static const char *what[3] = {"wheel red %", "wheel green %", "wheel blue %"};
                uint8_t *rgb[3] = {&w->r, &w->g, &w->b};
                for (int k = 0; k < 3; k++)
                {
                    p_sep(p, what[k]);
                    *rgb[k] = (uint8_t)((p_num(p, 0, 100, 1, what[k]) * 255 + 50) / 100);
                }
                if (p->fail)
                    return;
                cmd.t_nwheel++;
            } while (accept(p, TOK_AND));
            break;
        case TOK_DEFAULT:
        {
            uint32_t off = p_num(p, 1, DMX_UNIVERSE, 0, "default offset");
            p_sep(p, "default value");
            uint32_t val = p_num(p, 0, 255, 1, "default value");
            if (p->fail)
                return;
            uint32_t k;
            for (k = 0; k < cmd.t_ndef; k++)
                if (cmd.t_def[k].offset == off)
                    break;
            if (k == cmd.t_ndef)
            {
                if (cmd.t_ndef >= MAX_DEFAULTS)
                {
                    p_syntax(p, "too many defaults", 0);
                    return;
                }
                cmd.t_ndef++;
            }
            cmd.t_def[k].offset = off;
            cmd.t_def[k].value = val;
            break;
        }
        }
    }
}

/* An optional effect parameter follows: space(s), then a digit or a '.'. */
static int p_more_param(parser_t *p)
{
    if (p->fail)
        return 0;
    uint32_t j = p->i;
    if (j >= p->n || p->s[j] != ' ')
        return 0;
    while (j < p->n && p->s[j] == ' ')
        j++;
    return j < p->n && (is_digit(p->s[j]) || p->s[j] == TOK_DOT);
}

/* digits [. digits] or . digits, at p->i */
static double p_decimal(parser_t *p)
{
    uint32_t ip = 0, fnum = 0, fden = 1;
    int any = 0;
    while (p->i < p->n && is_digit(p->s[p->i]))
    {
        if (ip < 100000000u)
            ip = ip * 10 + (uint32_t)(p->s[p->i] - '0');
        p->i++;
        any = 1;
    }
    if (p->i < p->n && p->s[p->i] == TOK_DOT)
    {
        p->i++;
        while (p->i < p->n && is_digit(p->s[p->i]))
        {
            if (fden < 1000000u)
            {
                fnum = fnum * 10 + (uint32_t)(p->s[p->i] - '0');
                fden *= 10;
            }
            p->i++;
            any = 1;
        }
    }
    if (!any)
        p_syntax(p, "expected a number", 0);
    return (double)ip + (double)fnum / (double)fden;
}

/* after Effect: Out | n Out | n {param} ; then [Time t] */
static void p_effect(parser_t *p)
{
    int c = peek(p);
    if (!c)
    {
        p_incomplete(p, "effect number or Out");
        return;
    }
    if (c == TOK_OUT)
    {
        consume(p);
        cmd.fx_out = 1;
        p_time_opt(p);
        return;
    }
    cmd.fx_slot = (uint8_t)p_num(p, 1, MAX_FX, 0, "effect number");
    if (p->fail)
        return;
    if (accept(p, TOK_OUT))
    {
        cmd.fx_out = 1;
        p_time_opt(p);
        return;
    }
    while (p_more_param(p))
    {
        if (cmd.fx_np >= FX_MAX_PARAMS)
        {
            skip_sp(p);
            p_syntax(p, "at most 8 parameters", 0);
            return;
        }
        skip_sp(p);
        if (p->s[p->i] == TOK_DOT && !(p->i + 1 < p->n && is_digit(p->s[p->i + 1])))
        {
            p->i++; /* a lone '.': keep this parameter */
            cmd.fx_np++;
            continue;
        }
        cmd.fx_p[cmd.fx_np] = p_decimal(p);
        cmd.fx_given |= 1u << cmd.fx_np;
        cmd.fx_np++;
    }
    p_time_opt(p);
}

static const char *tok_word(int c)
{
    switch (c)
    {
    case TOK_CHAN: return "Chan";
    case TOK_THRU: return "Thru";
    case TOK_AT: return "At";
    case TOK_AND: return "+";
    case TOK_CUE: return "Cue";
    case TOK_PATCH: return "Patch";
    case TOK_RECORD: return "Record";
    case TOK_UPDATE: return "Update";
    case TOK_GOTO: return "Goto Cue";
    case TOK_MOVE: return "Move";
    case TOK_DELETE: return "Delete";
    case TOK_SAVE: return "Save";
    case TOK_LOAD: return "Load";
    case TOK_COLOR: return "Color";
    case TOK_POS: return "Pos";
    case TOK_FOCUS: return "Focus";
    case TOK_FULL: return "Full";
    case TOK_OUT: return "Out";
    case TOK_TIME: return "Time";
    case TOK_DEFAULT: return "Default";
    case TOK_RANGE: return "Range";
    case TOK_COPY: return "Copy";
    case TOK_EFFECT: return "Effect";
    case TOK_FXLOAD: return "Load Effect";
    case TOK_BUMP: return "Bump";
    case TOK_WHEEL: return "Wheel";
    case TOK_NEXT: return "Next";
    case TOK_PREV: return "Prev";
    case TOK_CLEARSEL: return "Clear";
    }
    return 0;
}

static void parse(parser_t *p)
{
    int ch = peek(p);
    if (!ch)
    {
        p->fail = 1;
        p->r->status = CR_EMPTY;
        return;
    }
    if (is_action(ch))
    {
        cmd.kind = K_ACTIONS;
        p_actions(p);
    }
    else
    {
        consume(p);
        switch (ch)
        {
        case TOK_CHAN:
            p_chanlist(p);
            if (accept(p, TOK_EFFECT))
            {
                cmd.kind = K_EFFECT;
                p_effect(p);
                break;
            }
            cmd.kind = peek(p) ? K_ACTIONS : K_SELECT;
            if (cmd.kind == K_ACTIONS)
                p_actions(p);
            break;
        case TOK_EFFECT:
            cmd.kind = K_EFFECT;
            p_effect(p);
            break;
        case TOK_BUMP: /* Bump [Cue n]: no cue = the current cue */
            cmd.kind = K_BUMP;
            if (accept(p, TOK_CUE))
                cmd.cue_a = p_cue(p);
            break;
        case TOK_FXLOAD:
            cmd.kind = K_FX_LOAD;
            cmd.fx_slot = (uint8_t)p_num(p, 1, MAX_FX, 0, "effect number");
            break;
        case TOK_RECORD:
        case TOK_UPDATE:
            cmd.kind = ch == TOK_RECORD ? K_RECORD : K_UPDATE;
            expect(p, TOK_CUE, "Cue");
            cmd.cue_a = p_cue(p);
            p_time_opt(p);
            break;
        case TOK_GOTO:
            cmd.kind = K_GOTO;
            cmd.cue_a = p_cue(p);
            p_time_opt(p);
            break;
        case TOK_MOVE:
            cmd.kind = K_MOVE;
            expect(p, TOK_CUE, "Cue");
            cmd.cue_a = p_cue(p);
            p_sep(p, "target cue");
            cmd.cue_b = p_cue(p);
            break;
        case TOK_PATCH:
        {
            int c2 = peek(p);
            if (!c2)
                p_incomplete(p, "Chan, or a type number");
            else if (c2 == TOK_CHAN)
            {
                consume(p);
                cmd.kind = K_PATCH_CHAN;
                p_chanlist(p);
                p_sep(p, "type number");
                cmd.type = p_num(p, 1, MAX_TYPE, 0, "type");
                expect(p, TOK_AT, "At address");
                cmd.addr = p_num(p, 1, DMX_UNIVERSE, 0, "address");
            }
            else if (is_digit(c2))
            {
                cmd.kind = K_PATCH_TYPE;
                cmd.type = p_num(p, 1, MAX_TYPE, 0, "type");
                p_typeattrs(p);
            }
            else
            {
                skip_sp(p);
                p_syntax(p, "expected Chan or a type number", 0);
            }
            break;
        }
        case TOK_DELETE:
        {
            int c2 = peek(p);
            if (!c2)
                p_incomplete(p, "Chan Cue Patch");
            else if (c2 == TOK_CHAN)
            {
                consume(p);
                cmd.kind = K_DEL_CHAN;
                p_chanlist(p);
            }
            else if (c2 == TOK_CUE)
            {
                consume(p);
                cmd.kind = K_DEL_CUE;
                cmd.cue_a = p_cue(p);
            }
            else if (c2 == TOK_PATCH)
            {
                consume(p);
                cmd.kind = K_DEL_TYPE;
                cmd.type = p_num(p, 1, MAX_TYPE, 0, "type");
            }
            else
            {
                skip_sp(p);
                p_syntax(p, "expected Chan Cue Patch", 0);
            }
            break;
        }
        case TOK_COPY:
        {
            int c2 = peek(p);
            if (!c2)
                p_incomplete(p, "Chan Cue");
            else if (c2 == TOK_CUE)
            {
                consume(p);
                cmd.kind = K_COPY_CUE;
                cmd.cue_a = p_cue(p);
                expect(p, TOK_CUE, "Cue");
                cmd.cue_b = p_cue(p);
            }
            else if (c2 == TOK_CHAN)
            {
                consume(p);
                cmd.kind = K_COPY_CHAN;
                cmd.addr = p_num(p, 1, MAX_CHAN, 0, "channel"); /* the source */
                expect(p, TOK_CHAN, "Chan");
                p_chanlist(p);
            }
            else
            {
                skip_sp(p);
                p_syntax(p, "expected Chan Cue", 0);
            }
            break;
        }
        case TOK_SAVE:
        case TOK_LOAD:
            cmd.kind = ch == TOK_SAVE ? K_SAVE : K_LOAD;
            cmd.slot = p_num(p, 1, 99, 0, "slot");
            break;
        case TOK_NEXT:
            cmd.kind = K_NEXT;
            break;
        case TOK_PREV:
            cmd.kind = K_PREV;
            break;
        case TOK_CLEARSEL:
            cmd.kind = K_CLEARSEL;
            break;
        default:
            p->i--;
            p_syntax(p, "unknown command", 0);
            return;
        }
    }
    if (!p->fail && peek(p))
    {
        skip_sp(p);
        const char *w = tok_word(p->s[p->i]);
        p_syntax(p, "unexpected ", w ? w : "input");
    }
}

/* ------------------------------------------------------------------ */
/* validation + execution                                               */
/* ------------------------------------------------------------------ */

typedef struct
{
    show_engine_t *e;
    cmd_result_t *r;
    int exec;      /* CMD_EXEC */
    int confirmed; /* CMD_CONFIRMED */
    int stop;      /* error or confirm: do nothing */
    sb_t warn;
    char warnbuf[CMD_MSG_LEN];
    char tmp[CMD_MSG_LEN];
    char info[CMD_MSG_LEN]; /* shown when there is no warning (effect parameters) */
} ctx_t;

static sb_t *tmp_sb(ctx_t *x, sb_t *sb)
{
    sb_init(sb, x->tmp, sizeof(x->tmp));
    return sb;
}

static void c_error(ctx_t *x, const char *msg)
{
    if (x->stop)
        return;
    x->stop = 1;
    x->r->status = CR_ERROR;
    sb_t sb;
    sb_init(&sb, x->r->msg, CMD_MSG_LEN);
    sb_puts(&sb, msg);
}

static void c_warn(ctx_t *x, const char *msg)
{
    if (x->warn.len)
        sb_puts(&x->warn, "; ");
    sb_puts(&x->warn, msg);
}

/* Returns 1 if execution must stop to ask the user. In preview it only warns. */
static int c_confirm(ctx_t *x, const char *question)
{
    if (x->stop || x->confirmed)
        return 0;
    if (!x->exec)
    {
        c_warn(x, question);
        return 0;
    }
    x->stop = 1;
    x->r->status = CR_CONFIRM;
    sb_t sb;
    sb_init(&sb, x->r->msg, CMD_MSG_LEN);
    sb_puts(&sb, question);
    return 1;
}

static void warn_count(ctx_t *x, uint32_t n, const char *what)
{
    if (!n)
        return;
    sb_t sb;
    tmp_sb(x, &sb);
    sb_putu(&sb, n);
    sb_puts(&sb, what);
    c_warn(x, x->tmp);
}

static uint8_t pct255(uint32_t pct) { return (uint8_t)((pct * 255 + 50) / 100); }

static void do_actions(ctx_t *x)
{
    show_engine_t *e = x->e;
    const uint16_t *chans = cmd.has_chans ? cmd.chans : e->sel;
    uint32_t n = cmd.has_chans ? cmd.n_chans : e->sel_n;
    uint32_t time = cmd.has_time ? cmd.time_ms : 0;
    uint32_t unpatched = 0, patched = 0, miss_at = 0, miss_color = 0, miss_pos = 0,
             miss_focus = 0, drop_w = 0, clamp_pos = 0;

    if (cmd.kind == K_ACTIONS && n == 0)
    {
        c_error(x, "no channels selected");
        return;
    }
    if (x->exec && cmd.has_chans)
        engine_set_selection(e, cmd.chans, cmd.n_chans);

    for (uint32_t i = 0; i < n; i++)
    {
        uint32_t ch = chans[i];
        const fixture_type_t *t = engine_dev_type(e, e->chan[ch]);
        if (!t)
        {
            unpatched++;
            continue;
        }
        patched++;
        if (cmd.kind == K_SELECT)
            continue;

#define SET(prop, v)                                     \
    do                                                   \
    {                                                    \
        if (x->exec)                                     \
            engine_set_prop(e, ch, (prop), (v), time, 1); \
    } while (0)

        if (cmd.act & A_AT)
        {
            if (engine_has_prop(t, P_DIM))
                SET(P_DIM, pct255(cmd.at));
            else
                miss_at++;
        }
        if (cmd.act & A_COLOR)
        {
            int any = 0;
            for (uint32_t k = 0; k < 3; k++)
                if (engine_has_prop(t, (prop_t)(P_RED + k)))
                {
                    SET(P_RED + k, pct255(cmd.color[k]));
                    any = 1;
                }
            if (engine_has_prop(t, P_WHITE))
            {
                SET(P_WHITE, cmd.n_color == 4 ? pct255(cmd.color[3]) : 0);
                any = 1;
            }
            else if (cmd.n_color == 4 && any)
                drop_w++;
            if (!any)
                miss_color++;
        }
        if (cmd.act & A_POS)
        {
            int any = 0;
            if (engine_has_prop(t, P_PAN))
            {
                uint32_t range = t->pan_range ? t->pan_range : DEFAULT_PAN_RANGE;
                uint32_t deg = cmd.pan;
                if (deg > range)
                {
                    deg = range;
                    clamp_pos++;
                }
                SET(P_PAN, (uint8_t)(deg * 255 / range));
                any = 1;
            }
            if (engine_has_prop(t, P_TILT))
            {
                uint32_t range = t->tilt_range ? t->tilt_range : DEFAULT_TILT_RANGE;
                uint32_t deg = cmd.tilt;
                if (deg > range)
                {
                    deg = range;
                    clamp_pos++;
                }
                SET(P_TILT, (uint8_t)(deg * 255 / range));
                any = 1;
            }
            if (!any)
                miss_pos++;
        }
        if (cmd.act & A_FOCUS)
        {
            if (engine_has_prop(t, P_FOCUS))
                SET(P_FOCUS, pct255(cmd.focus));
            else
                miss_focus++;
        }
#undef SET
    }

    if (n && !patched)
        c_warn(x, "no patched channels");
    else
        warn_count(x, unpatched, " unpatched, skipped");
    warn_count(x, miss_at, " without At");
    warn_count(x, miss_color, " without Color");
    warn_count(x, miss_pos, " without Pos");
    warn_count(x, miss_focus, " without Focus");
    warn_count(x, drop_w, " without white: dropped");
    warn_count(x, clamp_pos, " Pos clamped to range");
}

static uint32_t count_patched(show_engine_t *e)
{
    uint32_t n = 0;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        if (engine_dev_type(e, e->chan[c]))
            n++;
    return n;
}

static void cue_msg(ctx_t *x, const char *a, uint32_t cue, const char *b)
{
    sb_t sb;
    tmp_sb(x, &sb);
    sb_puts(&sb, a);
    sb_cue(&sb, cue);
    sb_puts(&sb, b);
}

static void oom(ctx_t *x) { c_error(x, "out of memory"); }

static void do_cue_cmd(ctx_t *x)
{
    show_engine_t *e = x->e;
    cue_t *c = engine_find_cue(e, cmd.cue_a);

    switch (cmd.kind)
    {
    case K_RECORD:
        if (c)
        {
            cue_msg(x, "Cue ", cmd.cue_a, " exists. Overwrite?");
            if (c_confirm(x, x->tmp))
                return;
        }
        if (!count_patched(e))
            c_warn(x, "nothing patched: cue is empty");
        if (x->exec && !x->stop)
            if (engine_record(e, cmd.cue_a, cmd.has_time ? cmd.time_ms : DEFAULT_CUE_TIME_MS) < 0)
                oom(x);
        break;
    case K_UPDATE:
        if (!c)
        {
            cue_msg(x, "Cue ", cmd.cue_a, " does not exist");
            c_error(x, x->tmp);
            return;
        }
        if (x->exec)
        {
            if (cmd.has_time)
                c->time_ms = cmd.time_ms;
            else if (engine_update(e, cmd.cue_a) < 0)
                oom(x);
        }
        break;
    case K_GOTO:
        if (!c)
        {
            cue_msg(x, "Cue ", cmd.cue_a, " does not exist");
            c_error(x, x->tmp);
            return;
        }
        if (x->exec)
            engine_goto(e, c, cmd.has_time ? cmd.time_ms : c->time_ms);
        break;
    case K_NEXT:
    case K_PREV:
        c = cmd.kind == K_NEXT ? engine_next_cue(e, e->current_cue) : engine_prev_cue(e, e->current_cue);
        if (!c)
        {
            sb_t sb;
            sb_init(&sb, x->r->msg, CMD_MSG_LEN);
            sb_puts(&sb, cmd.kind == K_NEXT ? "no next cue" : "no previous cue");
            x->stop = 1; /* nothing to do (E35), still OK */
            x->r->status = CR_OK;
            return;
        }
        if (x->exec)
            engine_goto(e, c, c->time_ms);
        break;
    case K_MOVE:
        if (!c)
        {
            cue_msg(x, "Cue ", cmd.cue_a, " does not exist");
            c_error(x, x->tmp);
            return;
        }
        if (cmd.cue_a != cmd.cue_b && engine_find_cue(e, cmd.cue_b))
        {
            cue_msg(x, "Cue ", cmd.cue_b, " exists. Overwrite?");
            if (c_confirm(x, x->tmp))
                return;
        }
        if (x->exec && !x->stop)
            engine_move_cue(e, cmd.cue_a, cmd.cue_b);
        break;
    case K_DEL_CUE:
        if (!c)
        {
            cue_msg(x, "Cue ", cmd.cue_a, " does not exist");
            c_error(x, x->tmp);
            return;
        }
        cue_msg(x, "Delete cue ", cmd.cue_a, "?");
        if (c_confirm(x, x->tmp))
            return;
        if (x->exec && !x->stop)
            engine_delete_cue(e, cmd.cue_a);
        break;
    default:
        break;
    }
}

static void type_msg(ctx_t *x, const char *a, uint32_t n, const char *b)
{
    sb_t sb;
    tmp_sb(x, &sb);
    sb_puts(&sb, a);
    sb_putu(&sb, n);
    sb_puts(&sb, b);
}

static void do_patch_chan(ctx_t *x)
{
    show_engine_t *e = x->e;
    const fixture_type_t *t = &e->types[cmd.type];
    if (!t->defined)
    {
        type_msg(x, "Type ", cmd.type, " is not defined");
        c_error(x, x->tmp);
        return;
    }
    if (!t->chan_count)
    {
        type_msg(x, "Type ", cmd.type, " has no channel count");
        c_error(x, x->tmp);
        return;
    }
    uint32_t count = t->chan_count, repatch = 0, overlap = 0;
    for (uint32_t i = 0; i < cmd.n_chans; i++)
    {
        uint32_t start = cmd.addr + i * count, end = start + count - 1;
        if (end > DMX_UNIVERSE)
        {
            type_msg(x, "Chan ", cmd.chans[i], " would end past DMX 512");
            c_error(x, x->tmp);
            return;
        }
        if (e->chan[cmd.chans[i]])
            repatch++;
        /* overlap with fixtures outside this command */
        for (uint32_t c = 1; c <= MAX_CHAN; c++)
        {
            const device_t *d = e->chan[c];
            const fixture_type_t *dt = engine_dev_type(e, d);
            if (!dt || seen[c])
                continue;
            uint32_t ds = d->address, de = d->address + dt->chan_count - 1;
            if (start <= de && ds <= end)
            {
                overlap++;
                break;
            }
        }
    }
    warn_count(x, overlap, " overlap other fixtures");
    if (repatch)
    {
        type_msg(x, "Re-patch ", repatch, " channel(s)?");
        if (c_confirm(x, x->tmp))
            return;
    }
    if (!x->exec || x->stop)
        return;
    for (uint32_t i = 0; i < cmd.n_chans; i++)
        if (engine_patch(e, cmd.chans[i], cmd.type, cmd.addr + i * count) < 0)
        {
            oom(x);
            return;
        }
}

static void do_patch_type(ctx_t *x)
{
    show_engine_t *e = x->e;
    fixture_type_t t;
    if (e->types[cmd.type].defined)
        t = e->types[cmd.type];
    else
    {
        memset(&t, 0, sizeof(t));
        t.pan_range = DEFAULT_PAN_RANGE;
        t.tilt_range = DEFAULT_TILT_RANGE;
    }
    if (cmd.tattr & TA_COUNT)
        t.chan_count = cmd.t_count;
    if (cmd.tattr & TA_AT)
        t.offset[P_DIM] = cmd.t_at;
    if (cmd.tattr & TA_COLOR)
    {
        t.offset[P_RED] = cmd.t_color[0];
        t.offset[P_GREEN] = cmd.t_color[1];
        t.offset[P_BLUE] = cmd.t_color[2];
        t.offset[P_WHITE] = cmd.t_ncolor == 4 ? cmd.t_color[3] : 0;
    }
    if (cmd.tattr & TA_POS)
    {
        t.offset[P_PAN] = cmd.t_pan;
        t.offset[P_TILT] = cmd.t_tilt;
    }
    if (cmd.tattr & TA_RANGE)
    {
        t.pan_range = cmd.t_pan_range;
        t.tilt_range = cmd.t_tilt_range;
    }
    if (cmd.tattr & TA_FOCUS)
        t.offset[P_FOCUS] = cmd.t_focus;
    if (cmd.tattr & TA_WHEEL)
    {
        t.wheel_offset = cmd.t_wheel_off;
        t.n_wheel = cmd.t_nwheel;
        memcpy(t.wheel, cmd.t_wheel, sizeof(t.wheel));
    }
    for (uint32_t k = 0; k < cmd.t_ndef; k++)
    {
        uint32_t j;
        for (j = 0; j < t.n_defaults; j++)
            if (t.defaults[j].offset == cmd.t_def[k].offset)
                break;
        if (j == t.n_defaults)
        {
            if (t.n_defaults >= MAX_DEFAULTS)
            {
                c_error(x, "too many defaults");
                return;
            }
            t.n_defaults++;
        }
        t.defaults[j] = cmd.t_def[k];
    }

    if (t.chan_count)
    {
        uint32_t worst = 0;
        for (uint32_t p = 0; p < PROP_COUNT; p++)
            if (t.offset[p] > worst)
                worst = t.offset[p];
        for (uint32_t k = 0; k < t.n_defaults; k++)
            if (t.defaults[k].offset > worst)
                worst = t.defaults[k].offset;
        if (t.wheel_offset > worst)
            worst = t.wheel_offset;
        if (worst > t.chan_count)
        {
            sb_t sb;
            tmp_sb(x, &sb);
            sb_puts(&sb, "offset ");
            sb_putu(&sb, worst);
            sb_puts(&sb, " exceeds channel count ");
            sb_putu(&sb, t.chan_count);
            c_error(x, x->tmp);
            return;
        }
    }
    else
        c_warn(x, "set Chan <count> before patching");

    if (x->exec)
    {
        t.defined = 1;
        e->types[cmd.type] = t;
    }
}

static void do_delete_chan(ctx_t *x)
{
    show_engine_t *e = x->e;
    uint32_t n = 0;
    for (uint32_t i = 0; i < cmd.n_chans; i++)
        if (e->chan[cmd.chans[i]])
            n++;
    if (!n)
    {
        c_warn(x, "none of these are patched");
        return;
    }
    type_msg(x, "Delete ", n, " channel(s) from patch?");
    if (c_confirm(x, x->tmp))
        return;
    if (x->exec)
        for (uint32_t i = 0; i < cmd.n_chans; i++)
            engine_unpatch(e, cmd.chans[i]);
}

static void do_delete_type(ctx_t *x)
{
    show_engine_t *e = x->e;
    if (!e->types[cmd.type].defined)
    {
        type_msg(x, "Type ", cmd.type, " is not defined");
        c_error(x, x->tmp);
        return;
    }
    uint32_t users = 0;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        if (e->chan[c] && e->chan[c]->type == cmd.type)
            users++;
    sb_t sb;
    tmp_sb(x, &sb);
    sb_puts(&sb, "Delete type ");
    sb_putu(&sb, cmd.type);
    if (users)
    {
        sb_puts(&sb, " (used by ");
        sb_putu(&sb, users);
        sb_puts(&sb, " channel(s))");
    }
    sb_puts(&sb, "?");
    if (c_confirm(x, x->tmp))
        return;
    if (x->exec)
        memset(&e->types[cmd.type], 0, sizeof(fixture_type_t));
}

static void do_copy_cue(ctx_t *x)
{
    show_engine_t *e = x->e;
    if (!engine_find_cue(e, cmd.cue_a))
    {
        cue_msg(x, "Cue ", cmd.cue_a, " does not exist");
        c_error(x, x->tmp);
        return;
    }
    if (cmd.cue_a == cmd.cue_b)
    {
        c_error(x, "copy onto itself");
        return;
    }
    if (engine_find_cue(e, cmd.cue_b))
    {
        cue_msg(x, "Cue ", cmd.cue_b, " exists. Overwrite?");
        if (c_confirm(x, x->tmp))
            return;
    }
    if (x->exec && !x->stop && engine_copy_cue(e, cmd.cue_a, cmd.cue_b) < 0)
        oom(x);
}

/* Pan/tilt are stored as a fraction of the type's range: copy degrees. */
static uint8_t copy_pos(const fixture_type_t *from, const fixture_type_t *to, prop_t p, uint8_t v, uint32_t *clamped)
{
    uint32_t def = p == P_PAN ? DEFAULT_PAN_RANGE : DEFAULT_TILT_RANGE;
    uint32_t rf = p == P_PAN ? from->pan_range : from->tilt_range;
    uint32_t rt = p == P_PAN ? to->pan_range : to->tilt_range;
    rf = rf ? rf : def;
    rt = rt ? rt : def;
    uint32_t deg = (v * rf + 127) / 255;
    if (deg > rt)
    {
        deg = rt;
        (*clamped)++;
    }
    return (uint8_t)((deg * 255 + rt / 2) / rt);
}

/* Copy Chan <src> Chan <list>: the source's live values (fade targets) onto
 * each target, for the properties both have. Sets the selection to the targets. */
static void do_copy_chan(ctx_t *x)
{
    show_engine_t *e = x->e;
    uint32_t src = cmd.addr;
    const device_t *s = e->chan[src];
    const fixture_type_t *ts = engine_dev_type(e, s);
    if (!ts)
    {
        type_msg(x, "Chan ", src, " is not patched");
        c_error(x, x->tmp);
        return;
    }
    if (x->exec)
        engine_set_selection(e, cmd.chans, cmd.n_chans);
    uint32_t unpatched = 0, patched = 0, nothing = 0, clamped = 0;
    for (uint32_t i = 0; i < cmd.n_chans; i++)
    {
        uint32_t ch = cmd.chans[i];
        const fixture_type_t *t = engine_dev_type(e, e->chan[ch]);
        if (ch == src)
            continue;
        if (!t)
        {
            unpatched++;
            continue;
        }
        patched++;
        int any = 0;
        for (uint32_t p = 0; p < PROP_COUNT; p++)
        {
            if (!engine_has_prop(t, (prop_t)p) || !engine_has_prop(ts, (prop_t)p))
                continue;
            uint8_t v = engine_target(s, (prop_t)p);
            if (p == P_PAN || p == P_TILT)
                v = copy_pos(ts, t, (prop_t)p, v, &clamped);
            if (x->exec)
                engine_set_prop(e, ch, (prop_t)p, v, 0, 1);
            any = 1;
        }
        if (!any)
            nothing++;
    }
    if (cmd.n_chans && !patched && unpatched)
        c_warn(x, "no patched channels");
    else
        warn_count(x, unpatched, " unpatched, skipped");
    warn_count(x, nothing, " share no properties with the source");
    warn_count(x, clamped, " Pos clamped to range");
}

static void do_save(ctx_t *x)
{
    show_engine_t *e = x->e;
    if (!cmd_io.save)
    {
        c_error(x, "Save is not available here");
        return;
    }
    if (cmd_io.slot_exists && cmd_io.slot_exists(cmd.slot))
    {
        type_msg(x, "Show ", cmd.slot, " exists. Overwrite?");
        if (c_confirm(x, x->tmp))
            return;
    }
    if (!x->exec || x->stop)
        return;
    int len = engine_serialize(e, 0, 0);
    uint8_t *buf = (uint8_t *)kalloc(len);
    if (!buf)
    {
        oom(x);
        return;
    }
    engine_serialize(e, buf, len);
    if (cmd_io.save(cmd.slot, buf, len) < 0)
        c_error(x, "save failed");
    kfree(buf);
}

static void do_load(ctx_t *x)
{
    static show_engine_t check; /* validate before replacing the live show */
    show_engine_t *e = x->e;
    if (!cmd_io.load)
    {
        c_error(x, "Load is not available here");
        return;
    }
    if (cmd_io.slot_exists && !cmd_io.slot_exists(cmd.slot))
    {
        type_msg(x, "Show ", cmd.slot, " does not exist");
        c_error(x, x->tmp);
        return;
    }
    type_msg(x, "Load show ", cmd.slot, "? The current show is replaced.");
    if (c_confirm(x, x->tmp))
        return;
    if (!x->exec || x->stop)
        return;
    uint8_t *buf = 0;
    uint32_t len = 0;
    if (cmd_io.load(cmd.slot, &buf, &len) < 0)
    {
        c_error(x, "load failed");
        return;
    }
    engine_init(&check);
    if (engine_deserialize(&check, buf, len) < 0)
    {
        c_error(x, "not a valid show file");
        kfree(buf);
        return;
    }
    engine_fx_free(&check); /* its Lua state too */
    engine_reset(&check);
    uint32_t version = e->version; /* keep counting up, so mirrors notice the change */
    engine_deserialize(e, buf, len);
    e->version = version;
    kfree(buf);
}

/* ------------------------------------------------------------------ */
/* effects (FX.md)                                                      */
/* ------------------------------------------------------------------ */

/* a parameter value: up to 3 decimals, trailing zeros trimmed */
static void sb_dec(sb_t *sb, double v)
{
    if (v < 0)
    {
        sb_putc(sb, '-');
        v = -v;
    }
    uint32_t milli = (uint32_t)(v * 1000.0 + 0.5);
    sb_putu(sb, milli / 1000);
    uint32_t f = milli % 1000;
    if (f)
    {
        char d[4] = {(char)('0' + f / 100), (char)('0' + f / 10 % 10), (char)('0' + f % 10), 0};
        for (int k = 2; k > 0 && d[k] == '0'; k--)
            d[k] = 0;
        sb_putc(sb, '.');
        sb_puts(sb, d);
    }
}

static void fx_name_msg(ctx_t *x, const char *a, uint32_t slot, const char *b)
{
    sb_t sb;
    tmp_sb(x, &sb);
    sb_puts(&sb, a);
    sb_putu(&sb, slot);
    if (x->e->fx[slot].ok)
    {
        sb_puts(&sb, " (");
        sb_puts(&sb, x->e->fx[slot].info.name);
        sb_puts(&sb, ")");
    }
    sb_puts(&sb, b);
}

/* does a running instance of slot (0 = any) cover one of chans? */
static int fx_running_on(show_engine_t *e, uint32_t slot, const uint16_t *chans, uint32_t n)
{
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        const fx_inst_t *f = &e->fxi[i];
        if ((slot && f->slot != slot) || f->stopping)
            continue;
        for (uint32_t k = 0; k < f->n; k++)
            for (uint32_t j = 0; j < n; j++)
                if (f->chans[k] == chans[j])
                    return 1;
    }
    return 0;
}

/* the running instance of slot whose first channel is chans[0], for showing
 * the values '.' keeps */
static const fx_inst_t *fx_inst_of(show_engine_t *e, uint32_t slot, uint16_t chan)
{
    for (uint32_t i = 0; i < e->n_fxi; i++)
        if (e->fxi[i].slot == slot && !e->fxi[i].stopping)
            for (uint32_t k = 0; k < e->fxi[i].n; k++)
                if (e->fxi[i].chans[k] == chan)
                    return &e->fxi[i];
    return 0;
}

static void do_effect(ctx_t *x)
{
    static uint16_t list[MAX_CHAN];
    show_engine_t *e = x->e;
    const uint16_t *chans = cmd.has_chans ? cmd.chans : e->sel;
    uint32_t n = cmd.has_chans ? cmd.n_chans : e->sel_n;
    uint32_t fade = cmd.has_time ? cmd.time_ms : 0;
    uint32_t slot = cmd.fx_slot;

    if (n == 0)
    {
        c_error(x, "no channels selected");
        return;
    }
    if (slot && !e->fx[slot].src)
    {
        fx_name_msg(x, "Effect ", slot, " is not defined (Load Effect reads fx/NN-name.lua)");
        c_error(x, x->tmp);
        return;
    }
    if (x->exec && cmd.has_chans)
        engine_set_selection(e, cmd.chans, cmd.n_chans);

    if (cmd.fx_out)
    {
        if (!fx_running_on(e, slot, chans, n))
        {
            if (slot)
                fx_name_msg(x, "Effect ", slot, " is not running on these channels");
            else
            {
                sb_t sb;
                sb_puts(tmp_sb(x, &sb), "no effects running on these channels");
            }
            c_warn(x, x->tmp);
        }
        if (x->exec)
        {
            engine_fx_stop(e, slot, chans, n, fade);
            e->fx_manual = 1;
        }
        return;
    }

    const fx_def_t *d = &e->fx[slot];
    if (!d->ok)
    {
        fx_name_msg(x, "Effect ", slot, " did not load: fix it and Load Effect again");
        c_error(x, x->tmp);
        return;
    }
    const fx_info_t *info = &d->info;
    if (cmd.fx_np > info->n_params)
    {
        sb_t sb;
        tmp_sb(x, &sb);
        sb_puts(&sb, info->name);
        sb_puts(&sb, " takes ");
        sb_putu(&sb, info->n_params);
        sb_puts(&sb, info->n_params == 1 ? " parameter" : " parameters");
        c_error(x, x->tmp);
        return;
    }

    /* patched channels only */
    uint32_t m = 0, unpatched = 0;
    for (uint32_t i = 0; i < n; i++)
        if (engine_dev_type(e, e->chan[chans[i]]))
            list[m++] = chans[i];
        else
            unpatched++;
    if (!m)
    {
        c_warn(x, "no patched channels");
        return;
    }
    warn_count(x, unpatched, " unpatched, skipped");

    /* parameters: clamp warnings, and the hint line */
    const fx_inst_t *run = fx_inst_of(e, slot, list[0]);
    sb_t hint;
    sb_init(&hint, x->info, sizeof(x->info));
    sb_puts(&hint, info->name);
    sb_puts(&hint, info->n_params ? ":" : ": no parameters");
    for (uint32_t k = 0; k < info->n_params; k++)
    {
        const fx_param_t *pa = &info->param[k];
        double v = (cmd.fx_given & (1u << k)) ? cmd.fx_p[k] : run ? run->params[k] : pa->def;
        if ((cmd.fx_given & (1u << k)) && (v < pa->min || v > pa->max))
        {
            v = v < pa->min ? pa->min : pa->max;
            sb_t sb;
            tmp_sb(x, &sb);
            sb_puts(&sb, pa->name);
            sb_puts(&sb, " clamped to ");
            sb_dec(&sb, v);
            c_warn(x, x->tmp);
        }
        int next = k == cmd.fx_np && !x->exec;
        sb_puts(&hint, next ? " [" : " ");
        sb_puts(&hint, pa->name);
        sb_putc(&hint, ' ');
        sb_dec(&hint, v);
        if (pa->unit[0])
        {
            sb_putc(&hint, ' ');
            sb_puts(&hint, pa->unit);
        }
        if (next)
            sb_putc(&hint, ']');
        if (k + 1 < info->n_params)
            sb_putc(&hint, ',');
    }

    if (x->exec && engine_fx_start(e, slot, list, m, cmd.fx_p, cmd.fx_given, fade) < 0)
        c_error(x, "too many effects running (64 at most)");
    else if (x->exec)
        e->fx_manual = 1;
}

/* Bump [Cue n]: fire the cue's effects again, on top, now */
static void do_bump(ctx_t *x)
{
    show_engine_t *e = x->e;
    uint32_t number = cmd.cue_a ? cmd.cue_a : e->current_cue;
    if (!number)
    {
        c_error(x, "no current cue to bump (Bump Cue n, or Goto a cue first)");
        return;
    }
    cue_t *c = engine_find_cue(e, number);
    if (!c)
    {
        cue_msg(x, "Cue ", number, " does not exist");
        c_error(x, x->tmp);
        return;
    }
    if (!c->n_fx)
    {
        cue_msg(x, "Cue ", number, " has no effects");
        c_warn(x, x->tmp);
        return;
    }
    if (!x->exec)
    {
        cue_msg(x, "fire the effects of cue ", number, " again");
        sb_t sb;
        sb_init(&sb, x->info, sizeof(x->info));
        sb_puts(&sb, x->tmp);
        return;
    }
    uint32_t added = 0;
    uint32_t fired = engine_fx_bump(e, c, &added);
    if (added)
        e->fx_manual = 1; /* effects the current state didn't have */
    sb_t sb;
    sb_init(&sb, x->info, sizeof(x->info));
    sb_puts(&sb, "bumped cue ");
    sb_cue(&sb, number);
    sb_puts(&sb, ": ");
    sb_putu(&sb, fired);
    sb_puts(&sb, fired == 1 ? " effect" : " effects");
}

static void do_fx_load(ctx_t *x)
{
    show_engine_t *e = x->e;
    uint32_t slot = cmd.fx_slot;
    if (!cmd_io.fx_read)
    {
        c_error(x, "Load Effect reads fx/ on the host; not available here");
        return;
    }
    char file[FX_FILE_LEN];
    uint8_t *buf = 0;
    uint32_t len = 0;
    if (cmd_io.fx_read(slot, file, sizeof(file), &buf, &len) < 0)
    {
        sb_t sb;
        tmp_sb(x, &sb);
        sb_puts(&sb, "no fx/");
        if (slot < 10)
            sb_putc(&sb, '0');
        sb_putu(&sb, slot);
        sb_puts(&sb, "-*.lua");
        c_error(x, x->tmp);
        return;
    }
    sb_t sb;
    sb_init(&sb, x->info, sizeof(x->info));
    if (!x->exec)
    {
        sb_puts(&sb, "load fx/");
        sb_puts(&sb, file);
        if (e->fx[slot].src)
            fx_name_msg(x, ", replacing Effect ", slot, ""), sb_puts(&sb, x->tmp);
        kfree(buf);
        return;
    }
    char err[FX_ERR_LEN];
    int rc = engine_fx_define(e, slot, file, (const char *)buf, len, err, sizeof(err));
    kfree(buf);
    if (rc < 0)
    {
        c_error(x, err);
        return;
    }
    fx_name_msg(x, "Effect ", slot, " loaded from ");
    sb_puts(&sb, x->tmp);
    sb_puts(&sb, file);
}

/* ------------------------------------------------------------------ */
/* entry points                                                         */
/* ------------------------------------------------------------------ */

static void build_fixed(parser_t *p, cmd_result_t *r)
{
    sb_t sb;
    sb_init(&sb, r->fixed, CMD_MAX_LINE);
    uint32_t i = 0;
    for (uint32_t k = 0; k < p->n_edits; k++)
    {
        while (i < p->edits[k].start)
            sb_putc(&sb, p->s[i++]);
        sb_putu(&sb, p->edits[k].value);
        i = p->edits[k].end;
    }
    while (i < p->n)
        sb_putc(&sb, p->s[i++]);
    r->fixed_changed = p->n_edits > 0;
}

void cmd_eval(show_engine_t *e, const char *line, uint32_t flags, cmd_result_t *r)
{
    parser_t p;
    memset(&p, 0, sizeof(p));
    memset(&cmd, 0, sizeof(cmd));
    memset(seen, 0, sizeof(seen));
    r->status = CR_OK;
    r->err_pos = 0;
    r->msg[0] = 0;

    p.s = line;
    p.n = strlen(line);
    if (p.n >= CMD_MAX_LINE)
        p.n = CMD_MAX_LINE - 1;
    p.r = r;

    parse(&p);
    build_fixed(&p, r);
    if (p.fail)
        return;

    ctx_t x;
    x.e = e;
    x.r = r;
    x.exec = (flags & CMD_EXEC) != 0;
    x.confirmed = (flags & CMD_CONFIRMED) != 0;
    x.stop = 0;
    x.info[0] = 0;
    sb_init(&x.warn, x.warnbuf, sizeof(x.warnbuf));
    if (p.n_edits)
        c_warn(&x, "value clamped");

    switch (cmd.kind)
    {
    case K_SELECT:
    case K_ACTIONS:
        do_actions(&x);
        break;
    case K_RECORD:
    case K_UPDATE:
    case K_GOTO:
    case K_NEXT:
    case K_PREV:
    case K_MOVE:
    case K_DEL_CUE:
        do_cue_cmd(&x);
        break;
    case K_CLEARSEL:
        if (x.exec)
            e->sel_n = 0;
        break;
    case K_PATCH_CHAN:
        do_patch_chan(&x);
        break;
    case K_PATCH_TYPE:
        do_patch_type(&x);
        break;
    case K_DEL_CHAN:
        do_delete_chan(&x);
        break;
    case K_DEL_TYPE:
        do_delete_type(&x);
        break;
    case K_SAVE:
        do_save(&x);
        break;
    case K_LOAD:
        do_load(&x);
        break;
    case K_COPY_CUE:
        do_copy_cue(&x);
        break;
    case K_COPY_CHAN:
        do_copy_chan(&x);
        break;
    case K_EFFECT:
        do_effect(&x);
        break;
    case K_FX_LOAD:
        do_fx_load(&x);
        break;
    case K_BUMP:
        do_bump(&x);
        break;
    default:
        break;
    }

    if (x.stop)
        return;
    r->status = x.warn.len ? CR_WARN : CR_OK;
    sb_t sb;
    sb_init(&sb, r->msg, CMD_MSG_LEN);
    sb_puts(&sb, x.warn.len ? x.warnbuf : x.info);
    if (x.exec)
        e->version++;
}

void cmd_display(const char *line, char *out, uint32_t cap)
{
    sb_t sb;
    sb_init(&sb, out, cap);
    for (const char *s = line; *s; s++)
    {
        const char *w = tok_word(*s);
        if (w)
        {
            if (sb.len && out[sb.len - 1] != ' ')
                sb_putc(&sb, ' ');
            sb_puts(&sb, w);
            sb_putc(&sb, ' ');
        }
        else if (*s == ' ')
        {
            if (sb.len && out[sb.len - 1] != ' ')
                sb_putc(&sb, ' ');
        }
        else
            sb_putc(&sb, *s);
    }
}

int cmd_is_token(int key)
{
    if (key >= '0' && key <= '9')
        return 1;
    if (key == TOK_DOT || key == TOK_SEP)
        return 1;
    return key < 0x80 && key != TOK_NEXT && key != TOK_PREV && key != TOK_CLEARSEL && tok_word(key) != 0;
}

const char *cmd_status_name(cmd_status_t s)
{
    switch (s)
    {
    case CR_OK: return "ok";
    case CR_WARN: return "warn";
    case CR_CONFIRM: return "confirm";
    case CR_ERROR: return "error";
    case CR_SYNTAX: return "syntax";
    case CR_INCOMPLETE: return "incomplete";
    case CR_EMPTY: return "empty";
    }
    return "?";
}
