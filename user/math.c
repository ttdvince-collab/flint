#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define PI 3.14159265358979323846
#define LN2 0.69314718055994530942
#define SQRT2 1.41421356237309504880

double fabs(double x)
{
    return x < 0 ? -x : x;
}

float fabsf(float x)
{
    return x < 0 ? -x : x;
}

double sqrt(double x)
{
    double result;
    __asm__("sqrtsd %1, %0" : "=x"(result) : "x"(x));
    return result;
}

float sqrtf(float x)
{
    float result;
    __asm__("sqrtss %1, %0" : "=x"(result) : "x"(x));
    return result;
}

static double whole(double x)
{
    return fabs(x) >= 4503599627370496.0 ? x : (double)(long long)x;
}

float floorf(float x)
{
    double t = whole(x);
    return (float)(t > x ? t - 1 : t);
}

float ceilf(float x)
{
    double t = whole(x);
    return (float)(t < x ? t + 1 : t);
}

float roundf(float x)
{
    return x < 0 ? -floorf(-x + 0.5f) : floorf(x + 0.5f);
}

float fmodf(float x, float y)
{
    if (y == 0)
        return 0;
    return (float)(x - whole((double)x / y) * y);
}

static double reduce(double x)
{
    x -= whole(x / (2 * PI)) * 2 * PI;
    if (x > PI)
        x -= 2 * PI;
    if (x < -PI)
        x += 2 * PI;
    return x;
}

static double sine(double x)
{
    if (x > PI / 2)
        x = PI - x;
    if (x < -PI / 2)
        x = -PI - x;
    double x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110 * (1 - x2 / 156))))));
}

float sinf(float x)
{
    return (float)sine(reduce(x));
}

float cosf(float x)
{
    return (float)sine(reduce((double)x + PI / 2));
}

float tanf(float x)
{
    double angle = reduce(x);
    return (float)(sine(angle) / sine(reduce(angle + PI / 2)));
}

static double arctan(double x)
{
    bool negative = x < 0;
    x = negative ? -x : x;
    bool inverted = x > 1;
    x = inverted ? 1 / x : x;
    x = x / (1 + sqrt(1 + x * x));
    x = x / (1 + sqrt(1 + x * x));
    double x2 = x * x;
    double result = x * (1 - x2 * (1.0 / 3 - x2 * (1.0 / 5 - x2 * (1.0 / 7 - x2 * (1.0 / 9 - x2 / 11)))));
    result *= 4;
    result = inverted ? PI / 2 - result : result;
    return negative ? -result : result;
}

float atan2f(float y, float x)
{
    if (x > 0)
        return (float)arctan((double)y / x);
    if (x < 0)
        return (float)(arctan((double)y / x) + (y >= 0 ? PI : -PI));
    return y > 0 ? (float)(PI / 2) : y < 0 ? (float)(-PI / 2) : 0;
}

float acosf(float x)
{
    if (x >= 1)
        return 0;
    if (x <= -1)
        return (float)PI;
    return atan2f(sqrtf(1 - x * x), x);
}
