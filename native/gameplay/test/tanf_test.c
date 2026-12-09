/* Checks for native/compilefix/func_00591804.c (armcc libm tanf, issue #69): every quadrant
 * returns a value (the Ghidra text called a null "saved lr" in the odd quadrants), close to the
 * host tanf (the original's polynomial is within a few ulp), with the special cases of the ARM
 * code (NaN, +-inf -> EDOM and NaN, tiny -> x). Large arguments go through a long-double
 * stand-in for the Payne-Hanek reducer 005919C4 (the native/robust one reads a ROM table). */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

float func_00591804(float x);
static int fails, nerrno, last_err;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
void func_00100986(int32_t err) { nerrno++; last_err = err; }
/* stand-in for the Payne-Hanek reducer 005919C4 (native/robust; its 2/pi table is ROM data):
 * *q = quadrant, returns x - q * pi/2 in long double; inf/NaN -> *q = -1, x */
static int nreduce;
float func_005919C4(uint32_t *q, uint32_t xbits) {
    float x; memcpy(&x, &xbits, 4);
    nreduce++;
    if (!isfinite(x)) { *q = 0xFFFFFFFFu; return x; }
    const long double half_pi = 1.570796326794896619231321691639751442L;
    long double n = nearbyintl((long double)x / half_pi);
    *q = (uint32_t)((long long)n & 3);
    return (float)((long double)x - n * half_pi);
}

static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
/* distance in ulps between two finite floats of the same sign */
static uint32_t ulps(float a, float b) {
    int32_t ia = (int32_t)bits(a), ib = (int32_t)bits(b);
    if ((ia < 0) != (ib < 0)) return (a == b) ? 0 : 0xFFFFFFFFu;
    return ia > ib ? (uint32_t)(ia - ib) : (uint32_t)(ib - ia);
}
/* relative error against the double-precision tan (tanf near a pole is ill-conditioned) */
static int close_to(float x, float got) {
    double want = tan((double)x);
    if (!isfinite(got)) return 0;
    double err = fabs((double)got - want), mag = fabs(want);
    return err <= 4e-6 * (mag > 1e-30 ? mag : 1e-30) || ulps(got, (float)want) <= 4;
}

int main(void) {
    /* odd quadrants (the crash): (pi/4, 3pi/4) mod pi, both signs, small and reduced ranges */
    const float odd[] = { 0.8f, 1.0f, 1.2f, 1.5f, 2.0f, 2.3f, -0.9f, -1.3f, -2.2f, 4.0f, 5.0f,
                          -4.5f, 100.6f, 1000.3f, 12000.9f };
    for (unsigned i = 0; i < sizeof odd / sizeof odd[0]; i++) {
        float r = func_00591804(odd[i]);
        if (!close_to(odd[i], r)) printf("  odd x=%g got %.9g want %.9g\n", odd[i], r, tan(odd[i]));
        CHECK(close_to(odd[i], r));
    }
    /* even quadrants and the Payne-Hanek range */
    const float even[] = { 0.001f, 0.1f, 0.5f, 0.78f, -0.6f, 3.0f, -3.1f, 6.0f, 20000.0f, -98765.4f, 1e6f };
    for (unsigned i = 0; i < sizeof even / sizeof even[0]; i++) {
        float r = func_00591804(even[i]);
        if (!close_to(even[i], r)) printf("  even x=%g got %.9g want %.9g\n", even[i], r, tan(even[i]));
        CHECK(close_to(even[i], r));
    }
    /* sweep: half field-of-view angles of a projection, 1..179 degrees */
    for (int deg = 1; deg < 180; deg++) {
        float x = (float)deg * 0.017453292f * 0.5f;
        CHECK(close_to(x, func_00591804(x)));
    }
    CHECK(nreduce >= 3);   /* 20000, -98765.4, 1e6 took the large-argument path */
    /* tiny: x itself, no errno */
    CHECK(bits(func_00591804(1e-9f)) == bits(1e-9f) && bits(func_00591804(-0.0f)) == bits(-0.0f));
    CHECK(bits(func_00591804(1e-40f)) == bits(1e-40f) && nerrno == 0);
    /* NaN in -> NaN out, no errno; +-inf -> EDOM (1) and NaN */
    CHECK(isnan(func_00591804(NAN)) && nerrno == 0);
    CHECK(isnan(func_00591804(INFINITY)) && nerrno == 1 && last_err == 1);
    CHECK(isnan(func_00591804(-INFINITY)) && nerrno == 2);

    printf("tanf_test: %s (%d failures)\n", fails ? "FAILED" : "ok", fails);
    return fails != 0;
}
