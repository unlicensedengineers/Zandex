/* mlibc has no j1() (the Bessel function of the first kind, order 1), which
 * libplacebo's jinc filter calls: the rational approximations of Numerical
 * Recipes' bessj1 (error below 1e-8), as tools/ffmpeg-port's swscale fix.
 * Force-included into libplacebo's build by tools/build-mpv.sh. */
#include <math.h>
static inline double zandex_j1(double x)
{
    double ax = fabs(x);
    if (ax < 8.0) {
        double y = x * x;
        double a = x * (72362614232.0 + y * (-7895059235.0 + y * (242396853.1 +
                   y * (-2972611.439 + y * (15704.48260 + y * -30.16036606)))));
        double b = 144725228442.0 + y * (2300535178.0 + y * (18583304.74 +
                   y * (99447.43394 + y * (376.9991397 + y))));
        return a / b;
    } else {
        double z = 8.0 / ax, y = z * z, xx = ax - 2.356194491;
        double a = 1.0 + y * (0.183105e-2 + y * (-0.3516396496e-4 +
                   y * (0.2457520174e-5 + y * -0.240337019e-6)));
        double b = 0.04687499995 + y * (-0.2002690873e-3 + y * (0.8449199096e-5 +
                   y * (-0.88228987e-6 + y * 0.105787412e-6)));
        double r = sqrt(0.636619772 / ax) * (cos(xx) * a - z * sin(xx) * b);
        return x < 0.0 ? -r : r;
    }
}
#define j1 zandex_j1
