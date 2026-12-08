/*
 * fxvm.c: definitions, render calls and helpers for effects (see fxvm.h,
 * FX.md).
 *
 * Registry layout (all refs in struct fxvm):
 *   defs  : slot -> environment table of that definition (render lives here)
 *   ptabs : slot -> the `p` table passed to render, refilled every call
 *   pool  : 1.. -> per-channel tables { base = {}, has = {} }, grown on demand
 *   arr   : the `fix` array passed to render; arr[i] = pool[i] for i <= n
 * so a frame allocates nothing once the pool is big enough.
 */
#include "lua.h"
#include "lauxlib.h"

#include "fxvm.h"
#include "ptclua.h"

#if PLATFORM == 1
#include "mem.h"
int strcmp(const char *a, const char *b);
#else
#include "libshim.h"
#include "mem.h"
#endif

double pm_floor(double), pm_sin(double), pm_fabs(double), pm_fmod(double, double);

#define LOAD_BUDGET 200000u
#define PI 3.14159265358979323846

const char *const fx_prop_names[FXVM_PROPS] = {"dim", "red", "green", "blue", "white", "pan", "tilt", "focus"};
static const char *const blend_names[] = {"", "add", "replace", "scale"};

struct fxvm
{
    ptclua_t *p;
    int defs, ptabs, pool, arr;
    uint32_t pool_n, arr_n;
    fx_info_t info[33]; /* header of each loaded slot, for render */
    uint8_t loaded[33];
};

/* ------------------------------------------------------------------ */
/* helpers                                                              */
/* ------------------------------------------------------------------ */

static double frac(double x) { return x - pm_floor(x); }

static double wave_of(const char *shape, double ph)
{
    double f = frac(ph);
    if (!strcmp(shape, "sine"))
        return pm_sin(2 * PI * f);
    if (!strcmp(shape, "triangle"))
        return f < 0.25 ? 4 * f : f < 0.75 ? 2 - 4 * f : 4 * f - 4;
    if (!strcmp(shape, "square"))
        return f < 0.5 ? 1 : -1;
    if (!strcmp(shape, "ramp"))
        return 2 * f - 1;
    if (!strcmp(shape, "saw"))
        return 1 - 2 * f;
    return 2; /* unknown: caller raises */
}

/* wave(shape, phase) -> -1..1 */
static int l_wave(lua_State *L)
{
    const char *shape = luaL_checkstring(L, 1);
    double v = wave_of(shape, luaL_checknumber(L, 2));
    if (v > 1)
        return luaL_error(L, "wave: unknown shape '%s' (sine triangle square ramp saw)", shape);
    lua_pushnumber(L, v);
    return 1;
}

/* pulse(phase, width) -> 1 for the first `width` of each cycle, else 0 */
static int l_pulse(lua_State *L)
{
    double f = frac(luaL_checknumber(L, 1));
    lua_pushinteger(L, f < luaL_checknumber(L, 2) ? 1 : 0);
    return 1;
}

static double hash2(double a, double b)
{
    uint32_t x = (uint32_t)(int32_t)pm_floor(a) * 0x9E3779B1u ^ (uint32_t)(int32_t)pm_floor(b) * 0x85EBCA77u;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x * (1.0 / 4294967296.0);
}

/* hash(i, k) -> 0..1, fixed for each pair of integers */
static int l_hash(lua_State *L)
{
    lua_pushnumber(L, hash2(luaL_checknumber(L, 1), luaL_checknumber(L, 2)));
    return 1;
}

/* noise(i, t) -> 0..1, smooth in t, different for each i */
static int l_noise(lua_State *L)
{
    double i = luaL_checknumber(L, 1), t = luaL_checknumber(L, 2);
    double t0 = pm_floor(t), f = t - t0;
    double a = hash2(i, t0), b = hash2(i, t0 + 1);
    double s = f * f * (3 - 2 * f);
    lua_pushnumber(L, a + (b - a) * s);
    return 1;
}

/* hsv(h deg, s %, v %) -> r, g, b in % */
static int l_hsv(lua_State *L)
{
    double h = pm_fmod(luaL_checknumber(L, 1), 360), s = luaL_checknumber(L, 2) / 100,
           v = luaL_checknumber(L, 3) / 100;
    if (h < 0)
        h += 360;
    s = s < 0 ? 0 : s > 1 ? 1 : s;
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    double c = v * s, hp = h / 60, x = c * (1 - pm_fabs(pm_fmod(hp, 2) - 1)), m = v - c;
    double r = 0, g = 0, b = 0;
    if (hp < 1)
        r = c, g = x;
    else if (hp < 2)
        r = x, g = c;
    else if (hp < 3)
        g = c, b = x;
    else if (hp < 4)
        g = x, b = c;
    else if (hp < 5)
        r = x, b = c;
    else
        r = c, b = x;
    lua_pushnumber(L, (r + m) * 100);
    lua_pushnumber(L, (g + m) * 100);
    lua_pushnumber(L, (b + m) * 100);
    return 3;
}

static int l_lerp(lua_State *L)
{
    double a = luaL_checknumber(L, 1), b = luaL_checknumber(L, 2), x = luaL_checknumber(L, 3);
    lua_pushnumber(L, a + (b - a) * x);
    return 1;
}

static int l_clamp(lua_State *L)
{
    double x = luaL_checknumber(L, 1), lo = luaL_checknumber(L, 2), hi = luaL_checknumber(L, 3);
    lua_pushnumber(L, x < lo ? lo : x > hi ? hi : x);
    return 1;
}

/* step(n, t, rate) -> which of n steps is current: 1..n */
static int l_step(lua_State *L)
{
    lua_Integer n = luaL_checkinteger(L, 1);
    double k = pm_floor(luaL_checknumber(L, 2) * luaL_checknumber(L, 3));
    if (n <= 0)
        n = 1;
    lua_Integer i = (lua_Integer)k % n;
    if (i < 0)
        i += n;
    lua_pushinteger(L, i + 1);
    return 1;
}

/* fx { ... }: remember the header table for fxvm_load to check */
static int l_fx(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_pushvalue(L, 1);
    lua_setfield(L, LUA_REGISTRYINDEX, "fx_pending");
    return 0;
}

/* ------------------------------------------------------------------ */
/* state                                                                */
/* ------------------------------------------------------------------ */

static int new_ref(lua_State *L)
{
    lua_newtable(L);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

fxvm_t *fxvm_new(uint32_t arena_bytes)
{
    fxvm_t *vm = (fxvm_t *)kalloc(sizeof(fxvm_t));
    if (!vm)
        return 0;
    memset(vm, 0, sizeof(*vm));
    vm->p = ptclua_new(arena_bytes);
    if (!vm->p)
    {
        kfree(vm);
        return 0;
    }
    lua_State *L = ptclua_L(vm->p);
    static const luaL_Reg helpers[] = {
        {"wave", l_wave}, {"pulse", l_pulse}, {"hash", l_hash}, {"noise", l_noise}, {"hsv", l_hsv},
        {"lerp", l_lerp}, {"clamp", l_clamp}, {"step", l_step}, {"fx", l_fx}, {0, 0},
    };
    lua_pushglobaltable(L);
    luaL_setfuncs(L, helpers, 0);
    lua_getfield(L, -1, "math"); /* deterministic only: noise/hash instead */
    lua_pushnil(L);
    lua_setfield(L, -2, "random");
    lua_pushnil(L);
    lua_setfield(L, -2, "randomseed");
    lua_pop(L, 2);
    vm->defs = new_ref(L);
    vm->ptabs = new_ref(L);
    vm->pool = new_ref(L);
    vm->arr = new_ref(L);
    return vm;
}

void fxvm_close(fxvm_t *vm)
{
    if (!vm)
        return;
    ptclua_close(vm->p);
    kfree(vm);
}

uint32_t fxvm_mem_used(fxvm_t *vm) { return ptclua_mem_used(vm->p); }

static void copy_str(char *d, uint32_t sz, const char *s)
{
    uint32_t i = 0;
    for (; s && s[i] && i + 1 < sz; i++)
        d[i] = s[i];
    d[i] = 0;
}

/* message = "<name>: <what>" */
static void set_err(char *err, uint32_t errsz, const char *name, const char *what, const char *detail)
{
    if (!err || !errsz)
        return;
    char buf[FX_ERR_LEN];
    uint32_t o = 0;
    const char *parts[] = {name, ": ", what, detail ? " " : "", detail ? detail : ""};
    for (int k = 0; k < 5; k++)
        for (const char *s = parts[k]; *s && o + 1 < sizeof(buf); s++)
            buf[o++] = *s;
    buf[o] = 0;
    copy_str(err, errsz, buf);
}

static int prop_index(const char *s)
{
    for (int p = 0; p < FXVM_PROPS; p++)
        if (!strcmp(s, fx_prop_names[p]))
            return p;
    return -1;
}

/* Check the header table at the top of the stack; fill info. 0 or -1. */
static int read_header(lua_State *L, const char *name, fx_info_t *info, char *err, uint32_t errsz)
{
    memset(info, 0, sizeof(*info));
    int h = lua_gettop(L);

    if (lua_getfield(L, h, "name") != LUA_TSTRING)
    {
        set_err(err, errsz, name, "fx { name = \"...\" } is missing", 0);
        return -1;
    }
    copy_str(info->name, sizeof(info->name), lua_tostring(L, -1));
    lua_pop(L, 1);

    if (lua_getfield(L, h, "writes") != LUA_TTABLE)
    {
        set_err(err, errsz, name, "fx { writes = { dim = \"add\", ... } } is missing", 0);
        return -1;
    }
    int nw = 0;
    lua_pushnil(L);
    while (lua_next(L, -2))
    {
        if (lua_type(L, -2) != LUA_TSTRING || prop_index(lua_tostring(L, -2)) < 0)
        {
            set_err(err, errsz, name, "writes: unknown property (dim red green blue white pan tilt focus):",
                    lua_type(L, -2) == LUA_TSTRING ? lua_tostring(L, -2) : "?");
            return -1;
        }
        int p = prop_index(lua_tostring(L, -2)), m = 0;
        if (lua_type(L, -1) == LUA_TSTRING)
            for (int k = 1; k <= 3; k++)
                if (!strcmp(lua_tostring(L, -1), blend_names[k]))
                    m = k;
        if (!m)
        {
            set_err(err, errsz, name, "writes: the mode must be \"add\", \"replace\" or \"scale\" for",
                    fx_prop_names[p]);
            return -1;
        }
        info->mode[p] = (uint8_t)m;
        nw++;
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    if (!nw)
    {
        set_err(err, errsz, name, "writes is empty", 0);
        return -1;
    }

    if (lua_getfield(L, h, "retrigger") != LUA_TNIL)
        info->retrigger = (uint8_t)lua_toboolean(L, -1);
    lua_pop(L, 1);

    int t = lua_getfield(L, h, "params");
    if (t == LUA_TTABLE)
    {
        lua_Integer n = luaL_len(L, -1);
        if (n > FX_MAX_PARAMS)
        {
            set_err(err, errsz, name, "params: at most 8", 0);
            return -1;
        }
        for (lua_Integer i = 1; i <= n; i++)
        {
            fx_param_t *pa = &info->param[i - 1];
            if (lua_geti(L, -1, i) != LUA_TTABLE)
            {
                set_err(err, errsz, name, "params: each one is { name, default, unit, min, max }", 0);
                return -1;
            }
            int ok = lua_geti(L, -1, 1) == LUA_TSTRING;
            if (ok)
                copy_str(pa->name, sizeof(pa->name), lua_tostring(L, -1));
            lua_pop(L, 1);
            ok = ok && lua_geti(L, -1, 2) == LUA_TNUMBER;
            if (ok)
                pa->def = lua_tonumber(L, -1);
            lua_pop(L, 1);
            if (!ok)
            {
                set_err(err, errsz, name, "params: each one needs a name and a default number", 0);
                return -1;
            }
            if (lua_geti(L, -1, 3) == LUA_TSTRING)
                copy_str(pa->unit, sizeof(pa->unit), lua_tostring(L, -1));
            lua_pop(L, 1);
            pa->min = lua_geti(L, -1, 4) == LUA_TNUMBER ? lua_tonumber(L, -1) : -1e9;
            lua_pop(L, 1);
            pa->max = lua_geti(L, -1, 5) == LUA_TNUMBER ? lua_tonumber(L, -1) : 1e9;
            lua_pop(L, 1);
            if (pa->min > pa->max)
            {
                set_err(err, errsz, name, "params: min is above max for", pa->name);
                return -1;
            }
            if (pa->def < pa->min)
                pa->def = pa->min;
            if (pa->def > pa->max)
                pa->def = pa->max;
            lua_pop(L, 1);
        }
        info->n_params = (uint8_t)n;
    }
    else if (t != LUA_TNIL)
    {
        set_err(err, errsz, name, "params must be a list", 0);
        return -1;
    }
    lua_pop(L, 1);
    return 0;
}

int fxvm_load(fxvm_t *vm, uint32_t slot, const char *name, const char *src, uint32_t len, fx_info_t *info,
              char *err, uint32_t errsz)
{
    lua_State *L = ptclua_L(vm->p);
    int top = lua_gettop(L);
    if (slot < 1 || slot > 32)
    {
        set_err(err, errsz, name, "slot must be 1-32", 0);
        return -1;
    }
    char chunk[40] = "=";
    copy_str(chunk + 1, sizeof(chunk) - 1, name);

    /* env = setmetatable({}, { __index = _G }) */
    lua_newtable(L);
    int env = lua_gettop(L);
    lua_newtable(L);
    lua_pushglobaltable(L);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, env);

    lua_pushnil(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "fx_pending");

    if (luaL_loadbufferx(L, src, len, chunk, "t") != LUA_OK)
        goto lua_err;
    lua_pushvalue(L, env);
    lua_setupvalue(L, -2, 1); /* _ENV */
    ptclua_set_budget(vm->p, LOAD_BUDGET);
    if (lua_pcall(L, 0, 0, 0) != LUA_OK)
        goto lua_err;

    if (lua_getfield(L, LUA_REGISTRYINDEX, "fx_pending") != LUA_TTABLE)
    {
        set_err(err, errsz, name, "no fx { ... } header", 0);
        lua_settop(L, top);
        return -1;
    }
    fx_info_t tmp;
    if (read_header(L, name, &tmp, err, errsz))
    {
        lua_settop(L, top);
        return -1;
    }
    if (lua_getfield(L, env, "render") != LUA_TFUNCTION)
    {
        set_err(err, errsz, name, "no function render(t, fix, p)", 0);
        lua_settop(L, top);
        return -1;
    }

    /* commit: defs[slot] = env, ptabs[slot] = {} */
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->defs);
    lua_pushvalue(L, env);
    lua_rawseti(L, -2, slot);
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->ptabs);
    lua_createtable(L, 0, FX_MAX_PARAMS);
    lua_rawseti(L, -2, slot);
    lua_settop(L, top);
    lua_pushnil(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "fx_pending");
    vm->info[slot] = tmp;
    vm->loaded[slot] = 1;
    if (info)
        *info = tmp;
    return 0;

lua_err:
{
    const char *m = lua_tostring(L, -1);
    copy_str(err, errsz, m ? m : "error");
    lua_settop(L, top);
    return -1;
}
}

void fxvm_unload(fxvm_t *vm, uint32_t slot)
{
    if (slot < 1 || slot > 32)
        return;
    lua_State *L = ptclua_L(vm->p);
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->defs);
    lua_pushnil(L);
    lua_rawseti(L, -2, slot);
    lua_pop(L, 1);
    vm->loaded[slot] = 0;
    lua_gc(L, LUA_GCCOLLECT);
}

/* make pool[1..n] exist; pool tables are { base = {}, has = {} } */
static void grow_pool(fxvm_t *vm, lua_State *L, uint32_t n)
{
    if (vm->pool_n >= n)
        return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->pool);
    for (uint32_t i = vm->pool_n + 1; i <= n; i++)
    {
        lua_createtable(L, 0, 12);
        lua_createtable(L, 0, FXVM_PROPS);
        lua_setfield(L, -2, "base");
        lua_createtable(L, 0, FXVM_PROPS);
        lua_setfield(L, -2, "has");
        lua_rawseti(L, -2, (lua_Integer)i);
    }
    lua_pop(L, 1);
    vm->pool_n = n;
}

void fxvm_set_clock(fxvm_t *vm, double beat, double bpm)
{
    lua_State *L = ptclua_L(vm->p);
    lua_pushnumber(L, beat);
    lua_setglobal(L, "beat");
    lua_pushnumber(L, bpm);
    lua_setglobal(L, "bpm");
}

int fxvm_render(fxvm_t *vm, uint32_t slot, double t, fx_fix_t *fix, uint32_t n, const double *params,
                uint32_t budget, char *err, uint32_t errsz)
{
    lua_State *L = ptclua_L(vm->p);
    int top = lua_gettop(L);
    if (slot < 1 || slot > 32 || !vm->loaded[slot])
    {
        copy_str(err, errsz, "effect not loaded");
        return -1;
    }
    const fx_info_t *info = &vm->info[slot];
    grow_pool(vm, L, n);

    /* render function */
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->defs);
    lua_rawgeti(L, -1, slot);
    lua_getfield(L, -1, "render");
    int fn = lua_gettop(L);

    /* fix array */
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->arr);
    int arr = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->pool);
    int pool = lua_gettop(L);
    for (uint32_t i = 1; i <= n; i++)
    {
        fx_fix_t *x = &fix[i - 1];
        lua_rawgeti(L, pool, (lua_Integer)i);
        int f = lua_gettop(L);
        lua_pushinteger(L, x->chan);
        lua_setfield(L, f, "chan");
        lua_getfield(L, f, "base");
        lua_getfield(L, f, "has");
        for (int p = 0; p < FXVM_PROPS; p++)
        {
            int has = (x->has >> p) & 1;
            if (has)
                lua_pushnumber(L, x->base[p]);
            else
                lua_pushnil(L);
            lua_setfield(L, f + 1, fx_prop_names[p]);
            lua_pushboolean(L, has);
            lua_setfield(L, f + 2, fx_prop_names[p]);
            if (info->mode[p])
            {
                lua_pushnil(L);
                lua_setfield(L, f, fx_prop_names[p]);
            }
        }
        lua_settop(L, f);
        lua_rawseti(L, arr, (lua_Integer)i);
    }
    for (uint32_t i = n + 1; i <= vm->arr_n; i++)
    {
        lua_pushnil(L);
        lua_rawseti(L, arr, (lua_Integer)i);
    }
    vm->arr_n = n;

    /* p table */
    lua_rawgeti(L, LUA_REGISTRYINDEX, vm->ptabs);
    lua_rawgeti(L, -1, slot);
    lua_remove(L, -2);
    int ptab = lua_gettop(L);
    for (int k = 0; k < info->n_params; k++)
    {
        lua_pushnumber(L, params[k]);
        lua_setfield(L, ptab, info->param[k].name);
    }

    /* render(t, fix, p) */
    lua_pushvalue(L, fn);
    lua_pushnumber(L, t);
    lua_pushvalue(L, arr);
    lua_pushvalue(L, ptab);
    ptclua_set_budget(vm->p, budget);
    if (lua_pcall(L, 3, 0, 0) != LUA_OK)
    {
        const char *m = lua_tostring(L, -1);
        copy_str(err, errsz, m ? m : "error");
        lua_settop(L, top);
        return -1;
    }

    /* read back */
    for (uint32_t i = 1; i <= n; i++)
    {
        fx_fix_t *x = &fix[i - 1];
        x->outmask = 0;
        lua_rawgeti(L, pool, (lua_Integer)i);
        for (int p = 0; p < FXVM_PROPS; p++)
        {
            if (!info->mode[p])
                continue;
            int ty = lua_getfield(L, -1, fx_prop_names[p]);
            if (ty == LUA_TNUMBER)
            {
                x->out[p] = lua_tonumber(L, -1);
                x->outmask |= (uint8_t)(1u << p);
            }
            else if (ty != LUA_TNIL)
            {
                char what[40] = "fix[i].";
                copy_str(what + 7, sizeof(what) - 7, fx_prop_names[p]);
                set_err(err, errsz, info->name, what, "must be a number");
                lua_settop(L, top);
                return -1;
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_settop(L, top);
    return 0;
}
