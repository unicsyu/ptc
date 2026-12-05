/*
 * luatest.c -- ptclua on the host.
 *
 *  1. lua/port/pmath.c against the host's libm, over many arguments: how far
 *     each function is from libm, in ulp. The Pi has only pmath, so this is
 *     where its accuracy is checked.
 *  2. Number formatting against printf("%.14g") and parsing against strtod.
 *  3. The shared bench (lua/port/bench.c): the same checks the Pi runs.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#include "ptclua.h"

double pm_floor(double), pm_ceil(double), pm_fabs(double), pm_sqrt(double);
double pm_fmod(double, double), pm_pow(double, double);
double pm_frexp(double, int *), pm_ldexp(double, int);
double pm_sin(double), pm_cos(double), pm_tan(double);
double pm_asin(double), pm_acos(double), pm_atan(double, double);
double pm_exp(double), pm_log(double), pm_log2(double), pm_log10(double);
int pm_fmt_number(char *buff, int sz, double n);
double pm_strtod(const char *s, char **endptr);

static int failures;

/* deterministic generator, so a failure reproduces */
static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint64_t next_u64(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}
static double uniform(double lo, double hi) { return lo + (hi - lo) * ((next_u64() >> 11) * 0x1.0p-53); }

/* distance in ulp between two doubles (same sign assumed close) */
static double ulps(double a, double b)
{
    if (isnan(a) && isnan(b))
        return 0;
    if (a == b)
        return 0;
    if (isnan(a) || isnan(b) || isinf(a) || isinf(b))
        return 1e30;
    double u = nextafter(fabs(b), INFINITY) - fabs(b);
    if (u == 0 || !isfinite(u))
        u = 4.9e-324;
    return fabs(a - b) / u;
}

typedef double (*f1_t)(double);

static void check1(const char *name, f1_t ours, f1_t ref, double lo, double hi, double max_ulp)
{
    double worst = 0, at = 0;
    for (int i = 0; i < 200000; i++)
    {
        double x = uniform(lo, hi);
        double d = ulps(ours(x), ref(x));
        if (d > worst)
            worst = d, at = x;
    }
    int ok = worst <= max_ulp;
    printf("  %-6s [%g, %g]: worst %.2f ulp%s", name, lo, hi, worst, ok ? "\n" : "");
    if (!ok)
    {
        printf("  FAIL (limit %.1f) at x = %.17g: %.17g vs %.17g\n", max_ulp, at, ours(at), ref(at));
        failures++;
    }
}

static double ref_atan2_1(double x) { return atan2(x, 1.7); }
static double our_atan2_1(double x) { return pm_atan(x, 1.7); }
static double ref_atan2_2(double x) { return atan2(1.3, x); }
static double our_atan2_2(double x) { return pm_atan(1.3, x); }
static double ref_pow_a(double x) { return pow(x, 2.37); }
static double our_pow_a(double x) { return pm_pow(x, 2.37); }
static double ref_pow_b(double y) { return pow(1.7, y); }
static double our_pow_b(double y) { return pm_pow(1.7, y); }
static double ref_fmod(double x) { return fmod(x, 0.37); }
static double our_fmod(double x) { return pm_fmod(x, 0.37); }

static void check_math(void)
{
    printf("pmath vs libm (ulp = units in the last place)\n");
    check1("sin", pm_sin, sin, -10, 10, 1);
    check1("sin", pm_sin, sin, -1e4, 1e4, 1);
    check1("cos", pm_cos, cos, -10, 10, 1);
    check1("cos", pm_cos, cos, -1e6, 1e6, 1);
    check1("tan", pm_tan, tan, -1.5, 1.5, 3);
    check1("asin", pm_asin, asin, -1, 1, 3);
    check1("acos", pm_acos, acos, -1, 1, 3);
    check1("atan2", our_atan2_1, ref_atan2_1, -100, 100, 1);
    check1("atan2", our_atan2_2, ref_atan2_2, -100, 100, 1);
    check1("exp", pm_exp, exp, -700, 700, 1);
    check1("exp", pm_exp, exp, -2, 2, 1);
    check1("log", pm_log, log, 1e-300, 1e300, 1);
    check1("log", pm_log, log, 0.5, 2, 1);
    check1("log2", pm_log2, log2, 1e-10, 1e10, 2);
    check1("log10", pm_log10, log10, 1e-10, 1e10, 2);
    check1("sqrt", pm_sqrt, sqrt, 0, 1e10, 0);
    check1("sqrt", pm_sqrt, sqrt, 0, 1e-300, 0);
    check1("pow", our_pow_a, ref_pow_a, 0, 100, 32);
    check1("pow", our_pow_b, ref_pow_b, -500, 500, 400);
    check1("floor", pm_floor, floor, -1e6, 1e6, 0);
    check1("ceil", pm_ceil, ceil, -1e6, 1e6, 0);
    check1("fmod", our_fmod, ref_fmod, -1e6, 1e6, 0);

    /* exact special cases Lua relies on */
    struct
    {
        double got, want;
        const char *what;
    } ex[] = {
        {pm_pow(2, 10), 1024, "pow(2,10)"},
        {pm_pow(-2, 3), -8, "pow(-2,3)"},
        {pm_pow(0, -1), INFINITY, "pow(0,-1)"},
        {pm_log2(8), 3, "log2(8)"},
        {pm_log10(1000), 3, "log10(1000)"},
        {pm_fmod(-7, 3), -1, "fmod(-7,3)"},
        {pm_sqrt(2), 1.4142135623730951, "sqrt(2)"},
        {pm_ldexp(1, -1074), 4.9406564584124654e-324, "ldexp subnormal"},
        {pm_ldexp(1, 1024), INFINITY, "ldexp overflow"},
    };
    for (unsigned i = 0; i < sizeof(ex) / sizeof(ex[0]); i++)
        if (ex[i].got != ex[i].want)
        {
            printf("  FAIL %s = %.17g, want %.17g\n", ex[i].what, ex[i].got, ex[i].want);
            failures++;
        }
    int e;
    double m = pm_frexp(48.0, &e);
    if (m != 0.75 || e != 6)
    {
        printf("  FAIL frexp(48)\n");
        failures++;
    }
}

static double random_double(void)
{
    switch (next_u64() % 4)
    {
    case 0: return uniform(-1000, 1000);
    case 1: return (double)(int64_t)(next_u64() % 2000000) / 1000.0; /* "nice" decimals */
    case 2: return ldexp(uniform(0.5, 1), (int)(next_u64() % 2000) - 1000);
    default:
    {
        uint64_t u = next_u64();
        double d;
        memcpy(&d, &u, sizeof(d));
        return isfinite(d) ? d : 1.0;
    }
    }
}

static void check_text(void)
{
    printf("number <-> text vs printf/strtod\n");
    int bad_fmt = 0, bad_parse = 0, n = 200000;
    char ours[64], ref[64];
    for (int i = 0; i < n; i++)
    {
        double x = random_double();
        pm_fmt_number(ours, sizeof(ours), x);
        snprintf(ref, sizeof(ref), "%.14g", x);
        if (strcmp(ours, ref))
        {
            if (bad_fmt++ < 5)
                printf("  format %.17g: '%s' vs printf '%s'\n", x, ours, ref);
        }
        snprintf(ref, sizeof(ref), "%.17g", x);
        char *e1, *e2;
        double a = pm_strtod(ref, &e1), b = strtod(ref, &e2);
        if (a != b || e1 != e2)
        {
            if (bad_parse++ < 5)
                printf("  parse '%s': %.17g vs strtod %.17g\n", ref, a, b);
        }
    }
    printf("  %%.14g: %d of %d differ from printf\n", bad_fmt, n);
    printf("  parse: %d of %d differ from strtod\n", bad_parse, n);
    /* formatting is what the user sees: it must match. Both are exact. */
    if (bad_fmt || bad_parse)
        failures++;
}

static uint32_t usec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000000u + ts.tv_nsec / 1000u);
}

int main(void)
{
    check_math();
    check_text();
    failures += ptclua_bench(usec);
    printf("luatest: %d failed\n", failures);
    return failures ? 1 : 0;
}

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x, (void)y, (void)c;
}
