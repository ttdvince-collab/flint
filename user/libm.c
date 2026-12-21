#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define LOG2E_L 1.44269504088896340735992468100189214L
#define LN2_L 0.693147180559945309417232121458176568L
#define LOG10_2_L 0.301029995663981195213738894724493027L

static uint64_t bits_of(double x)
{
    uint64_t bits;
    __builtin_memcpy(&bits, &x, 8);
    return bits;
}

static double from_bits(uint64_t bits)
{
    double x;
    __builtin_memcpy(&x, &bits, 8);
    return x;
}

static long double x87_log2(long double x)
{
    long double result;
    __asm__("fyl2x" : "=t"(result) : "0"(x), "u"(1.0L) : "st(1)");
    return result;
}

static long double x87_log2p1(long double x)
{
    long double result;
    __asm__("fyl2xp1" : "=t"(result) : "0"(x), "u"(1.0L) : "st(1)");
    return result;
}

static long double x87_f2xm1(long double x)
{
    __asm__("f2xm1" : "+t"(x));
    return x;
}

static long double x87_rint(long double x)
{
    __asm__("frndint" : "+t"(x));
    return x;
}

static long double x87_sqrt(long double x)
{
    __asm__("fsqrt" : "+t"(x));
    return x;
}

static long double x87_atan2(long double y, long double x)
{
    long double result;
    __asm__("fpatan" : "=t"(result) : "0"(x), "u"(y) : "st(1)");
    return result;
}

static long double x87_fmod(long double x, long double y)
{
    long double result;
    __asm__("1: fprem\n fnstsw %%ax\n testb $4, %%ah\n jnz 1b" : "=t"(result) : "0"(x), "u"(y) : "ax", "cc");
    return result;
}

static long double x87_sin(long double x)
{
    __asm__("fsin" : "+t"(x));
    return x;
}

static long double x87_cos(long double x)
{
    __asm__("fcos" : "+t"(x));
    return x;
}

static long double reduce_angle(long double x)
{
    if (x > 1e15L || x < -1e15L)
        return x87_fmod(x, 6.28318530717958647692528676655900577L);
    return x;
}

double scalbn(double x, int n)
{
    if (n > 1023) {
        x *= 0x1p1023;
        n -= 1023;
        if (n > 1023) {
            x *= 0x1p1023;
            n -= 1023;
            if (n > 1023)
                n = 1023;
        }
    } else if (n < -1022) {
        x *= 0x1p-1022 * 0x1p53;
        n += 1022 - 53;
        if (n < -1022) {
            x *= 0x1p-1022 * 0x1p53;
            n += 1022 - 53;
            if (n < -1022)
                n = -1022;
        }
    }
    return x * from_bits((uint64_t)(0x3ff + n) << 52);
}

double ldexp(double x, int n)
{
    return scalbn(x, n);
}

static long double exp2_long(long double x)
{
    if (x != x)
        return x;
    if (x > 1100)
        return __builtin_infl();
    if (x < -1100)
        return 0;
    long double whole = x87_rint(x);
    long double fraction = x87_f2xm1(x - whole) + 1;
    long double result;
    __asm__("fscale" : "=t"(result) : "0"(fraction), "u"(whole));
    return result;
}

double exp2(double x)
{
    return (double)exp2_long(x);
}

double exp(double x)
{
    return (double)exp2_long((long double)x * LOG2E_L);
}

double expm1(double x)
{
    if (x == 0)
        return x;
    long double t = (long double)x * LOG2E_L;
    if (t > -1 && t < 1)
        return (double)x87_f2xm1(t);
    return (double)(exp2_long(t) - 1);
}

double log2(double x)
{
    if (x != x || x < 0)
        return NAN;
    if (x == 0)
        return -INFINITY;
    if (isinf(x))
        return x;
    return (double)x87_log2(x);
}

double log(double x)
{
    if (x != x || x < 0)
        return NAN;
    if (x == 0)
        return -INFINITY;
    if (isinf(x))
        return x;
    return (double)(x87_log2(x) * LN2_L);
}

double log10(double x)
{
    if (x != x || x < 0)
        return NAN;
    if (x == 0)
        return -INFINITY;
    if (isinf(x))
        return x;
    return (double)(x87_log2(x) * LOG10_2_L);
}

double log1p(double x)
{
    if (x != x || x < -1)
        return NAN;
    if (x == -1)
        return -INFINITY;
    if (isinf(x))
        return x;
    if (x == 0)
        return x;
    if (x > -0.29 && x < 0.29)
        return (double)(x87_log2p1(x) * LN2_L);
    return (double)(x87_log2(1.0L + x) * LN2_L);
}

double trunc(double x)
{
    uint64_t bits = bits_of(x);
    int exponent = (int)((bits >> 52) & 0x7ff) - 1023;
    if (exponent >= 52)
        return x;
    if (exponent < 0)
        return from_bits(bits & 0x8000000000000000ULL);
    return from_bits(bits & ~(0x000fffffffffffffULL >> exponent));
}

double floor(double x)
{
    double t = trunc(x);
    return t > x ? t - 1 : t;
}

double ceil(double x)
{
    double t = trunc(x);
    return t < x ? t + 1 : t;
}

double round(double x)
{
    double t = trunc(x);
    double diff = x - t;
    if (diff >= 0.5)
        return t + 1;
    if (diff <= -0.5)
        return t - 1;
    return t;
}

double rint(double x)
{
    if (!(fabs(x) < 0x1p52))
        return x;
    volatile double big = x < 0 ? -0x1p52 : 0x1p52;
    double result = (x + big) - big;
    return result == 0 ? copysign(0, x) : result;
}

double nearbyint(double x)
{
    return rint(x);
}

long lrint(double x)
{
    return (long)rint(x);
}

long long llrint(double x)
{
    return (long long)rint(x);
}

double copysign(double x, double y)
{
    return from_bits((bits_of(x) & 0x7fffffffffffffffULL) | (bits_of(y) & 0x8000000000000000ULL));
}

double fmod(double x, double y)
{
    if (x != x || y != y || isinf(x) || y == 0)
        return NAN;
    if (isinf(y) || x == 0)
        return x;
    double result = (double)x87_fmod(x, y);
    return result == 0 ? copysign(0, x) : result;
}

double sin(double x)
{
    if (!isfinite(x))
        return NAN;
    if (x == 0)
        return x;
    return (double)x87_sin(reduce_angle(x));
}

double cos(double x)
{
    if (!isfinite(x))
        return NAN;
    return (double)x87_cos(reduce_angle(x));
}

double tan(double x)
{
    if (!isfinite(x))
        return NAN;
    if (x == 0)
        return x;
    long double r = reduce_angle(x);
    return (double)(x87_sin(r) / x87_cos(r));
}

double atan2(double y, double x)
{
    if (x != x || y != y)
        return NAN;
    if (isinf(x) || isinf(y)) {
        double ax = isinf(x) ? copysign(1, x) : 0;
        double ay = isinf(y) ? copysign(1, y) : 0;
        if (isinf(x) && isinf(y))
            return copysign(ax > 0 ? M_PI / 4 : 3 * M_PI / 4, y);
        if (isinf(y))
            return copysign(M_PI / 2, y);
        return ax > 0 ? copysign(0, y) : copysign(M_PI, y);
        (void)ay;
    }
    return (double)x87_atan2(y, x);
}

double atan(double x)
{
    if (x != x)
        return x;
    if (isinf(x))
        return copysign(M_PI / 2, x);
    if (x == 0)
        return x;
    return (double)x87_atan2(x, 1.0L);
}

double asin(double x)
{
    if (x != x || x > 1 || x < -1)
        return NAN;
    if (x == 0)
        return x;
    return (double)x87_atan2(x, x87_sqrt((1.0L - x) * (1.0L + x)));
}

double acos(double x)
{
    if (x != x || x > 1 || x < -1)
        return NAN;
    return (double)x87_atan2(x87_sqrt((1.0L - x) * (1.0L + x)), x);
}

double sinh(double x)
{
    if (x != x || isinf(x) || x == 0)
        return x;
    if (fabs(x) < 1) {
        long double e = expm1(x);
        return (double)((e + e / (e + 1)) / 2);
    }
    long double e = exp2_long((long double)x * LOG2E_L);
    return (double)((e - 1 / e) / 2);
}

double cosh(double x)
{
    if (x != x)
        return x;
    if (isinf(x))
        return INFINITY;
    long double e = exp2_long((long double)fabs(x) * LOG2E_L);
    return (double)((e + 1 / e) / 2);
}

double tanh(double x)
{
    if (x != x || x == 0)
        return x;
    if (x > 22)
        return 1;
    if (x < -22)
        return -1;
    long double e = expm1(2 * x);
    return (double)(e / (e + 2));
}

double asinh(double x)
{
    if (x != x || isinf(x) || x == 0)
        return x;
    long double a = fabs(x);
    long double result = a > 1e9 ? x87_log2(a) * LN2_L + LN2_L : x87_log2(a + x87_sqrt(a * a + 1)) * LN2_L;
    if (a < 0.25)
        result = log1p((double)(a + a * a / (1 + x87_sqrt(1 + a * a))));
    return (double)(x < 0 ? -result : result);
}

double acosh(double x)
{
    if (x != x || x < 1)
        return NAN;
    if (isinf(x))
        return x;
    if (x > 1e9)
        return (double)(x87_log2(x) * LN2_L + LN2_L);
    long double t = (long double)x - 1;
    return log1p((double)(t + x87_sqrt(t * t + 2 * t)));
}

double atanh(double x)
{
    if (x != x || x > 1 || x < -1)
        return NAN;
    if (x == 1)
        return INFINITY;
    if (x == -1)
        return -INFINITY;
    if (x == 0)
        return x;
    return 0.5 * log1p(2 * x / (1 - x));
}

double cbrt(double x)
{
    if (x != x || isinf(x) || x == 0)
        return x;
    long double a = fabs(x);
    long double r = exp2_long(x87_log2(a) / 3);
    r = r - (r * r * r - a) / (3 * r * r);
    return (double)(x < 0 ? -r : r);
}

double hypot(double x, double y)
{
    if (isinf(x) || isinf(y))
        return INFINITY;
    if (x != x || y != y)
        return NAN;
    long double lx = x, ly = y;
    return (double)x87_sqrt(lx * lx + ly * ly);
}

static bool is_integer(double y)
{
    return isfinite(y) && trunc(y) == y;
}

static bool is_odd_integer(double y)
{
    return is_integer(y) && fabs(y) < 0x1p53 && fmod(y, 2) != 0;
}

double pow(double x, double y)
{
    if (y == 0)
        return 1;
    if (x != x || y != y)
        return NAN;
    if (x == 1)
        return 1;
    if (isinf(y)) {
        double ax = fabs(x);
        if (ax == 1)
            return 1;
        return (ax > 1) == (y > 0) ? INFINITY : 0;
    }
    if (x == 0) {
        if (y > 0)
            return is_odd_integer(y) ? x : 0;
        return is_odd_integer(y) ? copysign(INFINITY, x) : INFINITY;
    }
    if (isinf(x)) {
        if (x > 0)
            return y > 0 ? INFINITY : 0;
        if (y > 0)
            return is_odd_integer(y) ? -INFINITY : INFINITY;
        return is_odd_integer(y) ? -0.0 : 0;
    }
    bool negate = false;
    if (x < 0) {
        if (!is_integer(y))
            return NAN;
        negate = is_odd_integer(y);
        x = -x;
    }
    long double result;
    if (is_integer(y) && fabs(y) <= 64) {
        long double base = x;
        long long n = (long long)fabs(y);
        result = 1;
        while (n) {
            if (n & 1)
                result *= base;
            base *= base;
            n >>= 1;
        }
        if (y < 0)
            result = 1 / result;
    } else {
        result = exp2_long((long double)y * x87_log2(x));
    }
    double out = (double)result;
    return negate ? -out : out;
}

double fmin(double x, double y)
{
    if (x != x)
        return y;
    if (y != y)
        return x;
    return x < y ? x : y;
}

double fmax(double x, double y)
{
    if (x != x)
        return y;
    if (y != y)
        return x;
    return x > y ? x : y;
}

double frexp(double x, int *exponent)
{
    uint64_t bits = bits_of(x);
    int e = (int)((bits >> 52) & 0x7ff);
    if (e == 0) {
        if (x == 0) {
            *exponent = 0;
            return x;
        }
        x *= 0x1p64;
        double result = frexp(x, exponent);
        *exponent -= 64;
        return result;
    }
    if (e == 0x7ff) {
        *exponent = 0;
        return x;
    }
    *exponent = e - 1022;
    return from_bits((bits & 0x800fffffffffffffULL) | 0x3fe0000000000000ULL);
}

double modf(double x, double *whole)
{
    double t = trunc(x);
    *whole = t;
    if (isinf(x))
        return copysign(0, x);
    return copysign(x - t, x);
}

double nextafter(double x, double y)
{
    if (x != x || y != y)
        return x + y;
    if (x == y)
        return y;
    if (x == 0)
        return copysign(from_bits(1), y);
    uint64_t bits = bits_of(x);
    if ((y > x) == (x > 0))
        bits++;
    else
        bits--;
    return from_bits(bits);
}
