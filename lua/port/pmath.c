/*
 * pmath.c: the math and number <-> text routines Lua uses in PTC.
 *
 * Built for both platforms on purpose. The Pi has no libm, and the host's
 * libm can round differently from anything we would write for the Pi, so a
 * script would compute slightly different values on the two sides and the
 * host's mirror would drift from the stage. Using this one implementation on
 * both, with IEEE double arithmetic only (soft-float on the Pi, SSE2 on the
 * host, no fused multiply-add), gives bit-identical results.
 *
 * Accuracy (tests/luatest.c checks every function against the host libm):
 * sqrt, floor, ceil, fmod exact; sin, cos, exp, log, atan within 1 ulp
 * (fdlibm algorithms and coefficients); tan, asin, acos, log10 within 2 ulp.
 * pow is exp(y * log(x)), so its relative error grows with |y * log(x)|:
 * about 1e-15 * |y * log(x)|, never visible in a light. Small integer
 * powers are exact. Huge trig arguments (|x| > ~1e9) lose precision.
 *
 * Number formatting matches printf("%.14g") exactly (Lua's default), and
 * parsing is correctly rounded, both via the small big-integer code below.
 */
#include <stdint.h>
#include <stddef.h>

typedef union
{
    double d;
    uint64_t u;
} pm_bits_t;

static inline uint64_t bits(double x)
{
    pm_bits_t b;
    b.d = x;
    return b.u;
}

static inline double from_bits(uint64_t u)
{
    pm_bits_t b;
    b.u = u;
    return b.d;
}

#define EXP_OF(u) ((int)(((u) >> 52) & 0x7ff))
#define MANT_MASK 0x000fffffffffffffull
#define SIGN_BIT 0x8000000000000000ull

static double make_nan(void) { return from_bits(0x7ff8000000000000ull); }
static double make_inf(void) { return from_bits(0x7ff0000000000000ull); }

static int is_nan(double x) { return EXP_OF(bits(x)) == 0x7ff && (bits(x) & MANT_MASK); }
static int is_inf(double x) { return (bits(x) & ~SIGN_BIT) == 0x7ff0000000000000ull; }

/* ------------------------------------------------------------------ */
/* basic                                                                */
/* ------------------------------------------------------------------ */

double pm_fabs(double x) { return from_bits(bits(x) & ~SIGN_BIT); }

/* truncate toward zero */
static double pm_trunc(double x)
{
    uint64_t u = bits(x);
    int e = EXP_OF(u) - 1023;
    if (e >= 52)
        return x; /* integral, inf or nan */
    if (e < 0)
        return from_bits(u & SIGN_BIT); /* |x| < 1 */
    uint64_t m = MANT_MASK >> e;
    return from_bits(u & ~m);
}

double pm_floor(double x)
{
    double t = pm_trunc(x);
    return (t != x && x < 0) ? t - 1.0 : t;
}

double pm_ceil(double x)
{
    double t = pm_trunc(x);
    return (t != x && x > 0) ? t + 1.0 : t;
}

/* round half away from zero, for range reduction */
static double pm_round(double x)
{
    return x < 0 ? -pm_floor(-x + 0.5) : pm_floor(x + 0.5);
}

double pm_frexp(double x, int *e)
{
    uint64_t u = bits(x);
    int ee = EXP_OF(u);
    if (ee == 0)
    {
        if ((u & ~SIGN_BIT) == 0)
        {
            *e = 0;
            return x;
        }
        x = pm_frexp(x * 18014398509481984.0, e); /* 2^54: normalize a subnormal */
        *e -= 54;
        return x;
    }
    if (ee == 0x7ff)
    {
        *e = 0;
        return x;
    }
    *e = ee - 1022;
    return from_bits((u & ~(0x7ffull << 52)) | (1022ull << 52));
}

double pm_ldexp(double x, int n)
{
    /* scale in steps that keep every intermediate exact */
    while (n > 1023)
    {
        x *= from_bits(0x7feull << 52); /* 2^1023 */
        n -= 1023;
        if (is_inf(x))
            return x;
    }
    while (n < -1022)
    {
        /* 2^-1022 * 2^53: stop at the subnormal boundary with room to round once */
        x *= from_bits(1ull << 52) /* 2^-1022 */ * 9007199254740992.0; /* 2^53 */
        n += 1022 - 53;
        if (x == 0)
            return x;
    }
    return x * from_bits((uint64_t)(n + 1023) << 52);
}

/* Exact remainder (sign of x), by shift-and-subtract on the mantissas. */
double pm_fmod(double x, double y)
{
    uint64_t ux = bits(x), uy = bits(y);
    int ex = EXP_OF(ux), ey = EXP_OF(uy);
    uint64_t sx = ux & SIGN_BIT;

    if ((uy << 1) == 0 || is_nan(y) || ex == 0x7ff)
        return make_nan();
    if ((ux << 1) <= (uy << 1))
        return (ux << 1) == (uy << 1) ? x * 0.0 : x;

    /* normalize: mantissas with the implicit bit, exponents for subnormals */
    uint64_t mx, my;
    if (!ex)
    {
        uint64_t i;
        for (ex = 0, i = ux << 12; i >> 63 == 0; ex--, i <<= 1)
            ;
        mx = ux << (1 - ex);
    }
    else
        mx = (ux & MANT_MASK) | (1ull << 52);
    if (!ey)
    {
        uint64_t i;
        for (ey = 0, i = uy << 12; i >> 63 == 0; ey--, i <<= 1)
            ;
        my = uy << (1 - ey);
    }
    else
        my = (uy & MANT_MASK) | (1ull << 52);

    for (; ex > ey; ex--)
    {
        if (mx >= my)
        {
            mx -= my;
            if (mx == 0)
                return x * 0.0;
        }
        mx <<= 1;
    }
    if (mx >= my)
    {
        mx -= my;
        if (mx == 0)
            return x * 0.0;
    }
    for (; mx >> 52 == 0; mx <<= 1, ex--)
        ;
    if (ex > 0)
        ux = (mx - (1ull << 52)) | ((uint64_t)ex << 52);
    else
        ux = mx >> (1 - ex);
    return from_bits(ux | sx);
}

/* Correctly rounded, like IEEE requires: an exact integer square root of
 * the mantissa, then round to nearest. */
double pm_sqrt(double x)
{
    if (x == 0 || is_nan(x) || (x > 0 && is_inf(x)))
        return x;
    if (x < 0)
        return make_nan();
    uint64_t u = bits(x);
    int E = EXP_OF(u);
    uint64_t mant;
    if (E == 0)
    {
        /* subnormal: normalize the mantissa */
        mant = u & MANT_MASK;
        E = 1;
        while (!(mant >> 52))
        {
            mant <<= 1;
            E--;
        }
    }
    else
        mant = (u & MANT_MASK) | (1ull << 52);
    int e2 = E - 1075; /* x = mant * 2^e2 */
    if (e2 & 1)
    {
        mant <<= 1;
        e2--;
    }
    /* N = mant * 2^52 (106 bits as hi:lo); r = floor(sqrt(N)), 53 bits */
    uint64_t hi = mant >> 12, lo = mant << 52;
    uint64_t r = 0, rem = 0;
    for (int i = 52; i >= 0; i--)
    {
        int p = 2 * i;
        uint64_t two = p >= 64 ? (hi >> (p - 64)) & 3 : (lo >> p) & 3;
        rem = (rem << 2) | two;
        uint64_t t = (r << 2) | 1;
        if (rem >= t)
        {
            rem -= t;
            r = (r << 1) | 1;
        }
        else
            r <<= 1;
    }
    if (rem > r) /* sqrt(N) > r + 1/2 (an exact half is impossible) */
        r++;
    return pm_ldexp((double)r, (e2 - 52) / 2);
}

/* ------------------------------------------------------------------ */
/* trig (fdlibm kernels)                                                */
/* ------------------------------------------------------------------ */

static const double
    invpio2 = 6.36619772367581382433e-01,
    pio2_1 = 1.57079632673412561417e+00,  /* first 33 bits of pi/2 */
    pio2_1t = 6.07710050650619224932e-11, /* pi/2 - pio2_1 */
    pio2_2 = 6.07710050630396597660e-11,  /* second 33 bits */
    pio2_2t = 2.02226624879595063154e-21; /* pi/2 - (pio2_1 + pio2_2) */

static const double
    S1 = -1.66666666666666324348e-01,
    S2 = 8.33333333332248946124e-03,
    S3 = -1.98412698298579493134e-04,
    S4 = 2.75573137070700676789e-06,
    S5 = -2.50507602534068634195e-08,
    S6 = 1.58969099521155010221e-10;

static const double
    C1 = 4.16666666666666019037e-02,
    C2 = -1.38888888888741095749e-03,
    C3 = 2.48015872894767294178e-05,
    C4 = -2.75573143513906633035e-07,
    C5 = 2.08757232129817482790e-09,
    C6 = -1.13596475577881948265e-11;

/* sin(x + y) for |x| <= pi/4, y the tail of the reduced argument */
static double k_sin(double x, double y)
{
    double z = x * x, w = z * z;
    double r = S2 + z * (S3 + z * S4) + z * w * (S5 + z * S6);
    double v = z * x;
    return x - ((z * (0.5 * y - v * r) - y) - v * S1);
}

static double k_cos(double x, double y)
{
    double z = x * x, w = z * z;
    double r = z * (C1 + z * (C2 + z * C3)) + w * w * (C4 + z * (C5 + z * C6));
    double hz = 0.5 * z;
    double w1 = 1.0 - hz;
    return w1 + (((1.0 - w1) - hz) + (z * r - x * y));
}

/* x = n * pi/2 + (y0 + y1), returns n mod 4. Cody-Waite, two steps. */
static int reduce(double x, double *y0, double *y1)
{
    double n = pm_round(x * invpio2);
    double r = x - n * pio2_1;
    double w = n * pio2_1t;
    double y = r - w;
    if (pm_fabs(x) > 1e5)
    {
        /* second step for larger arguments */
        double t = r;
        w = n * pio2_2;
        r = t - w;
        w = n * pio2_2t - ((t - r) - w);
        y = r - w;
    }
    *y0 = y;
    *y1 = (r - y) - w;
    double nm = pm_fmod(n, 4.0);
    if (nm < 0)
        nm += 4.0;
    return (int)nm;
}

double pm_sin(double x)
{
    if (is_nan(x) || is_inf(x))
        return make_nan();
    if (pm_fabs(x) <= 0.7853981633974483)
        return pm_fabs(x) < 1e-27 ? x : k_sin(x, 0.0);
    double y0, y1;
    switch (reduce(x, &y0, &y1))
    {
    case 0: return k_sin(y0, y1);
    case 1: return k_cos(y0, y1);
    case 2: return -k_sin(y0, y1);
    default: return -k_cos(y0, y1);
    }
}

double pm_cos(double x)
{
    if (is_nan(x) || is_inf(x))
        return make_nan();
    if (pm_fabs(x) <= 0.7853981633974483)
        return k_cos(x, 0.0);
    double y0, y1;
    switch (reduce(x, &y0, &y1))
    {
    case 0: return k_cos(y0, y1);
    case 1: return -k_sin(y0, y1);
    case 2: return -k_cos(y0, y1);
    default: return k_sin(y0, y1);
    }
}

double pm_tan(double x)
{
    if (is_nan(x) || is_inf(x))
        return make_nan();
    if (pm_fabs(x) <= 0.7853981633974483)
        return k_sin(x, 0.0) / k_cos(x, 0.0);
    double y0, y1;
    int n = reduce(x, &y0, &y1);
    double s = k_sin(y0, y1), c = k_cos(y0, y1);
    return (n & 1) ? -c / s : s / c;
}

/* ------------------------------------------------------------------ */
/* atan family (fdlibm)                                                 */
/* ------------------------------------------------------------------ */

static const double atanhi[] = {
    4.63647609000806093515e-01, /* atan(0.5) hi */
    7.85398163397448278999e-01, /* atan(1.0) hi */
    9.82793723247329054082e-01, /* atan(1.5) hi */
    1.57079632679489655800e+00, /* atan(inf) hi */
};
static const double atanlo[] = {
    2.26987774529616870924e-17,
    3.06161699786838301793e-17,
    1.39033110312309984516e-17,
    6.12323399573676603587e-17,
};
static const double aT[] = {
    3.33333333333329318027e-01,
    -1.99999999998764832476e-01,
    1.42857142725034663711e-01,
    -1.11111104054623557880e-01,
    9.09088713343650656196e-02,
    -7.69187620504482999495e-02,
    6.66107313738753120669e-02,
    -5.83357013379057348645e-02,
    4.97687799461593236017e-02,
    -3.65315727442169155270e-02,
    1.62858201153657823623e-02,
};

static double atan1(double x)
{
    if (is_nan(x))
        return x;
    int neg = x < 0;
    double a = pm_fabs(x);
    int id;
    if (a >= 7.3786976294838206464e19) /* 2^66: atan is pi/2 to double precision */
        return neg ? -atanhi[3] : atanhi[3];
    if (a < 0.4375)
    {
        if (a < 1e-29)
            return x;
        id = -1;
    }
    else if (a < 1.1875)
    {
        if (a < 0.6875)
        {
            id = 0;
            a = (2.0 * a - 1.0) / (2.0 + a);
        }
        else
        {
            id = 1;
            a = (a - 1.0) / (a + 1.0);
        }
    }
    else if (a < 2.4375)
    {
        id = 2;
        a = (a - 1.5) / (1.0 + 1.5 * a);
    }
    else
    {
        id = 3;
        a = -1.0 / a;
    }
    double z = a * a, w = z * z;
    double s1 = z * (aT[0] + w * (aT[2] + w * (aT[4] + w * (aT[6] + w * (aT[8] + w * aT[10])))));
    double s2 = w * (aT[1] + w * (aT[3] + w * (aT[5] + w * (aT[7] + w * aT[9]))));
    double r;
    if (id < 0)
        r = a - a * (s1 + s2);
    else
        r = atanhi[id] - ((a * (s1 + s2) - atanlo[id]) - a);
    return neg ? -r : r;
}

static const double pi_v = 3.1415926535897931160e+00, pi_lo = 1.2246467991473531772e-16;

/* atan(y / x) in the right quadrant (Lua's math.atan(y, x)) */
double pm_atan(double y, double x)
{
    if (is_nan(x) || is_nan(y))
        return x + y;
    if (x == 1.0)
        return atan1(y);
    int ysign = (bits(y) >> 63) != 0, xsign = (bits(x) >> 63) != 0;
    if (y == 0)
        return xsign ? (ysign ? -pi_v : pi_v) : y;
    if (x == 0)
        return ysign ? -atanhi[3] : atanhi[3];
    if (is_inf(x))
    {
        if (is_inf(y))
        {
            double q = xsign ? 3.0 * atanhi[1] : atanhi[1];
            return ysign ? -q : q;
        }
        return xsign ? (ysign ? -pi_v : pi_v) : (ysign ? -0.0 : 0.0);
    }
    if (is_inf(y))
        return ysign ? -atanhi[3] : atanhi[3];
    double z = atan1(pm_fabs(y / x));
    if (xsign)
        z = pi_v - (z - pi_lo);
    return ysign ? -z : z;
}

double pm_asin(double x)
{
    if (is_nan(x) || pm_fabs(x) > 1.0)
        return make_nan();
    return pm_atan(x, pm_sqrt((1.0 - x) * (1.0 + x)));
}

double pm_acos(double x)
{
    if (is_nan(x) || pm_fabs(x) > 1.0)
        return make_nan();
    return pm_atan(pm_sqrt((1.0 - x) * (1.0 + x)), x);
}

/* ------------------------------------------------------------------ */
/* exp / log / pow (fdlibm)                                             */
/* ------------------------------------------------------------------ */

static const double
    ln2_hi = 6.93147180369123816490e-01,
    ln2_lo = 1.90821492927058770002e-10,
    inv_ln2 = 1.44269504088896338700e+00;

static const double
    P1 = 1.66666666666666019037e-01,
    P2 = -2.77777777770155933842e-03,
    P3 = 6.61375632143793436117e-05,
    P4 = -1.65339022054652515390e-06,
    P5 = 4.13813679705723846039e-08;

double pm_exp(double x)
{
    if (is_nan(x))
        return x;
    if (x > 709.782712893383973096)
        return make_inf();
    if (x < -745.13321910194110842)
        return 0.0;
    if (pm_fabs(x) < 3.7252902984e-09)
        return 1.0 + x;
    double k = pm_round(x * inv_ln2);
    double hi = x - k * ln2_hi, lo = k * ln2_lo;
    double r = hi - lo;
    double t = r * r;
    double c = r - t * (P1 + t * (P2 + t * (P3 + t * (P4 + t * P5))));
    double y = 1.0 - ((lo - (r * c) / (2.0 - c)) - hi);
    return pm_ldexp(y, (int)k);
}

static const double
    Lg1 = 6.666666666666735130e-01,
    Lg2 = 3.999999999940941908e-01,
    Lg3 = 2.857142874366239149e-01,
    Lg4 = 2.222219843214978396e-01,
    Lg5 = 1.818357216161805012e-01,
    Lg6 = 1.531383769920937332e-01,
    Lg7 = 1.479819860511658591e-01;

double pm_log(double x)
{
    if (is_nan(x))
        return x;
    if (x < 0)
        return make_nan();
    if (x == 0)
        return -make_inf();
    if (is_inf(x))
        return x;
    int k;
    double f = pm_frexp(x, &k); /* [0.5, 1) */
    if (f < 0.70710678118654752440)
    {
        f *= 2.0;
        k--;
    }
    f -= 1.0; /* now in [sqrt(2)/2 - 1, sqrt(2) - 1) */
    double s = f / (2.0 + f);
    double z = s * s, w = z * z;
    double t1 = w * (Lg2 + w * (Lg4 + w * Lg6));
    double t2 = z * (Lg1 + w * (Lg3 + w * (Lg5 + w * Lg7)));
    double R = t2 + t1;
    double hfsq = 0.5 * f * f;
    double dk = (double)k;
    return dk * ln2_hi - ((hfsq - (s * (hfsq + R) + dk * ln2_lo)) - f);
}

double pm_log2(double x)
{
    uint64_t u = bits(x);
    /* exact for powers of two, so math.log(8, 2) is 3 */
    if (x > 0 && !is_inf(x) && EXP_OF(u) != 0 && (u & MANT_MASK) == 0)
        return (double)(EXP_OF(u) - 1023);
    return pm_log(x) * 1.44269504088896338700e+00;
}

double pm_log10(double x)
{
    /* exact for powers of ten that are exact doubles */
    if (x >= 1.0 && x <= 1e22)
    {
        double p = 1.0;
        for (int i = 0; i <= 22; i++, p *= 10.0)
            if (p == x)
                return (double)i;
    }
    return pm_log(x) * 4.34294481903251816668e-01;
}

double pm_pow(double x, double y)
{
    if (y == 0)
        return 1.0;
    if (x == 1.0)
        return 1.0;
    if (is_nan(x) || is_nan(y))
        return make_nan();
    int yint = pm_floor(y) == y;
    int yodd = yint && pm_fabs(y) < 9007199254740992.0 && pm_fmod(pm_fabs(y), 2.0) == 1.0;
    if (is_inf(y))
    {
        double a = pm_fabs(x);
        if (a == 1.0)
            return 1.0;
        return (a > 1.0) == (y > 0) ? make_inf() : 0.0;
    }
    if (x == 0)
    {
        double r = y < 0 ? make_inf() : 0.0;
        return (yodd && (bits(x) >> 63)) ? -r : r;
    }
    if (is_inf(x))
    {
        double r = y < 0 ? 0.0 : make_inf();
        return (x < 0 && yodd) ? -r : r;
    }
    if (x < 0 && !yint)
        return make_nan();
    /* small integer powers by squaring: exact where the result is */
    if (yint && pm_fabs(y) <= 64)
    {
        int n = (int)pm_fabs(y);
        double b = x, r = 1.0;
        while (n)
        {
            if (n & 1)
                r *= b;
            b *= b;
            n >>= 1;
        }
        return y < 0 ? 1.0 / r : r;
    }
    double r = pm_exp(y * pm_log(pm_fabs(x)));
    return (x < 0 && yodd) ? -r : r;
}

/* ------------------------------------------------------------------ */
/* numbers <-> text                                                     */
/* ------------------------------------------------------------------ */

static int put(char *b, int sz, int n, char c)
{
    if (n < sz - 1)
        b[n] = c;
    return n + 1;
}

static int finish(char *b, int sz, int n)
{
    b[n < sz ? n : sz - 1] = 0;
    return n;
}

int pm_fmt_integer(char *b, int sz, long long v)
{
    char tmp[24];
    int n = 0, k = 0;
    unsigned long long u = v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v;
    if (v < 0)
        n = put(b, sz, n, '-');
    do
    {
        tmp[k++] = (char)('0' + (int)(u % 10));
        u /= 10;
    } while (u);
    while (k)
        n = put(b, sz, n, tmp[--k]);
    return finish(b, sz, n);
}

/* exact powers of ten */
static const double p10[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                             1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

/* x * 10^e, in steps of exact powers */
static double scale10(double x, int e)
{
    while (e > 22)
    {
        x *= 1e22;
        e -= 22;
    }
    while (e < -22)
    {
        x /= 1e22;
        e += 22;
    }
    return e >= 0 ? x * p10[e] : x / p10[-e];
}

#define SIG 14 /* "%.14g" */

/* ---- exact arithmetic for formatting and parsing ----------------------
 * A double is mant * 2^e2 exactly, so its decimal digits (and the double
 * nearest to a decimal string) can be decided exactly with big integers.
 * The fast double estimate is right almost always; the big integers only
 * confirm it or move it by one. Sizes: up to ~1270 bits (2^-1074 against
 * 10^343), so 44 limbs of 32 bits.
 */
#define BIG_LIMBS 44

typedef struct
{
    uint32_t d[BIG_LIMBS]; /* little-endian */
    int n;                 /* limbs in use, no leading zero limbs */
} big_t;

static void big_set(big_t *b, uint64_t v)
{
    b->n = 0;
    while (v)
    {
        b->d[b->n++] = (uint32_t)v;
        v >>= 32;
    }
}

static void big_mul_small(big_t *b, uint32_t m)
{
    uint64_t carry = 0;
    for (int i = 0; i < b->n; i++)
    {
        uint64_t t = (uint64_t)b->d[i] * m + carry;
        b->d[i] = (uint32_t)t;
        carry = t >> 32;
    }
    if (carry && b->n < BIG_LIMBS)
        b->d[b->n++] = (uint32_t)carry;
}

static void big_mul_pow10(big_t *b, int k)
{
    for (; k >= 9; k -= 9)
        big_mul_small(b, 1000000000u);
    static const uint32_t small[9] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000};
    if (k)
        big_mul_small(b, small[k]);
}

static void big_shl(big_t *b, int s)
{
    if (!b->n)
        return;
    int limbs = s / 32, bitsh = s % 32;
    if (bitsh)
    {
        uint32_t carry = 0;
        for (int i = 0; i < b->n; i++)
        {
            uint32_t v = b->d[i];
            b->d[i] = (v << bitsh) | carry;
            carry = v >> (32 - bitsh);
        }
        if (carry && b->n < BIG_LIMBS)
            b->d[b->n++] = carry;
    }
    if (limbs)
    {
        int nn = b->n + limbs > BIG_LIMBS ? BIG_LIMBS : b->n + limbs;
        for (int i = nn - 1; i >= limbs; i--)
            b->d[i] = b->d[i - limbs];
        for (int i = 0; i < limbs; i++)
            b->d[i] = 0;
        b->n = nn;
    }
}

static int big_cmp(const big_t *a, const big_t *b)
{
    if (a->n != b->n)
        return a->n < b->n ? -1 : 1;
    for (int i = a->n - 1; i >= 0; i--)
        if (a->d[i] != b->d[i])
            return a->d[i] < b->d[i] ? -1 : 1;
    return 0;
}

static void big_trim(big_t *b)
{
    while (b->n && !b->d[b->n - 1])
        b->n--;
}

/* a -= b, requires a >= b */
static void big_sub(big_t *a, const big_t *b)
{
    int64_t borrow = 0;
    for (int i = 0; i < a->n; i++)
    {
        int64_t t = (int64_t)a->d[i] - (i < b->n ? b->d[i] : 0) - borrow;
        borrow = t < 0;
        a->d[i] = (uint32_t)(t + (borrow << 32));
    }
    big_trim(a);
}

/* a += b */
static void big_add(big_t *a, const big_t *b)
{
    uint64_t carry = 0;
    int n = a->n > b->n ? a->n : b->n;
    for (int i = 0; i < n; i++)
    {
        uint64_t t = (uint64_t)(i < a->n ? a->d[i] : 0) + (i < b->n ? b->d[i] : 0) + carry;
        a->d[i] = (uint32_t)t;
        carry = t >> 32;
    }
    a->n = n;
    if (carry && a->n < BIG_LIMBS)
        a->d[a->n++] = (uint32_t)carry;
}

/* out = b * q (q < 2^64) */
static void big_mul_u64(big_t *out, const big_t *b, uint64_t q)
{
    big_t hi = *b;
    *out = *b;
    big_mul_small(out, (uint32_t)q);
    if (!(uint32_t)q)
        out->n = 0;
    if (q >> 32)
    {
        big_mul_small(&hi, (uint32_t)(q >> 32));
        big_shl(&hi, 32);
        big_add(out, &hi);
    }
}

/* x = mant * 2^e2, mant < 2^53 (x finite, > 0) */
static void decompose(double x, uint64_t *mant, int *e2)
{
    uint64_t u = bits(x);
    int E = EXP_OF(u);
    if (E == 0)
    {
        *mant = u & MANT_MASK;
        *e2 = -1074;
    }
    else
    {
        *mant = (u & MANT_MASK) | (1ull << 52);
        *e2 = E - 1075;
    }
}

/* The first SIG digits of x (> 0, finite) as an integer in [10^(SIG-1),
 * 10^SIG), rounded half to even exactly as printf does, and the decimal
 * exponent of the first digit. */
static unsigned long long exact_digits(double x, int *e_out)
{
    uint64_t mant;
    int e2;
    decompose(x, &mant, &e2);
    int be;
    pm_frexp(x, &be);
    int e = (int)pm_floor((be - 1) * 0.30102999566398119521); /* estimate */
    const unsigned long long lo = 10000000000000ull, hi = 100000000000000ull; /* 10^13, 10^14 */
    for (;;)
    {
        int k = SIG - 1 - e;
        big_t num, den, t;
        big_set(&num, mant);
        big_set(&den, 1);
        if (e2 >= 0)
            big_shl(&num, e2);
        else
            big_shl(&den, -e2);
        if (k >= 0)
            big_mul_pow10(&num, k);
        else
            big_mul_pow10(&den, -k);
        /* q = floor(num / den), from the double estimate, then corrected */
        double m = scale10(x, k);
        unsigned long long q = m < 1.8e19 ? (unsigned long long)pm_floor(m) : hi * 10;
        big_mul_u64(&t, &den, q);
        while (q && big_cmp(&t, &num) > 0)
        {
            q--;
            big_sub(&t, &den);
        }
        big_t r = num;
        big_sub(&r, &t);
        while (big_cmp(&r, &den) >= 0)
        {
            q++;
            big_sub(&r, &den);
        }
        if (q >= hi)
        {
            e++;
            continue;
        }
        if (q < lo)
        {
            e--;
            continue;
        }
        big_shl(&r, 1); /* compare the remainder with half of den */
        int c = big_cmp(&r, &den);
        if (c > 0 || (c == 0 && (q & 1)))
            q++;
        if (q == hi)
        {
            q = lo;
            e++;
        }
        *e_out = e;
        return q;
    }
}

/* Compare dec = d * 10^p with the midpoint between two adjacent doubles
 * a < b (both finite, >= 0; b may be 2^1024 for "infinity"). */
static int cmp_mid(uint64_t d, int p, uint64_t ma, int ea, uint64_t mb, int eb)
{
    int em = ea < eb ? ea : eb;
    big_t L, R, B;
    big_set(&R, ma);
    big_shl(&R, ea - em);
    big_set(&B, mb);
    big_shl(&B, eb - em);
    big_add(&R, &B); /* midpoint = R * 2^(em - 1) */
    int f = em - 1;
    big_set(&L, d);
    if (p >= 0)
        big_mul_pow10(&L, p);
    else
        big_mul_pow10(&R, -p);
    if (f >= 0)
        big_shl(&R, f);
    else
        big_shl(&L, -f);
    return big_cmp(&L, &R);
}

static void parts(uint64_t u, uint64_t *m, int *e)
{
    if (u == 0x7ff0000000000000ull)
    {
        *m = 1ull << 52; /* "infinity" as 2^1024 for the midpoint */
        *e = 972;
        return;
    }
    decompose(from_bits(u), m, e);
    if (u == 0)
    {
        *m = 0;
        *e = -1074;
    }
}

/* The double nearest to d * 10^p (d > 0), ties to even, starting from an
 * estimate within a few ulp. */
static double nearest(uint64_t d, int p, double est)
{
    uint64_t u = bits(est);
    for (int guard = 0; guard < 64; guard++)
    {
        uint64_t m, mn;
        int e, en;
        parts(u, &m, &e);
        if (u < 0x7ff0000000000000ull)
        {
            parts(u + 1, &mn, &en);
            int c = cmp_mid(d, p, m, e, mn, en);
            if (c > 0 || (c == 0 && (u & 1)))
            {
                u++;
                continue;
            }
        }
        if (u > 0)
        {
            parts(u - 1, &mn, &en);
            int c = cmp_mid(d, p, mn, en, m, e);
            if (c < 0 || (c == 0 && (u & 1)))
            {
                u--;
                continue;
            }
        }
        break;
    }
    return from_bits(u);
}


int pm_fmt_number(char *b, int sz, double x)
{
    int n = 0;
    if (bits(x) >> 63)
    {
        n = put(b, sz, n, '-');
        x = -x;
    }
    if (is_nan(x) || is_inf(x))
    {
        const char *s = is_nan(x) ? "nan" : "inf";
        while (*s)
            n = put(b, sz, n, *s++);
        return finish(b, sz, n);
    }
    if (x == 0)
        return finish(b, sz, put(b, sz, n, '0'));

    int e;
    unsigned long long q = exact_digits(x, &e);
    char dig[SIG + 1];
    unsigned long long u = q;
    for (int i = SIG - 1; i >= 0; i--)
    {
        dig[i] = (char)('0' + (int)(u % 10));
        u /= 10;
    }
    int nd = SIG;
    while (nd > 1 && dig[nd - 1] == '0')
        nd--;

    if (e < -4 || e >= SIG)
    {
        /* d.ddde+XX */
        n = put(b, sz, n, dig[0]);
        if (nd > 1)
        {
            n = put(b, sz, n, '.');
            for (int i = 1; i < nd; i++)
                n = put(b, sz, n, dig[i]);
        }
        n = put(b, sz, n, 'e');
        n = put(b, sz, n, e < 0 ? '-' : '+');
        int ae = e < 0 ? -e : e;
        if (ae >= 100)
            n = put(b, sz, n, (char)('0' + ae / 100));
        n = put(b, sz, n, (char)('0' + (ae / 10) % 10));
        n = put(b, sz, n, (char)('0' + ae % 10));
    }
    else if (e >= 0)
    {
        for (int i = 0; i <= e; i++)
            n = put(b, sz, n, i < nd ? dig[i] : '0');
        if (nd > e + 1)
        {
            n = put(b, sz, n, '.');
            for (int i = e + 1; i < nd; i++)
                n = put(b, sz, n, dig[i]);
        }
    }
    else
    {
        n = put(b, sz, n, '0');
        n = put(b, sz, n, '.');
        for (int i = 0; i < -e - 1; i++)
            n = put(b, sz, n, '0');
        for (int i = 0; i < nd; i++)
            n = put(b, sz, n, dig[i]);
    }
    return finish(b, sz, n);
}

static int is_space(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
static int is_dig(int c) { return c >= '0' && c <= '9'; }

/* Decimal floating-point text -> double, correctly rounded for up to 19
 * significant digits (more are truncated). No hex, inf or nan: Lua rejects
 * those before calling, or handles hex itself. */
double pm_strtod(const char *s, char **endptr)
{
    const char *p = s;
    while (is_space(*p))
        p++;
    int neg = 0;
    if (*p == '+' || *p == '-')
        neg = *p++ == '-';
    unsigned long long mant = 0;
    int nsig = 0, exp10 = 0, any = 0;
    while (is_dig(*p))
    {
        any = 1;
        if (nsig < 19)
        {
            if (mant || *p != '0')
            {
                mant = mant * 10 + (unsigned)(*p - '0');
                nsig++;
            }
        }
        else
            exp10++;
        p++;
    }
    if (*p == '.')
    {
        p++;
        while (is_dig(*p))
        {
            any = 1;
            if (nsig < 19)
            {
                if (mant || *p != '0')
                {
                    mant = mant * 10 + (unsigned)(*p - '0');
                    nsig++;
                }
                exp10--;
            }
            p++;
        }
    }
    if (!any)
    {
        if (endptr)
            *endptr = (char *)s;
        return 0.0;
    }
    if (*p == 'e' || *p == 'E')
    {
        const char *q = p + 1;
        int eneg = 0, ev = 0;
        if (*q == '+' || *q == '-')
            eneg = *q++ == '-';
        if (is_dig(*q))
        {
            while (is_dig(*q))
            {
                if (ev < 100000)
                    ev = ev * 10 + (*q - '0');
                q++;
            }
            exp10 += eneg ? -ev : ev;
            p = q;
        }
    }
    if (endptr)
        *endptr = (char *)p;
    double v = (double)mant; /* correctly rounded conversion */
    if (mant && exp10)
    {
        if (exp10 + 19 < -343) /* below half the smallest subnormal */
            v = 0.0;
        else if (exp10 > 309)
            v = make_inf();
        else if (mant <= (1ull << 53) && exp10 >= -22 && exp10 <= 22)
            v = exp10 > 0 ? v * p10[exp10] : v / p10[-exp10]; /* both exact: one rounding */
        else
        {
            double est = exp10 < -300 ? scale10(scale10(v, -300), exp10 + 300) : scale10(v, exp10);
            v = nearest(mant, exp10, est);
        }
    }
    return neg ? -v : v;
}
