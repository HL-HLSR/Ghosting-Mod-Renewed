// Compatibility wrappers for glibc < 2.31 __*_finite math symbols
// referenced by Valve's prebuilt 2013 Source SDK static libraries (.a).
#include <math.h>

double __acos_finite(double x) { return acos(x); }
float  __acosf_finite(float x) { return acosf(x); }
double __asin_finite(double x) { return asin(x); }
float  __asinf_finite(float x) { return asinf(x); }
double __atan2_finite(double y, double x) { return atan2(y, x); }
float  __atan2f_finite(float y, float x) { return atan2f(y, x); }
double __exp_finite(double x) { return exp(x); }
float  __expf_finite(float x) { return expf(x); }
double __exp2_finite(double x) { return exp2(x); }
float  __exp2f_finite(float x) { return exp2f(x); }
double __log_finite(double x) { return log(x); }
float  __logf_finite(float x) { return logf(x); }
double __log10_finite(double x) { return log10(x); }
float  __log10f_finite(float x) { return log10f(x); }
double __log2_finite(double x) { return log2(x); }
float  __log2f_finite(float x) { return log2f(x); }
double __pow_finite(double x, double y) { return pow(x, y); }
float  __powf_finite(float x, float y) { return powf(x, y); }
double __sinh_finite(double x) { return sinh(x); }
float  __sinhf_finite(float x) { return sinhf(x); }
double __cosh_finite(double x) { return cosh(x); }
float  __coshf_finite(float x) { return coshf(x); }
double __fmod_finite(double x, double y) { return fmod(x, y); }
float  __fmodf_finite(float x, float y) { return fmodf(x, y); }
double __hypot_finite(double x, double y) { return hypot(x, y); }
float  __hypotf_finite(float x, float y) { return hypotf(x, y); }
double __sqrt_finite(double x) { return sqrt(x); }
float  __sqrtf_finite(float x) { return sqrtf(x); }
