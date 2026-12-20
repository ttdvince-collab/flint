#pragma once

float sqrtf(float x);
float fabsf(float x);
float floorf(float x);
float ceilf(float x);
float roundf(float x);
float fmodf(float x, float y);
float sinf(float x);
float cosf(float x);
float tanf(float x);
float atan2f(float y, float x);
float acosf(float x);
double sqrt(double x);
double fabs(double x);
double pow(double x, double y);
double exp(double x);
double log(double x);

#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
