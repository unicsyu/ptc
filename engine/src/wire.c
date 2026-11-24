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
    }
    return w.err ? -1 : (int)w.len;
}

static int fail(show_engine_t *e)
{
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
    }
    if (r.err || r.pos != len)
        return fail(e);
    return 0;
}
