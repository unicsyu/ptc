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
        for (uint32_t k = 0; k < info->n_params; k++)
            if (given & (1u << k))
                x->params[k] = clamp_param(&info->param[k], params[k]);
        if (x->lvl_to != 1000)
            set_level(x, e->now_ms, 1000, fade_ms);
        return 0;
    }

    /* channels running this effect elsewhere leave that instance (split);
     * the new one inherits the first such instance's parameters */
    double base[FX_MAX_PARAMS];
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
            memcpy(base, e->fxi[i].params, sizeof(base));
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
    for (uint32_t k = 0; k < info->n_params; k++)
        x->params[k] = clamp_param(&info->param[k], (given & (1u << k)) ? params[k] : base[k]);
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

int engine_fx_define(show_engine_t *e, uint32_t slot, const char *file, const char *src, uint32_t len, char *err,
                     uint32_t errsz)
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
    if (fxvm_load(vm, slot, file, src, len, &info, err, errsz))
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
            x->params[k] = clamp_param(&info.param[k], x->params[k]);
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

void engine_fx_free(show_engine_t *e)
{
    while (e->n_fxi)
        inst_remove(e, e->n_fxi - 1);
    for (uint32_t s = 1; s <= MAX_FX; s++)
        if (e->fx[s].src)
            engine_fx_clear(e, s);
    if (e->vm)
        fxvm_close(e->vm);
    e->vm = 0;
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
                f->base[p] = engine_out(d, (prop_t)p) * unit_range(t, p) / 255.0;
                if (engine_has_prop(t, (prop_t)p))
                    f->has |= (uint8_t)(1u << p);
            }
        }
        if (!m)
            continue;

        char err[FX_ERR_LEN];
        double secs = (double)(now - x->start_ms) / 1000.0;
        if (fxvm_render(e->vm, x->slot, secs, x->fix, m, x->params, FX_BUDGET, err, sizeof(err)))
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
                d->fx_val[p] = to_dmx(r, unit_range(t, p));
                d->fx_mask |= bit;
            }
        }
    }
}
