/*
 * bench.c: speed and correctness checks for ptclua, run unchanged on the Pi
 * (pos/luatest.c) and the host (tests/luatest.c). See ptclua_bench() in
 * ptclua.h. The Pi's printk only knows %d %u %x %c %s %p, so every number
 * is printed as an integer (microseconds, bytes) or as text Lua formatted.
 */
#include "libshim.h"
#include "ptclua.h"

#define ARENA (1u << 20) /* 1 MB */
#define FIXTURES 24
#define FRAMES 50

static uint32_t (*now)(void);
static int failures;

static void check(int ok, const char *what)
{
    if (!ok)
    {
        failures++;
        printk("  FAIL %s\n", what);
    }
}

/* time one ptclua_run, print it, return 0 on success */
static int timed(ptclua_t *p, const char *label, const char *src, uint32_t budget, uint32_t *us_out)
{
    char err[PTCLUA_ERR_LEN];
    uint32_t t0 = now();
    int rc = ptclua_run(p, label, src, strlen(src), budget, err, sizeof(err));
    uint32_t us = now() - t0;
    if (rc)
        printk("  %s: error: %s\n", label, err);
    else
        printk("  %s: %u us\n", label, us);
    if (us_out)
        *us_out = us;
    return rc;
}

static int run_str(ptclua_t *p, const char *name, const char *src, uint32_t budget, char *err, uint32_t errsz)
{
    return ptclua_run(p, name, src, strlen(src), budget, err, errsz);
}

static const char *fx_src =
    "local sin, cos, pi = math.sin, math.cos, math.pi\n"
    "-- one fixture: dimmer and RGB, 0..1\n"
    "function fx(t, i, n)\n"
    "  local ph = t * 0.5 + i / n\n"
    "  local dim = 0.5 + 0.5 * sin(2 * pi * ph)\n"
    "  local r = 0.5 + 0.5 * cos(2 * pi * ph)\n"
    "  local g = 0.5 + 0.5 * cos(2 * pi * (ph + 1/3))\n"
    "  local b = 0.5 + 0.5 * cos(2 * pi * (ph + 2/3))\n"
    "  return dim, r, g, b\n"
    "end\n"
    "-- a whole frame in one call: values into a reused table\n"
    "out = {}\n"
    "function frame(t, n)\n"
    "  for i = 1, n do\n"
    "    local d, r, g, b = fx(t, i, n)\n"
    "    local k = (i - 1) * 4\n"
    "    out[k + 1], out[k + 2], out[k + 3], out[k + 4] = d, r, g, b\n"
    "  end\n"
    "  return out[1]\n"
    "end\n";

/* results computed with the host's libm / printf, checked to equal ours */
static const char *correct_src =
    "local bad = {}\n"
    "local function eq(a, b, what) if a ~= b then bad[#bad+1] = what .. ': ' .. tostring(a) .. ' ~= ' .. tostring(b) end end\n"
    "eq(tostring(0.1), '0.1', 'tostring 0.1')\n"
    "eq(tostring(1/3), '0.33333333333333', 'tostring 1/3')\n"
    "eq(tostring(1e100), '1e+100', 'tostring 1e100')\n"
    "eq(tostring(2^53), '9.007199254741e+15', 'tostring 2^53')\n"
    "eq(tostring(-0.0), '-0.0', 'tostring -0.0')\n"
    "eq(tostring(1.5e-7), '1.5e-07', 'tostring 1.5e-7')\n"
    "eq(tostring(123456.789), '123456.789', 'tostring 123456.789')\n"
    "eq(tostring(100), '100', 'tostring 100')\n"
    "eq(tostring(-2^63), '-9.2233720368548e+18', 'tostring -2^63')\n"
    "eq(tostring(math.mininteger), '-9223372036854775808', 'mininteger')\n"
    "eq(tostring(1/0), 'inf', 'inf')\n"
    "eq(tonumber('1e-5'), 1e-5, 'tonumber 1e-5')\n"
    "eq(tonumber('  0.25  '), 0.25, 'tonumber spaces')\n"
    "eq(tonumber('0x1F'), 31, 'tonumber hex')\n"
    "eq(tonumber('1e'), nil, 'tonumber bad')\n"
    "eq(math.floor(-2.5), -3, 'floor')\n"
    "eq(math.ceil(2.1), 3, 'ceil')\n"
    "eq(7 // 2, 3, 'idiv')\n"
    "eq(-7 // 2, -4, 'idiv neg')\n"
    "eq(-7 % 3, 2, 'mod neg')\n"
    "eq(5.5 % 2, 1.5, 'fmod')\n"
    "eq(2^10, 1024.0, 'pow')\n"
    "eq(math.sqrt(16), 4.0, 'sqrt')\n"
    "eq(math.log(8, 2), 3.0, 'log2')\n"
    "eq(math.log(1000, 10), 3.0, 'log10')\n"
    "eq(math.sin(0), 0.0, 'sin 0')\n"
    "eq(math.cos(0), 1.0, 'cos 0')\n"
    "eq(string, nil, 'no string lib')\n"
    "eq(io, nil, 'no io')\n"
    "eq(os, nil, 'no os')\n"
    "eq(dofile, nil, 'no dofile')\n"
    "local co = coroutine.wrap(function(a) local b = coroutine.yield(a + 1) return b * 2 end)\n"
    "eq(co(1), 2, 'coroutine yield')\n"
    "eq(co(5), 10, 'coroutine return')\n"
    "local t = {5, 3, 9, 1}; table.sort(t); eq(table.concat(t, ','), '1,3,5,9', 'table.sort')\n"
    "local f = load('return 6 * 7'); eq(f and f(), 42, 'load text')\n"
    "eq(select('#', load('\\27Lua')), 2, 'load refuses binary')\n"
    "for _, m in ipairs(bad) do print('  FAIL ' .. m) end\n"
    "nbad = #bad\n";

int ptclua_bench(uint32_t (*usec)(void))
{
    char err[PTCLUA_ERR_LEN];
    uint32_t us;
    now = usec;
    failures = 0;

    printk("ptclua bench: Lua 5.4.7, arena %u KB\n", ARENA / 1024);
    uint32_t t0 = now();
    ptclua_t *p = ptclua_new(ARENA);
    us = now() - t0;
    if (!p)
    {
        printk("  FAIL: no state\n");
        return 1;
    }
    printk("  new state + libraries: %u us, %u bytes\n", us, ptclua_mem_used(p));

    /* correctness */
    if (timed(p, "correctness", correct_src, 0, 0) == 0)
    {
        double nbad = -1;
        run_str(p, "nbad", "function getnbad() return nbad end", 0, err, sizeof(err));
        ptclua_call(p, "getnbad", 0, 0, &nbad, 1, 0, err, sizeof(err));
        check(nbad == 0, "correctness checks");
    }
    else
        check(0, "correctness script");

    /* raw VM speed */
    if (timed(p, "loop 200k (s = s + i)", "local s = 0 for i = 1, 200000 do s = s + i end assert(s == 20000100000)",
              10000000, &us) == 0)
        printk("    = %u ns per iteration\n", us / 200);
    else
        check(0, "loop");
    if (timed(p, "float loop 100k (x = x * 1.000001 + 0.5)",
              "local x = 1.0 for i = 1, 100000 do x = x * 1.000001 + 0.5 end", 10000000, &us) == 0)
        printk("    = %u ns per iteration\n", us / 100);
    else
        check(0, "float loop");
    if (timed(p, "math.sin 20k", "local s, sin = 0, math.sin for i = 1, 20000 do s = s + sin(i * 0.001) end",
              10000000, &us) == 0)
        printk("    = %u ns per call\n", us / 20);
    else
        check(0, "sin");
    if (timed(p, "5k small tables + full GC",
              "local t = {} for i = 1, 5000 do t[i] = {i, i * 2} end t = nil collectgarbage()", 10000000,
              &us) != 0)
        check(0, "tables");
    printk("    memory now %u bytes, peak %u bytes\n", ptclua_mem_used(p), ptclua_mem_peak(p));

    /* an effect */
    t0 = now();
    if (ptclua_run(p, "fx", fx_src, strlen(fx_src), 0, err, sizeof(err)))
    {
        printk("  fx: error: %s\n", err);
        check(0, "fx compile");
    }
    else
    {
        printk("  fx script compile + run: %u us\n", now() - t0);
        /* (a) C calls fx() once per fixture */
        double args[3], ret[4];
        t0 = now();
        for (int f = 0; f < FRAMES; f++)
            for (int i = 1; i <= FIXTURES; i++)
            {
                args[0] = f / 34.0;
                args[1] = i;
                args[2] = FIXTURES;
                if (ptclua_call(p, "fx", args, 3, ret, 4, 0, err, sizeof(err)))
                {
                    check(0, err);
                    f = FRAMES;
                    break;
                }
            }
        us = (now() - t0) / FRAMES;
        printk("  fx, %d fixtures, one call each: %u us per frame (%u percent of a 29 ms DMX frame)\n", FIXTURES, us,
               us / 290);
        /* (b) one call per frame, Lua loops */
        t0 = now();
        for (int f = 0; f < FRAMES; f++)
        {
            args[0] = f / 34.0;
            args[1] = FIXTURES;
            if (ptclua_call(p, "frame", args, 2, ret, 1, 0, err, sizeof(err)))
            {
                check(0, err);
                break;
            }
        }
        us = (now() - t0) / FRAMES;
        printk("  fx, %d fixtures, one call per frame: %u us per frame (%u percent of a 29 ms DMX frame)\n", FIXTURES, us,
               us / 290);
        /* same answer as the per-fixture path at t = 0 */
        args[0] = 0;
        args[1] = 1;
        args[2] = FIXTURES;
        ptclua_call(p, "fx", args, 3, ret, 4, 0, err, sizeof(err));
        double first = -1;
        args[1] = FIXTURES;
        ptclua_call(p, "frame", args, 2, &first, 1, 0, err, sizeof(err));
        check(first == ret[0], "frame() matches fx()");
    }

    /* safety: a runaway loop is stopped */
    t0 = now();
    int rc = run_str(p, "runaway", "while true do end", 1000000, err, sizeof(err));
    us = now() - t0;
    check(rc != 0 && strstr(err, "ran too long") != 0, "runaway loop stopped");
    printk("  runaway loop stopped after %u us: %s\n", us, rc ? err : "(not stopped)");

    /* safety: memory exhaustion is an error, and the state survives it */
    rc = run_str(p, "hog", "local t = {} while true do t[#t + 1] = {1, 2, 3, 4} end", 100000000, err,
                    sizeof(err));
    check(rc != 0 && strstr(err, "memory") != 0, "memory exhaustion is an error");
    printk("  memory hog: %s (peak %u of %u bytes)\n", rc ? err : "(not stopped)", ptclua_mem_peak(p),
           ptclua_mem_size(p));
    double one = 0;
    run_str(p, "after", "collectgarbage() function one() return 1 end", 0, err, sizeof(err));
    check(ptclua_call(p, "one", 0, 0, &one, 1, 0, err, sizeof(err)) == 0 && one == 1, "state usable after OOM");

    /* errors carry the line */
    rc = run_str(p, "syntax", "x = = 1", 0, err, sizeof(err));
    check(rc != 0 && strstr(err, "syntax:1:") != 0, "syntax error with line");
    printk("  syntax error: %s\n", err);
    rc = run_str(p, "runtime", "local a\nlocal b = a.x", 0, err, sizeof(err));
    check(rc != 0 && strstr(err, "runtime:2:") != 0, "runtime error with line");
    printk("  runtime error: %s\n", err);

    ptclua_close(p);
    printk("ptclua bench: %d failed\n", failures);
    return failures;
}
