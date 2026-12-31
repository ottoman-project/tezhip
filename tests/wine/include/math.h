#pragma once
double fabs(double); float fabsf(float); double floor(double); float floorf(float);
double sqrt(double); float sqrtf(float); double pow(double, double); float powf(float, float);
double sin(double); float sinf(float); double cos(double); float cosf(float);
double exp2(double); double log2(double); float exp2f(float); float log2f(float);
double round(double); float roundf(float); long lround(double); long lroundf(float);
double ldexp(double, int);
static inline float ldexpf(float x, int e) { return (float)ldexp(x, e); }
 float fmaxf(float, float); float fminf(float, float);
#define fabsf(x) __builtin_fabsf(x)
#define NAN __builtin_nanf("")
#define INFINITY __builtin_inff()
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
float expf(float); float acosf(float);
static inline long lrintf(float x) { return __builtin_ia32_cvtss2si((__attribute__((vector_size(16))) float){x}); }
#define M_PI 3.14159265358979323846
