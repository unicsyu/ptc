/*
 * ptclua.c: Lua states for PTC (see ptclua.h).
 *
 * Memory: each state owns one arena, carved into size classes (8-byte steps
 * up to 256 bytes, then powers of two). Lua tells the allocator the old size
 * of every block, so blocks carry no header. Freed blocks go on their class's
 * free list; nothing is ever coalesced, which suits scripts that settle into
 * a steady state (an effect running for hours).
 */
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

#include "ptclua.h"

/* The Pi's cstr.h clashes with the stdio.h that lauxlib.h pulls in, so take
 * only what this file needs: printk, kalloc/kfree, memcpy/memset, strlen. */
#if PLATFORM == 1
#include "mem.h"
void printk(const char *fmt, ...);
uint32_t strlen(const char *s);
#else
#include "libshim.h"
#include "mem.h"
#endif

/* ------------------------------------------------------------------ */
/* arena allocator                                                      */
/* ------------------------------------------------------------------ */

#define SMALL_STEP 8
#define SMALL_MAX 256
#define N_SMALL (SMALL_MAX / SMALL_STEP) /* classes 0..31: 8..256 bytes */
#define N_LARGE 24                       /* 512 B .. 4 GB, powers of two */
#define N_CLASS (N_SMALL + N_LARGE)
#define HOOK_EVERY 1000 /* instructions between budget checks */

struct ptclua
{
    lua_State *L;
    uint8_t *arena;
    uint32_t size, top; /* bump pointer for blocks never used yet */
    uint32_t used, peak;
    int32_t budget_left;
    uint32_t budget;
    void *free_list[N_CLASS];
};

static uint32_t class_of(uint32_t n)
{
    if (n <= SMALL_MAX)
        return n ? (n + SMALL_STEP - 1) / SMALL_STEP - 1 : 0;
    uint32_t c = N_SMALL, s = 512;
    while (s < n)
    {
        s <<= 1;
        c++;
    }
    return c;
}

static uint32_t class_size(uint32_t c)
{
    return c < N_SMALL ? (c + 1) * SMALL_STEP : 512u << (c - N_SMALL);
}

static void *arena_alloc(ptclua_t *p, uint32_t n)
{
    uint32_t c = class_of(n);
    if (c >= N_CLASS)
        return 0;
    uint32_t bs = class_size(c);
    void *b = p->free_list[c];
    if (b)
        p->free_list[c] = *(void **)b;
    else
    {
        if (bs > p->size - p->top)
            return 0;
        b = p->arena + p->top;
        p->top += bs;
    }
    p->used += bs;
    if (p->used > p->peak)
        p->peak = p->used;
    return b;
}

static void arena_free(ptclua_t *p, void *b, uint32_t n)
{
    uint32_t c = class_of(n);
    *(void **)b = p->free_list[c];
    p->free_list[c] = b;
    p->used -= class_size(c);
}

static void *l_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    ptclua_t *p = (ptclua_t *)ud;
    if (nsize == 0)
    {
        if (ptr)
            arena_free(p, ptr, (uint32_t)osize);
        return 0;
    }
    if (!ptr)
        return arena_alloc(p, (uint32_t)nsize); /* osize is a type tag here */
    if (class_of((uint32_t)osize) == class_of((uint32_t)nsize))
        return ptr;
    void *nb = arena_alloc(p, (uint32_t)nsize);
    if (!nb)
        return nsize < osize ? ptr : 0; /* a shrink can always keep the old block */
    memcpy(nb, ptr, osize < nsize ? osize : nsize);
    arena_free(p, ptr, (uint32_t)osize);
    return nb;
}

/* ------------------------------------------------------------------ */
/* output                                                               */
/* ------------------------------------------------------------------ */

static void out_printk(const char *line) { printk("%s\n", line); }

static ptclua_out_t out_fn = out_printk;
static char out_line[200];
static uint32_t out_len;

void ptclua_set_output(ptclua_out_t fn) { out_fn = fn ? fn : out_printk; }

static void out_flush(void)
{
    out_line[out_len] = 0;
    out_fn(out_line);
    out_len = 0;
}

void ptclua_write(const char *s, size_t l)
{
    for (size_t i = 0; i < l; i++)
    {
        if (s[i] == '\n')
            out_flush();
        else
        {
            out_line[out_len++] = s[i];
            if (out_len == sizeof(out_line) - 1)
                out_flush();
        }
    }
}

/* lauxlib's message format is "%s" plus a literal tail */
void ptclua_write_error(const char *fmt, const char *p)
{
    for (; *fmt; fmt++)
    {
        if (fmt[0] == '%' && fmt[1] == 's')
        {
            ptclua_write(p, strlen(p));
            fmt++;
        }
        else
            ptclua_write(fmt, 1);
    }
}

#if defined(LUA_PTC_NOFILE)
int ptclua_nofile(lua_State *L)
{
    lua_pushliteral(L, "no files here");
    return LUA_ERRFILE;
}
#endif

/* ------------------------------------------------------------------ */
/* state                                                                */
/* ------------------------------------------------------------------ */

static void budget_hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    void *ud;
    lua_getallocf(L, &ud);
    ptclua_t *p = (ptclua_t *)ud;
    p->budget_left -= HOOK_EVERY;
    if (p->budget_left < 0)
    {
        p->budget_left = HOOK_EVERY; /* room for the error to unwind */
        luaL_error(L, "script ran too long (over %d instructions)", (int)p->budget);
    }
}

/* load(chunk [, name]): text only. Binary chunks can crash the VM. */
static int text_load(lua_State *L)
{
    size_t len;
    const char *s = luaL_checklstring(L, 1, &len);
    const char *name = luaL_optstring(L, 2, "=(load)");
    if (luaL_loadbufferx(L, s, len, name, "t") != LUA_OK)
    {
        lua_pushnil(L);
        lua_insert(L, -2);
        return 2; /* nil, message */
    }
    return 1;
}

static int on_panic(lua_State *L)
{
    const char *m = lua_tostring(L, -1);
    printk("lua panic: %s\n", m ? m : "?");
    return 0; /* Lua then calls abort() */
}

static void set_budget(ptclua_t *p, uint32_t budget)
{
    p->budget = budget ? budget : PTCLUA_DEFAULT_BUDGET;
    p->budget_left = (int32_t)p->budget;
}

void ptclua_set_budget(ptclua_t *p, uint32_t budget) { set_budget(p, budget); }

ptclua_t *ptclua_new(uint32_t arena_bytes)
{
    ptclua_t *p = (ptclua_t *)kalloc(sizeof(ptclua_t));
    if (!p)
        return 0;
    memset(p, 0, sizeof(*p));
    p->arena = (uint8_t *)kalloc(arena_bytes);
    if (!p->arena)
    {
        kfree(p);
        return 0;
    }
    p->size = arena_bytes & ~7u;
    lua_State *L = lua_newstate(l_alloc, p);
    if (!L)
    {
        kfree(p->arena);
        kfree(p);
        return 0;
    }
    p->L = L;
    lua_atpanic(L, on_panic);
    set_budget(p, 0);
    lua_sethook(L, budget_hook, LUA_MASKCOUNT, HOOK_EVERY);

    luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    luaL_requiref(L, LUA_COLIBNAME, luaopen_coroutine, 1);
    lua_pop(L, 4);
    lua_pushnil(L);
    lua_setglobal(L, "dofile");
    lua_pushnil(L);
    lua_setglobal(L, "loadfile");
    lua_pushcfunction(L, text_load);
    lua_setglobal(L, "load");
    return p;
}

void ptclua_close(ptclua_t *p)
{
    if (!p)
        return;
    lua_close(p->L);
    kfree(p->arena);
    kfree(p);
}

struct lua_State *ptclua_L(ptclua_t *p) { return p->L; }
uint32_t ptclua_mem_used(ptclua_t *p) { return p->used; }
uint32_t ptclua_mem_peak(ptclua_t *p) { return p->peak; }
uint32_t ptclua_mem_size(ptclua_t *p) { return p->size; }

static void copy_err(lua_State *L, char *err, uint32_t errsz)
{
    const char *m = lua_tostring(L, -1);
    if (!m)
        m = "error (not a string)";
    if (err && errsz)
    {
        uint32_t i = 0;
        for (; m[i] && i + 1 < errsz; i++)
            err[i] = m[i];
        err[i] = 0;
    }
    lua_pop(L, 1);
}

int ptclua_run(ptclua_t *p, const char *name, const char *src, uint32_t len, uint32_t budget,
               char *err, uint32_t errsz)
{
    lua_State *L = p->L;
    char chunk[40] = "="; /* "=name": errors read "name:3: ..." */
    for (uint32_t i = 0; name[i] && i + 2 < sizeof(chunk); i++)
        chunk[i + 1] = name[i], chunk[i + 2] = 0;
    set_budget(p, budget);
    if (luaL_loadbufferx(L, src, len, chunk, "t") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK)
    {
        copy_err(L, err, errsz);
        return -1;
    }
    return 0;
}

int ptclua_call(ptclua_t *p, const char *fn, const double *args, int nargs, double *ret, int nret,
                uint32_t budget, char *err, uint32_t errsz)
{
    lua_State *L = p->L;
    set_budget(p, budget);
    if (lua_getglobal(L, fn) != LUA_TFUNCTION)
    {
        lua_pop(L, 1);
        if (err && errsz)
        {
            lua_pushfstring(L, "no function '%s'", fn);
            copy_err(L, err, errsz);
        }
        return -1;
    }
    for (int i = 0; i < nargs; i++)
        lua_pushnumber(L, args[i]);
    if (lua_pcall(L, nargs, nret, 0) != LUA_OK)
    {
        copy_err(L, err, errsz);
        return -1;
    }
    for (int i = 0; i < nret; i++)
        ret[i] = lua_tonumberx(L, i - nret, 0);
    lua_pop(L, nret);
    return 0;
}
