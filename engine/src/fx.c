/*
 * fx.c: effect definitions and running effects (FX.md).
 *
 * The engine owns the scripts' text and the instances; lua/port/fxvm.c runs
 * them. Every FX_PERIOD_MS, engine_fx_tick() renders each instance in start
 * order and blends its values onto the device's output so far (Q4: effects
 * stack), into fx_val[] / fx_mask. engine_tick() then sends fx_val for the
 * properties in fx_mask and val for the rest. val[] itself (cues, fades,
 * manual values) is never touched, so stopping an effect reveals it again.
 */
#include "engine.h"
#include "mem.h"

static struct fxvm *vm_of(show_engine_t *e)
{
    if (!e->vm)
        e->vm = fxvm_new(FX_ARENA);
    return e->vm;
}

static void copy_str(char *d, uint32_t sz, const char *s)
{
    uint32_t i = 0;
    for (; s && s[i] && i + 1 < sz; i++)
        d[i] = s[i];
    d[i] = 0;
}

/* ------------------------------------------------------------------ */
/* instances                                                            */
/* ------------------------------------------------------------------ */

static void inst_free(fx_inst_t *x)
{
    if (x->chans)
        kfree(x->chans);
    if (x->fix)
        kfree(x->fix);
    memset(x, 0, sizeof(*x));
}

/* remove instance i, keeping the order of the rest */
static void inst_remove(show_engine_t *e, uint32_t i)
{
    inst_free(&e->fxi[i]);
    for (uint32_t k = i; k + 1 < e->n_fxi; k++)
        e->fxi[k] = e->fxi[k + 1];
    e->n_fxi--;
    memset(&e->fxi[e->n_fxi], 0, sizeof(fx_inst_t));
}

/* a new instance at position i (shifting the rest up); NULL if full or OOM */
static fx_inst_t *inst_insert(show_engine_t *e, uint32_t i, uint32_t n)
{
    if (e->n_fxi >= MAX_FX_INST)
        return 0;
    uint16_t *chans = (uint16_t *)kalloc(n * sizeof(uint16_t));
    fx_fix_t *fix = (fx_fix_t *)kalloc(n * sizeof(fx_fix_t));
    if (!chans || !fix)
    {
        if (chans)
            kfree(chans);
        if (fix)
            kfree(fix);
        return 0;
    }
    for (uint32_t k = e->n_fxi; k > i; k--)
        e->fxi[k] = e->fxi[k - 1];
    e->n_fxi++;
    fx_inst_t *x = &e->fxi[i];
    memset(x, 0, sizeof(*x));
    x->chans = chans;
    x->fix = fix;
    x->n = (uint16_t)n;
    return x;
}

/* level 0..1000 at now */
static uint32_t inst_level(const fx_inst_t *x, uint32_t now)
{
    if ((int32_t)(now - x->lvl_end_ms) >= 0 || x->lvl_end_ms == x->lvl_start_ms)
        return x->lvl_to;
    uint32_t total = x->lvl_end_ms - x->lvl_start_ms, done = now - x->lvl_start_ms;
    int32_t d = (int32_t)x->lvl_to - (int32_t)x->lvl_from;
    return (uint32_t)((int32_t)x->lvl_from + d * (int32_t)done / (int32_t)total);
}

static void set_level(fx_inst_t *x, uint32_t now, uint32_t to, uint32_t fade_ms)
{
    x->lvl_from = (uint16_t)inst_level(x, now);
    x->lvl_to = (uint16_t)to;
    x->lvl_start_ms = now;
    x->lvl_end_ms = now + fade_ms;
    if (!fade_ms)
        x->lvl_from = (uint16_t)to;
}

static int has_chan(const uint16_t *chans, uint32_t n, uint16_t c)
{
    for (uint32_t i = 0; i < n; i++)
        if (chans[i] == c)
            return 1;
    return 0;
}

static int same_chans(const uint16_t *a, const uint16_t *b, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static double clamp_param(const fx_param_t *p, double v)
{
    return v < p->min ? p->min : v > p->max ? p->max : v;
}

void engine_fx_params(const fx_inst_t *x, uint32_t now, double *out)
{
    int fading = x->p_end_ms != x->p_start_ms && (int32_t)(now - x->p_end_ms) < 0;
    double f = fading ? (double)(now - x->p_start_ms) / (double)(x->p_end_ms - x->p_start_ms) : 1.0;
    for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
        out[k] = fading ? x->p_from[k] + (x->params[k] - x->p_from[k]) * f : x->params[k];
}

/* move x's parameters to `to` over fade_ms, starting from where they are now */
static void fade_params(fx_inst_t *x, uint32_t now, const double *to, uint32_t fade_ms)
{
    double cur[FX_MAX_PARAMS];
    engine_fx_params(x, now, cur);
    memcpy(x->p_from, fade_ms ? cur : to, sizeof(cur));
    memcpy(x->params, to, sizeof(cur));
    x->p_start_ms = now;
    x->p_end_ms = now + fade_ms;
}

/* a new instance's parameters: no fade */
static void set_params(fx_inst_t *x, uint32_t now, const double *v)
{
    memcpy(x->params, v, sizeof(x->params));
    memcpy(x->p_from, v, sizeof(x->params));
    x->p_start_ms = x->p_end_ms = now;
}

/* Remove `chans` from instance i. If out_fade, the removed channels become a
 * new instance right after it, fading out. Returns how many were removed. */
static uint32_t inst_take(show_engine_t *e, uint32_t i, const uint16_t *chans, uint32_t n, int out_fade,
                          uint32_t fade_ms)
{
    fx_inst_t *x = &e->fxi[i];
    uint16_t keep[MAX_CHAN], gone[MAX_CHAN];
    uint32_t nk = 0, ng = 0;
    for (uint32_t k = 0; k < x->n; k++)
        if (has_chan(chans, n, x->chans[k]))
            gone[ng++] = x->chans[k];
        else
            keep[nk++] = x->chans[k];
    if (!ng || !nk)
        return ng; /* nothing, or everything: the caller handles the whole instance */
    if (out_fade)
    {
        fx_inst_t *y = inst_insert(e, i + 1, ng);
        x = &e->fxi[i]; /* the array moved */
        if (y)
        {
            y->slot = x->slot;
            memcpy(y->params, x->params, sizeof(y->params));
            memcpy(y->p_from, x->p_from, sizeof(y->p_from));
            y->p_start_ms = x->p_start_ms, y->p_end_ms = x->p_end_ms;
            y->start_ms = x->start_ms;
            y->lvl_from = x->lvl_from, y->lvl_to = x->lvl_to;
            y->lvl_start_ms = x->lvl_start_ms, y->lvl_end_ms = x->lvl_end_ms;
            memcpy(y->chans, gone, ng * sizeof(uint16_t));
            y->stopping = 1;
            set_level(y, e->now_ms, 0, fade_ms);
        }
    }
    memcpy(x->chans, keep, nk * sizeof(uint16_t));
    x->n = (uint16_t)nk;
    return ng;
}

int engine_fx_start(show_engine_t *e, uint32_t slot, const uint16_t *chans, uint32_t n, const double *params,
                    uint32_t given, uint32_t fade_ms)
{
    if (slot < 1 || slot > MAX_FX || !e->fx[slot].src || !e->fx[slot].ok || !n)
        return -1;
    const fx_info_t *info = &e->fx[slot].info;

    /* the same effect on exactly these channels: new parameters, same phase */
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        fx_inst_t *x = &e->fxi[i];
        if (x->slot != slot || x->stopping || x->n != n || !same_chans(x->chans, chans, n))
            continue;
        double to[FX_MAX_PARAMS];
        memcpy(to, x->params, sizeof(to));
        for (uint32_t k = 0; k < info->n_params; k++)
            if (given & (1u << k))
                to[k] = clamp_param(&info->param[k], params[k]);
        fade_params(x, e->now_ms, to, fade_ms); /* Time on a running effect fades its parameters */
        if (info->retrigger)
            x->start_ms = e->now_ms; /* a flash: fire again */
        if (x->lvl_to != 1000)
            set_level(x, e->now_ms, 1000, fade_ms);
        return 0;
    }

    /* channels running this effect elsewhere leave that instance (split);
     * the new one inherits the first such instance's parameters */
    double base[FX_MAX_PARAMS] = {0};
    int inherited = 0;
    for (uint32_t k = 0; k < info->n_params; k++)
        base[k] = info->param[k].def;
    for (uint32_t i = 0; i < e->n_fxi;)
    {
        fx_inst_t *x = &e->fxi[i];
        if (x->slot != slot || x->stopping)
        {
            i++;
            continue;
        }
        uint32_t before = x->n;
        uint32_t taken = inst_take(e, i, chans, n, 0, 0);
        if (taken && !inherited)
        {
            engine_fx_params(&e->fxi[i], e->now_ms, base);
            inherited = 1;
        }
        if (taken == before)
            inst_remove(e, i);
        else
            i++;
    }

    fx_inst_t *x = inst_insert(e, e->n_fxi, n);
    if (!x)
        return -1;
    x->slot = (uint8_t)slot;
    memcpy(x->chans, chans, n * sizeof(uint16_t));
    double v[FX_MAX_PARAMS] = {0};
    for (uint32_t k = 0; k < info->n_params; k++)
        v[k] = clamp_param(&info->param[k], (given & (1u << k)) ? params[k] : base[k]);
    set_params(x, e->now_ms, v);
    x->start_ms = e->now_ms;
    x->lvl_from = 0;
    set_level(x, e->now_ms, 1000, fade_ms);
    return 0;
}

void engine_fx_stop(show_engine_t *e, uint32_t slot, const uint16_t *chans, uint32_t n, uint32_t fade_ms)
{
    for (uint32_t i = 0; i < e->n_fxi;)
    {
        fx_inst_t *x = &e->fxi[i];
        if ((slot && x->slot != slot) || x->stopping)
        {
            i++;
            continue;
        }
        uint32_t before = x->n;
        uint32_t taken = inst_take(e, i, chans, n, fade_ms != 0, fade_ms);
        if (taken == before) /* all of it */
        {
            if (fade_ms)
            {
                x->stopping = 1;
                set_level(x, e->now_ms, 0, fade_ms);
                i++;
            }
            else
                inst_remove(e, i);
        }
        else
            i += taken && fade_ms ? 2 : 1; /* skip the fading-out part just inserted */
    }
}

/* ------------------------------------------------------------------ */
/* definitions                                                          */
/* ------------------------------------------------------------------ */

static int define(show_engine_t *e, uint32_t slot, const char *file, const char *src, uint32_t len, char *err,
                  uint32_t errsz, int keep_bad);

int engine_fx_define(show_engine_t *e, uint32_t slot, const char *file, const char *src, uint32_t len, char *err,
                     uint32_t errsz)
{
    return define(e, slot, file, src, len, err, errsz, 0);
}

int engine_fx_store(show_engine_t *e, uint32_t slot, const char *file, const char *src, uint32_t len)
{
    char err[FX_ERR_LEN];
    return define(e, slot, file, src, len, err, sizeof(err), 1);
}

fx_inst_t *engine_fx_append(show_engine_t *e, uint32_t slot, uint32_t n)
{
    if (slot < 1 || slot > MAX_FX || !n || n > MAX_CHAN)
        return 0;
    fx_inst_t *x = inst_insert(e, e->n_fxi, n);
    if (x)
        x->slot = (uint8_t)slot;
    return x;
}

static int define(show_engine_t *e, uint32_t slot, const char *file, const char *src, uint32_t len, char *err,
                  uint32_t errsz, int keep_bad)
{
    if (slot < 1 || slot > MAX_FX)
    {
        copy_str(err, errsz, "effect slot must be 1-32");
        return -1;
    }
    if (len > FX_SRC_MAX)
    {
        copy_str(err, errsz, "script too long (over 4096 bytes)");
        return -1;
    }
    struct fxvm *vm = vm_of(e);
    if (!vm)
    {
        copy_str(err, errsz, "no memory for the Lua state");
        return -1;
    }
    fx_info_t info;
    int bad = fxvm_load(vm, slot, file, src, len, &info, err, errsz) != 0;
    if (bad && !keep_bad)
        return -1;
    char *copy = (char *)kalloc(len + 1);
    if (!copy)
    {
        copy_str(err, errsz, "no memory for the script");
        return -1;
    }
    memcpy(copy, src, len);
    copy[len] = 0;

    fx_def_t *d = &e->fx[slot];
    if (d->src)
        kfree(d->src);
    d->src = copy;
    d->len = len;
    copy_str(d->file, sizeof(d->file), file);
    if (bad)
    {
        /* kept so it is saved and can be fixed; nothing runs it */
        d->ok = 0;
        memset(&d->info, 0, sizeof(d->info));
        if (e->vm)
            fxvm_unload(e->vm, slot);
        return -1;
    }
    d->ok = 1;
    d->info = info;

    /* running instances pick up the new script; clamp to the new params */
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        fx_inst_t *x = &e->fxi[i];
        if (x->slot != slot)
            continue;
        x->failed = 0;
        for (uint32_t k = 0; k < info.n_params; k++)
        {
            x->params[k] = clamp_param(&info.param[k], x->params[k]);
            x->p_from[k] = clamp_param(&info.param[k], x->p_from[k]);
        }
    }
    return 0;
}

void engine_fx_clear(show_engine_t *e, uint32_t slot)
{
    if (slot < 1 || slot > MAX_FX)
        return;
    for (uint32_t i = 0; i < e->n_fxi;)
        if (e->fxi[i].slot == slot)
            inst_remove(e, i);
        else
            i++;
    fx_def_t *d = &e->fx[slot];
    if (d->src)
        kfree(d->src);
    memset(d, 0, sizeof(*d));
    if (e->vm)
        fxvm_unload(e->vm, slot);
}

void engine_fx_clear_all(show_engine_t *e)
{
    while (e->n_fxi) /* every instance, fading out or not */
        inst_remove(e, e->n_fxi - 1);
    for (uint32_t s = 1; s <= MAX_FX; s++)
        if (e->fx[s].src)
            engine_fx_clear(e, s);
}

void engine_fx_free(show_engine_t *e)
{
    engine_fx_clear_all(e);
    if (e->vm)
        fxvm_close(e->vm);
    e->vm = 0;
}

/* ------------------------------------------------------------------ */
/* cues (FX.md §6)                                                      */
/* ------------------------------------------------------------------ */

void engine_cue_fx_free(cue_t *c)
{
    for (uint32_t i = 0; i < c->n_fx; i++)
        if (c->fx[i].chans)
            kfree(c->fx[i].chans);
    if (c->fx)
        kfree(c->fx);
    c->fx = 0;
    c->n_fx = 0;
}

static cue_fx_t *fx_list_alloc(uint32_t n)
{
    if (!n)
        return 0;
    cue_fx_t *l = (cue_fx_t *)kalloc(n * sizeof(cue_fx_t));
    if (l)
        memset(l, 0, n * sizeof(cue_fx_t));
    return l;
}

static void fx_list_free(cue_fx_t *l, uint32_t n)
{
    for (uint32_t i = 0; l && i < n; i++)
        if (l[i].chans)
            kfree(l[i].chans);
    if (l)
        kfree(l);
}

/* copy n records' channel lists; -1 on OOM (l is then freed) */
static int fx_list_fill(cue_fx_t *l, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
    {
        const uint16_t *src = l[i].chans;
        l[i].chans = (uint16_t *)kalloc(l[i].n * sizeof(uint16_t));
        if (!l[i].chans)
        {
            fx_list_free(l, i);
            return -1;
        }
        memcpy(l[i].chans, src, l[i].n * sizeof(uint16_t));
    }
    return 0;
}

int engine_fx_snapshot(show_engine_t *e, cue_t *c)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < e->n_fxi; i++)
        if (!e->fxi[i].stopping && e->fx[e->fxi[i].slot].src)
            n++;
    cue_fx_t *l = fx_list_alloc(n);
    if (n && !l)
        return -1;
    uint32_t k = 0;
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        const fx_inst_t *x = &e->fxi[i];
        if (x->stopping || !e->fx[x->slot].src)
            continue;
        l[k].slot = x->slot;
        l[k].n = x->n;
        l[k].chans = x->chans; /* copied below */
        memcpy(l[k].params, x->params, sizeof(l[k].params)); /* the targets, not mid-fade */
        k++;
    }
    if (n && fx_list_fill(l, n) < 0)
        return -1;
    engine_cue_fx_free(c);
    c->fx = l;
    c->n_fx = n;
    return 0;
}

int engine_cue_fx_copy(cue_t *dst, const cue_t *src)
{
    cue_fx_t *l = fx_list_alloc(src->n_fx);
    if (src->n_fx && !l)
        return -1;
    if (src->n_fx)
        memcpy(l, src->fx, src->n_fx * sizeof(cue_fx_t));
    if (src->n_fx && fx_list_fill(l, src->n_fx) < 0)
        return -1;
    engine_cue_fx_free(dst);
    dst->fx = l;
    dst->n_fx = src->n_fx;
    return 0;
}

void engine_fx_goto(show_engine_t *e, const cue_t *c, uint32_t time_ms)
{
    uint32_t now = e->now_ms, before = e->n_fxi;
    uint8_t keep[MAX_FX_INST] = {0};
    uint8_t is_new[256] = {0}; /* per cue record: not running yet */
    int16_t inst_of[256];      /* per cue record: its running instance */
    for (uint32_t r = 0; r < 256; r++)
        inst_of[r] = -1;

    /* effects the cue has that already run on exactly these channels:
     * keep running (phase kept), parameters fade to the cue's */
    for (uint32_t r = 0; r < c->n_fx && r < 256; r++)
    {
        const cue_fx_t *f = &c->fx[r];
        if (f->slot < 1 || f->slot > MAX_FX || !e->fx[f->slot].ok)
            continue; /* definition gone: skipped */
        is_new[r] = 1;
        for (uint32_t i = 0; i < before; i++)
        {
            fx_inst_t *x = &e->fxi[i];
            if (keep[i] || x->stopping || x->slot != f->slot || x->n != f->n || !same_chans(x->chans, f->chans, f->n))
                continue;
            keep[i] = 1;
            is_new[r] = 0;
            inst_of[r] = (int16_t)i;
            fade_params(x, now, f->params, time_ms);
            if (e->fx[f->slot].info.retrigger)
                x->start_ms = now; /* every Go fires it again */
            x->failed = 0;
            if (x->lvl_to != 1000)
                set_level(x, now, 1000, time_ms);
            break;
        }
    }
    /* running effects the cue doesn't have fade out */
    for (uint32_t i = 0; i < before; i++)
    {
        fx_inst_t *x = &e->fxi[i];
        if (keep[i] || x->stopping)
            continue;
        x->stopping = 1;
        set_level(x, now, 0, time_ms);
    }
    /* the cue's other effects start, fading in */
    for (uint32_t r = 0; r < c->n_fx && r < 256; r++)
    {
        const cue_fx_t *f = &c->fx[r];
        if (!is_new[r] || !f->n)
            continue;
        fx_inst_t *x = inst_insert(e, e->n_fxi, f->n);
        if (!x)
            break;
        x->slot = f->slot;
        memcpy(x->chans, f->chans, f->n * sizeof(uint16_t));
        double v[FX_MAX_PARAMS];
        const fx_info_t *info = &e->fx[f->slot].info;
        for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
            v[k] = k < info->n_params ? clamp_param(&info->param[k], f->params[k]) : 0;
        set_params(x, now, v);
        x->start_ms = now;
        x->lvl_from = 0;
        set_level(x, now, 1000, time_ms);
        inst_of[r] = (int16_t)(e->n_fxi - 1);
    }

    /* the cue's stacking order: effects fading out underneath, then the cue's
     * in the order it recorded them, kept ones included (a layer recorded
     * after a look stays on top of it whatever ran before) */
    static fx_inst_t order[MAX_FX_INST];
    uint8_t used[MAX_FX_INST] = {0};
    uint32_t k = 0;
    for (uint32_t i = 0; i < e->n_fxi; i++)
        if (e->fxi[i].stopping)
        {
            order[k++] = e->fxi[i];
            used[i] = 1;
        }
    for (uint32_t r = 0; r < c->n_fx && r < 256; r++)
        if (inst_of[r] >= 0 && !used[inst_of[r]])
        {
            order[k++] = e->fxi[inst_of[r]];
            used[inst_of[r]] = 1;
        }
    for (uint32_t i = 0; i < e->n_fxi; i++)
        if (!used[i])
            order[k++] = e->fxi[i];
    memcpy(e->fxi, order, k * sizeof(fx_inst_t));
    e->fx_manual = 0;
}

uint32_t engine_fx_bump(show_engine_t *e, const cue_t *c, uint32_t *added)
{
    uint32_t now = e->now_ms, fired = 0, n_new = 0;
    for (uint32_t r = 0; r < c->n_fx; r++)
    {
        const cue_fx_t *f = &c->fx[r];
        if (f->slot < 1 || f->slot > MAX_FX || !e->fx[f->slot].ok || !f->n)
            continue;
        const fx_info_t *info = &e->fx[f->slot].info;
        double v[FX_MAX_PARAMS];
        for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
            v[k] = k < info->n_params ? clamp_param(&info->param[k], f->params[k]) : 0;
        fx_inst_t *x = 0;
        for (uint32_t i = 0; i < e->n_fxi && !x; i++)
        {
            fx_inst_t *y = &e->fxi[i];
            if (!y->stopping && y->slot == f->slot && y->n == f->n && same_chans(y->chans, f->chans, f->n))
                x = y;
        }
        if (!x)
        {
            x = inst_insert(e, e->n_fxi, f->n);
            if (!x)
                break;
            x->slot = f->slot;
            memcpy(x->chans, f->chans, f->n * sizeof(uint16_t));
            n_new++;
        }
        set_params(x, now, v);
        x->start_ms = now;
        x->failed = 0;
        x->lvl_from = x->lvl_to = 1000;
        x->lvl_start_ms = x->lvl_end_ms = now;
        fired++;
    }
    if (added)
        *added = n_new;
    return fired;
}

/* ------------------------------------------------------------------ */
/* tick                                                                 */
/* ------------------------------------------------------------------ */

uint8_t engine_out(const device_t *d, prop_t p)
{
    return (d->fx_mask & (1u << p)) ? d->fx_val[p] : d->val[p];
}

/* full scale of a property in command-line units */
static double unit_range(const fixture_type_t *t, uint32_t p)
{
    if (p == P_PAN)
        return t->pan_range;
    if (p == P_TILT)
        return t->tilt_range;
    return 100.0;
}

static uint8_t to_dmx(double u, double range)
{
    double v = u * 255.0 / range;
    if (!(v > 0)) /* also NaN */
        return 0;
    if (v >= 255)
        return 255;
    return (uint8_t)(v + 0.5);
}

static void fx_message(show_engine_t *e, const fx_inst_t *x, const char *err)
{
    const fx_def_t *d = &e->fx[x->slot];
    char buf[FX_ERR_LEN];
    uint32_t o = 0;
    const char *parts[] = {"Effect ", "", " (", d->info.name, ") stopped: ", err};
    char num[4] = {0};
    num[0] = (char)('0' + x->slot / 10), num[1] = (char)('0' + x->slot % 10);
    parts[1] = x->slot < 10 ? num + 1 : num;
    for (int k = 0; k < 6; k++)
        for (const char *s = parts[k]; *s && o + 1 < sizeof(buf); s++)
            buf[o++] = *s;
    buf[o] = 0;
    copy_str(e->fx_msg, sizeof(e->fx_msg), buf);
    e->fx_msg_seq++;
}

/* The output so far, in units, of each property an effect has written this
 * tick: stacked effects read it unrounded, and only DMX gets rounded. Valid
 * where fx_mask is set, during one tick (so one static serves every engine). */
static double fx_acc[MAX_CHAN + 1][PROP_COUNT];

void engine_fx_tick(show_engine_t *e)
{
    uint32_t now = e->now_ms;
    if (e->fx_ran && (int32_t)(now - e->fx_last_ms) < FX_PERIOD_MS)
        return;
    e->fx_ran = 1;
    e->fx_last_ms = now;

    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        if (e->chan[c])
            e->chan[c]->fx_mask = 0;
    if (e->vm)
        fxvm_set_clock(e->vm, engine_beat(e, now), (double)e->bpm_milli / 1000.0);

    for (uint32_t i = 0; i < e->n_fxi;)
    {
        fx_inst_t *x = &e->fxi[i];
        uint32_t level = inst_level(x, now);
        if (x->stopping && level == 0 && (int32_t)(now - x->lvl_end_ms) >= 0)
        {
            inst_remove(e, i);
            continue;
        }
        i++;
        const fx_def_t *def = &e->fx[x->slot];
        if (x->failed || !def->ok || !e->vm || !level)
            continue;

        /* the channels as render sees them: base = output so far */
        uint32_t m = 0;
        for (uint32_t k = 0; k < x->n; k++)
        {
            device_t *d = e->chan[x->chans[k]];
            const fixture_type_t *t = d ? engine_dev_type(e, d) : 0;
            if (!t)
                continue;
            fx_fix_t *f = &x->fix[m++];
            f->chan = x->chans[k];
            f->has = 0;
            for (uint32_t p = 0; p < PROP_COUNT; p++)
            {
                f->base[p] = (d->fx_mask & (1u << p)) ? fx_acc[f->chan][p] : d->val[p] * unit_range(t, p) / 255.0;
                if (engine_has_prop(t, (prop_t)p))
                    f->has |= (uint8_t)(1u << p);
            }
        }
        if (!m)
            continue;

        char err[FX_ERR_LEN];
        double secs = (double)(now - x->start_ms) / 1000.0, pv[FX_MAX_PARAMS];
        engine_fx_params(x, now, pv);
        if (fxvm_render(e->vm, x->slot, secs, x->fix, m, pv, FX_BUDGET, err, sizeof(err)))
        {
            x->failed = 1;
            fx_message(e, x, err);
            continue;
        }

        double lv = level / 1000.0;
        for (uint32_t k = 0; k < m; k++)
        {
            fx_fix_t *f = &x->fix[k];
            device_t *d = e->chan[f->chan];
            const fixture_type_t *t = engine_dev_type(e, d);
            for (uint32_t p = 0; p < PROP_COUNT; p++)
            {
                uint8_t bit = (uint8_t)(1u << p);
                if (!(f->outmask & bit) || !(f->has & bit))
                    continue;
                double b = f->base[p], v = f->out[p], r;
                switch (def->info.mode[p])
                {
                case FXB_ADD: r = b + v; break;
                case FXB_REPLACE: r = v; break;
                case FXB_SCALE: r = b * v / 100.0; break;
                default: continue;
                }
                r = b + (r - b) * lv;
                double range = unit_range(t, p);
                r = r < 0 ? 0 : r > range ? range : r == r ? r : 0; /* clamp, NaN -> 0 */
                fx_acc[f->chan][p] = r;
                d->fx_val[p] = to_dmx(r, range);
                d->fx_mask |= bit;
            }
        }
    }
}

/* ---- manual crossfade (engine_xfade) ---- */

static int xf_span(uint32_t s, uint32_t e, uint32_t start)
{
    return s == start && e == start + XF_SPAN_MS;
}

void engine_fx_xf_anchor(show_engine_t *e, uint32_t from, uint32_t to)
{
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        fx_inst_t *x = &e->fxi[i];
        if (xf_span(x->lvl_start_ms, x->lvl_end_ms, from))
            x->lvl_start_ms = to, x->lvl_end_ms = to + XF_SPAN_MS;
        if (xf_span(x->p_start_ms, x->p_end_ms, from))
            x->p_start_ms = to, x->p_end_ms = to + XF_SPAN_MS;
    }
}

void engine_fx_xf_freeze(show_engine_t *e, uint32_t start)
{
    uint32_t now = e->now_ms;
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        fx_inst_t *x = &e->fxi[i];
        if (xf_span(x->lvl_start_ms, x->lvl_end_ms, start))
        {
            /* fading out: gone; fading in: stays where it is */
            uint32_t l = x->stopping ? 0 : inst_level(x, now);
            x->lvl_from = x->lvl_to = (uint16_t)l;
            x->lvl_start_ms = x->lvl_end_ms = now;
        }
        if (xf_span(x->p_start_ms, x->p_end_ms, start))
        {
            double cur[FX_MAX_PARAMS];
            engine_fx_params(x, now, cur);
            set_params(x, now, cur);
        }
    }
}
