#include "wire.h"
#include "mem.h"

void w_u8(wbuf_t *w, uint8_t v)
{
    if (w->buf)
    {
        if (w->len + 1 > w->cap)
        {
            w->err = 1;
            return;
        }
        w->buf[w->len] = v;
    }
    w->len++;
}

void w_u16(wbuf_t *w, uint16_t v)
{
    w_u8(w, v & 0xff);
    w_u8(w, v >> 8);
}

void w_u32(wbuf_t *w, uint32_t v)
{
    w_u16(w, v & 0xffff);
    w_u16(w, v >> 16);
}

void w_bytes(wbuf_t *w, const void *p, uint32_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    for (uint32_t i = 0; i < n; i++)
        w_u8(w, b[i]);
}

uint8_t r_u8(rbuf_t *r)
{
    if (r->pos + 1 > r->len)
    {
        r->err = 1;
        return 0;
    }
    return r->buf[r->pos++];
}

uint16_t r_u16(rbuf_t *r)
{
    uint16_t lo = r_u8(r);
    return lo | ((uint16_t)r_u8(r) << 8);
}

uint32_t r_u32(rbuf_t *r)
{
    uint32_t lo = r_u16(r);
    return lo | ((uint32_t)r_u16(r) << 16);
}

void r_bytes(rbuf_t *r, void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0; i < n; i++)
        b[i] = r_u8(r);
}

/* doubles travel as their IEEE-754 bits, so both sides get the same value */
static void w_f64(wbuf_t *w, double v)
{
    uint32_t u[2];
    memcpy(u, &v, 8);
    w_u32(w, u[0]);
    w_u32(w, u[1]);
}

static double r_f64(rbuf_t *r)
{
    uint32_t u[2];
    u[0] = r_u32(r);
    u[1] = r_u32(r);
    double v;
    memcpy(&v, u, 8);
    return v;
}

static uint32_t elapsed(uint32_t now, uint32_t t) { return (int32_t)(now - t) > 0 ? now - t : 0; }
static uint32_t remaining(uint32_t now, uint32_t t) { return (int32_t)(t - now) > 0 ? t - now : 0; }

int engine_serialize(const show_engine_t *e, uint8_t *buf, uint32_t cap)
{
    wbuf_t w = {buf, cap, 0, 0};

    w_bytes(&w, "PTCS", 4);
    w_u16(&w, WIRE_FORMAT);
    w_u32(&w, e->version);
    w_u32(&w, e->current_cue);

    uint16_t n = 0;
    for (uint32_t t = 1; t <= MAX_TYPE; t++)
        n += e->types[t].defined ? 1 : 0;
    w_u16(&w, n);
    for (uint32_t t = 1; t <= MAX_TYPE; t++)
    {
        const fixture_type_t *ft = &e->types[t];
        if (!ft->defined)
            continue;
        w_u16(&w, t);
        w_u8(&w, ft->n_defaults);
        w_u16(&w, ft->chan_count);
        for (uint32_t p = 0; p < PROP_COUNT; p++)
            w_u16(&w, ft->offset[p]);
        w_u16(&w, ft->pan_range);
        w_u16(&w, ft->tilt_range);
        for (uint32_t i = 0; i < ft->n_defaults; i++)
        {
            w_u16(&w, ft->defaults[i].offset);
            w_u8(&w, ft->defaults[i].value);
        }
        w_u16(&w, ft->wheel_offset);
        w_u8(&w, ft->n_wheel);
        for (uint32_t i = 0; i < ft->n_wheel; i++)
        {
            w_u8(&w, ft->wheel[i].dmx);
            w_u8(&w, ft->wheel[i].r);
            w_u8(&w, ft->wheel[i].g);
            w_u8(&w, ft->wheel[i].b);
        }
    }

    n = 0;
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        n += e->chan[c] ? 1 : 0;
    w_u16(&w, n);
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
    {
        const device_t *d = e->chan[c];
        if (!d)
            continue;
        w_u16(&w, c);
        w_u16(&w, d->type);
        w_u16(&w, d->address);
        w_bytes(&w, d->val, PROP_COUNT);
        w_u8(&w, d->manual);
        w_u8(&w, d->fading);
        /* running fades, relative to the sender's clock (format 2) */
        for (uint32_t p = 0; p < PROP_COUNT; p++)
        {
            if (!(d->fading & (1u << p)))
                continue;
            const fade_t *f = &d->fade[p];
            int32_t left = (int32_t)(f->end_ms - e->now_ms);
            w_u8(&w, f->start);
            w_u8(&w, f->target);
            w_u32(&w, e->now_ms - f->start_ms);
            w_u32(&w, left > 0 ? (uint32_t)left : 0);
        }
    }

    w_u16(&w, e->sel_n);
    for (uint32_t i = 0; i < e->sel_n; i++)
        w_u16(&w, e->sel[i]);

    uint32_t nc = 0;
    for (struct list_head *pos = e->cues.next; pos != &e->cues; pos = pos->next)
        nc++;
    w_u32(&w, nc);
    for (struct list_head *pos = e->cues.next; pos != &e->cues; pos = pos->next)
    {
        const cue_t *c = container_of(pos, cue_t, list);
        w_u32(&w, c->number);
        w_u32(&w, c->time_ms);
        w_u32(&w, c->n_vals);
        for (uint32_t i = 0; i < c->n_vals; i++)
        {
            w_u16(&w, c->vals[i].chan);
            w_u8(&w, c->vals[i].prop);
            w_u8(&w, c->vals[i].value);
        }
        /* format 4: the cue's effects */
        w_u16(&w, (uint16_t)c->n_fx);
        for (uint32_t i = 0; i < c->n_fx; i++)
        {
            const cue_fx_t *f = &c->fx[i];
            w_u8(&w, f->slot);
            w_u16(&w, f->n);
            for (uint32_t k = 0; k < f->n; k++)
                w_u16(&w, f->chans[k]);
            for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
                w_f64(&w, f->params[k]);
        }
    }

    /* format 4: effect definitions and running effects */
    w_u8(&w, e->fx_manual);
    uint8_t nd = 0;
    for (uint32_t s = 1; s <= MAX_FX; s++)
        nd += e->fx[s].src ? 1 : 0;
    w_u8(&w, nd);
    for (uint32_t s = 1; s <= MAX_FX; s++)
    {
        const fx_def_t *d = &e->fx[s];
        if (!d->src)
            continue;
        uint32_t fl = strlen(d->file);
        w_u8(&w, (uint8_t)s);
        w_u8(&w, (uint8_t)fl);
        w_bytes(&w, d->file, fl);
        w_u16(&w, (uint16_t)d->len);
        w_bytes(&w, d->src, d->len);
    }
    w_u16(&w, (uint16_t)e->n_fxi);
    for (uint32_t i = 0; i < e->n_fxi; i++)
    {
        const fx_inst_t *x = &e->fxi[i];
        uint32_t now = e->now_ms;
        w_u8(&w, x->slot);
        w_u8(&w, (uint8_t)(x->stopping | (x->failed << 1)));
        w_u16(&w, x->n);
        for (uint32_t k = 0; k < x->n; k++)
            w_u16(&w, x->chans[k]);
        for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
            w_f64(&w, x->params[k]);
        for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
            w_f64(&w, x->p_from[k]);
        w_u32(&w, elapsed(now, x->p_start_ms));
        w_u32(&w, remaining(now, x->p_end_ms));
        w_u32(&w, elapsed(now, x->start_ms));
        w_u16(&w, x->lvl_from);
        w_u16(&w, x->lvl_to);
        w_u32(&w, elapsed(now, x->lvl_start_ms));
        w_u32(&w, remaining(now, x->lvl_end_ms));
    }
    uint32_t ml = strlen(e->fx_msg);
    w_u8(&w, (uint8_t)ml);
    w_bytes(&w, e->fx_msg, ml);

    /* format 5: blackout and the manual crossfade */
    w_u8(&w, e->blackout);
    w_u8(&w, e->xf_active);
    w_u8(&w, e->xf_dir);
    w_u16(&w, e->xf_pos);
    w_u32(&w, elapsed(e->now_ms, e->xf_start));
    w_u32(&w, e->xf_from_cue);
    /* format 6: the tempo, and where its beat 0 was */
    w_u32(&w, e->bpm_milli);
    w_u32(&w, (uint32_t)(e->now_ms - e->beat_origin));
    return w.err ? -1 : (int)w.len;
}

static int fail(show_engine_t *e)
{
    engine_fx_free(e); /* scripts and the Lua state: nothing half-loaded stays */
    engine_reset(e);
    return -1;
}

int engine_deserialize(show_engine_t *e, const uint8_t *buf, uint32_t len)
{
    rbuf_t r = {buf, len, 0, 0};
    char magic[4];

    uint32_t now = e->now_ms; /* fades are rebuilt against the receiver's clock */
    engine_reset(e);
    e->now_ms = now;
    r_bytes(&r, magic, 4);
    if (r.err || magic[0] != 'P' || magic[1] != 'T' || magic[2] != 'C' || magic[3] != 'S')
        return fail(e);
    uint32_t format = r_u16(&r);
    if (format < 2 || format > WIRE_FORMAT) /* 2: before color wheels; read as "no wheel" */
        return fail(e);
    e->version = r_u32(&r);
    e->current_cue = r_u32(&r);

    uint32_t n = r_u16(&r);
    for (uint32_t i = 0; i < n && !r.err; i++)
    {
        uint32_t t = r_u16(&r);
        if (t == 0 || t > MAX_TYPE)
            return fail(e);
        fixture_type_t *ft = &e->types[t];
        ft->defined = 1;
        ft->n_defaults = r_u8(&r);
        if (ft->n_defaults > MAX_DEFAULTS)
            return fail(e);
        ft->chan_count = r_u16(&r);
        for (uint32_t p = 0; p < PROP_COUNT; p++)
            ft->offset[p] = r_u16(&r);
        ft->pan_range = r_u16(&r);
        ft->tilt_range = r_u16(&r);
        for (uint32_t k = 0; k < ft->n_defaults; k++)
        {
            ft->defaults[k].offset = r_u16(&r);
            ft->defaults[k].value = r_u8(&r);
        }
        if (format < 3)
            continue;
        ft->wheel_offset = r_u16(&r);
        ft->n_wheel = r_u8(&r);
        if (ft->n_wheel > MAX_WHEEL)
            return fail(e);
        for (uint32_t k = 0; k < ft->n_wheel; k++)
        {
            ft->wheel[k].dmx = r_u8(&r);
            ft->wheel[k].r = r_u8(&r);
            ft->wheel[k].g = r_u8(&r);
            ft->wheel[k].b = r_u8(&r);
        }
    }

    n = r_u16(&r);
    for (uint32_t i = 0; i < n && !r.err; i++)
    {
        uint32_t c = r_u16(&r);
        uint32_t type = r_u16(&r);
        uint32_t addr = r_u16(&r);
        if (c == 0 || c > MAX_CHAN || e->chan[c])
            return fail(e);
        if (engine_patch(e, c, type, addr) < 0)
            return fail(e);
        device_t *d = e->chan[c];
        r_bytes(&r, d->val, PROP_COUNT);
        d->manual = r_u8(&r);
        d->fading = r_u8(&r);
        for (uint32_t p = 0; p < PROP_COUNT; p++)
        {
            fade_t *f = &d->fade[p];
            if (d->fading & (1u << p))
            {
                f->start = r_u8(&r);
                f->target = r_u8(&r);
                uint32_t elapsed = r_u32(&r), left = r_u32(&r);
                f->start_ms = now - elapsed;
                f->end_ms = now + left;
            }
            else
            {
                f->start = f->target = d->val[p];
                f->start_ms = f->end_ms = now;
            }
        }
    }

    n = r_u16(&r);
    if (n > MAX_CHAN)
        return fail(e);
    e->sel_n = n;
    for (uint32_t i = 0; i < n; i++)
        e->sel[i] = r_u16(&r);

    uint32_t nc = r_u32(&r);
    for (uint32_t i = 0; i < nc && !r.err; i++)
    {
        uint32_t number = r_u32(&r);
        uint32_t time_ms = r_u32(&r);
        uint32_t nv = r_u32(&r);
        if (nv > (len - r.pos) / 4) // each value is 4 bytes; guards the allocation
            return fail(e);
        cue_t *c = (cue_t *)kalloc(sizeof(cue_t));
        if (!c)
            return fail(e);
        memset(c, 0, sizeof(*c));
        c->number = number;
        c->time_ms = time_ms;
        /* file order is sorted; appending keeps it sorted. Linked before the
         * values are read so fail() frees it. */
        list_add_tail(&c->list, &e->cues);
        if (nv)
        {
            c->vals = (cue_val_t *)kalloc(nv * sizeof(cue_val_t));
            if (!c->vals)
                return fail(e);
            c->n_vals = nv;
        }
        for (uint32_t k = 0; k < nv; k++)
        {
            c->vals[k].chan = r_u16(&r);
            c->vals[k].prop = r_u8(&r);
            c->vals[k].value = r_u8(&r);
        }
        if (format < 4)
            continue;
        uint32_t nf = r_u16(&r);
        if (nf > (len - r.pos) / 3)
            return fail(e);
        if (nf)
        {
            c->fx = (cue_fx_t *)kalloc(nf * sizeof(cue_fx_t));
            if (!c->fx)
                return fail(e);
            memset(c->fx, 0, nf * sizeof(cue_fx_t));
            c->n_fx = nf;
        }
        for (uint32_t k = 0; k < nf && !r.err; k++)
        {
            cue_fx_t *f = &c->fx[k];
            f->slot = r_u8(&r);
            f->n = r_u16(&r);
            if (f->slot < 1 || f->slot > MAX_FX || f->n == 0 || f->n > MAX_CHAN || f->n > (len - r.pos) / 2)
                return fail(e);
            f->chans = (uint16_t *)kalloc(f->n * sizeof(uint16_t));
            if (!f->chans)
                return fail(e);
            for (uint32_t j = 0; j < f->n; j++)
                f->chans[j] = r_u16(&r);
            for (uint32_t j = 0; j < FX_MAX_PARAMS; j++)
                f->params[j] = r_f64(&r);
        }
    }

    if (format >= 4)
    {
        e->fx_manual = r_u8(&r);
        uint32_t nd = r_u8(&r);
        for (uint32_t i = 0; i < nd && !r.err; i++)
        {
            uint32_t s = r_u8(&r), fl = r_u8(&r);
            char file[FX_FILE_LEN];
            if (s < 1 || s > MAX_FX || fl >= sizeof(file) || e->fx[s].src)
                return fail(e);
            r_bytes(&r, file, fl);
            file[fl] = 0;
            uint32_t sl = r_u16(&r);
            if (r.err || sl > FX_SRC_MAX || sl > len - r.pos)
                return fail(e);
            /* a script that doesn't compile here is kept (ok = 0), not an error */
            engine_fx_store(e, s, file, (const char *)buf + r.pos, sl);
            if (!e->fx[s].src)
                return fail(e); /* out of memory */
            r.pos += sl;
        }
        uint32_t ni = r_u16(&r);
        if (ni > MAX_FX_INST)
            return fail(e);
        for (uint32_t i = 0; i < ni && !r.err; i++)
        {
            uint32_t slot = r_u8(&r), flags = r_u8(&r), cn = r_u16(&r);
            if (cn > (len - r.pos) / 2)
                return fail(e);
            fx_inst_t *x = engine_fx_append(e, slot, cn);
            if (!x)
                return fail(e);
            x->stopping = flags & 1;
            x->failed = (flags >> 1) & 1;
            for (uint32_t k = 0; k < cn; k++)
                x->chans[k] = r_u16(&r);
            for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
                x->params[k] = r_f64(&r);
            for (uint32_t k = 0; k < FX_MAX_PARAMS; k++)
                x->p_from[k] = r_f64(&r);
            x->p_start_ms = now - r_u32(&r);
            x->p_end_ms = now + r_u32(&r);
            x->start_ms = now - r_u32(&r);
            x->lvl_from = r_u16(&r);
            x->lvl_to = r_u16(&r);
            x->lvl_start_ms = now - r_u32(&r);
            x->lvl_end_ms = now + r_u32(&r);
            if (x->lvl_from > 1000 || x->lvl_to > 1000)
                return fail(e);
        }
        uint32_t ml = r_u8(&r);
        if (ml >= sizeof(e->fx_msg))
            return fail(e);
        r_bytes(&r, e->fx_msg, ml);
        e->fx_msg[ml] = 0;
    }
    if (format >= 5)
    {
        e->blackout = r_u8(&r) ? 1 : 0;
        e->xf_active = r_u8(&r) ? 1 : 0;
        e->xf_dir = r_u8(&r) ? 1 : 0;
        e->xf_pos = r_u16(&r);
        e->xf_start = now - r_u32(&r);
        e->xf_from_cue = r_u32(&r);
        if (e->xf_pos > 1000)
            return fail(e);
    }
    if (format >= 6)
    {
        uint32_t bpm = r_u32(&r);
        if (bpm < BPM_MIN_MILLI || bpm > BPM_MAX_MILLI)
            return fail(e);
        e->bpm_milli = bpm;
        e->beat_origin = now - r_u32(&r);
    }
    if (r.err || r.pos != len)
        return fail(e);
    return 0;
}
