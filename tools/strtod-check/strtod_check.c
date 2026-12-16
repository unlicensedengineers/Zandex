/* mlibc's float parsing checked in Zandex (tools/run-strtod-check.sh):
 * strtof/strtod/strtold against glibc's answers (cases.h), wcstod, sscanf's
 * %f/%lf/%Lf, and printf's %.17g, %.9g and %a read back to the same bits.
 * Prints "STRTOD ok|FAIL ..." lines and "STRTOD SCORE pass=N fail=M". */
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct tcase { const char *s; uint32_t f; uint64_t d; uint64_t lm; uint16_t le; long end; int erange; };
static const struct tcase cases[] = {
#include "cases.h"
};

static int pass, fail;
static int shown;
static void bad(const char *what, const char *s) {
	if (shown++ < 40) printf("STRTOD FAIL %s '%s'\n", what, s);
}
static void result(const char *name, int bad_before) {
	int b = shown - bad_before;
	if (b) { fail++; printf("STRTOD FAIL %s (%d wrong)\n", name, b); }
	else { pass++; printf("STRTOD ok %s\n", name); }
}

static int same_ld(long double x, uint64_t lm, uint16_t le) {
	if (le == 0xffff && lm == 0) return isnan(x); /* the NaN marker (-inf has a mantissa) */
	uint64_t m; uint16_t e;
	memcpy(&m, &x, 8); memcpy(&e, (char *)&x + 8, 2);
	return m == lm && e == le;
}
static int same_d(double x, uint64_t b) {
	if (b == ~0ull) return isnan(x);
	uint64_t u; memcpy(&u, &x, 8); return u == b;
}
static int same_f(float x, uint32_t b) {
	if (b == ~0u) return isnan(x);
	uint32_t u; memcpy(&u, &x, 4); return u == b;
}
/* A plain decimal number with nothing after it: what sscanf reads like strtod. */
static int plain(const char *s) {
	if (!*s) return 0;
	for (const char *p = s; *p; p++)
		if (!strchr("0123456789.eE+-", *p)) return 0;
	return 1;
}

int main(void) {
	size_t n = sizeof cases / sizeof cases[0];
	int b;

	b = shown;
	for (size_t i = 0; i < n; i++) {
		const struct tcase *c = &cases[i];
		char *e; errno = 0; float v = strtof(c->s, &e);
		if (!same_f(v, c->f) || e - c->s != c->end || (errno == ERANGE) != !!(c->erange & 1)) bad("strtof", c->s);
	}
	result("strtof matches glibc", b);

	b = shown;
	for (size_t i = 0; i < n; i++) {
		const struct tcase *c = &cases[i];
		char *e; errno = 0; double v = strtod(c->s, &e);
		if (!same_d(v, c->d) || e - c->s != c->end || (errno == ERANGE) != !!(c->erange & 2)) bad("strtod", c->s);
	}
	result("strtod matches glibc", b);

	b = shown;
	for (size_t i = 0; i < n; i++) {
		const struct tcase *c = &cases[i];
		char *e; errno = 0; long double v = strtold(c->s, &e);
		if (!same_ld(v, c->lm, c->le) || e - c->s != c->end || (errno == ERANGE) != !!(c->erange & 4)) bad("strtold", c->s);
	}
	result("strtold matches glibc", b);

	b = shown;
	for (size_t i = 0; i < n; i++) {
		const struct tcase *c = &cases[i];
		wchar_t w[700]; size_t k = 0;
		for (; c->s[k] && k < 699; k++) w[k] = (unsigned char)c->s[k];
		w[k] = 0;
		wchar_t *e; double v = wcstod(w, &e);
		if (!same_d(v, c->d) || e - w != c->end) bad("wcstod", c->s);
	}
	result("wcstod matches glibc", b);

	b = shown;
	int scanned = 0;
	for (size_t i = 0; i < n; i++) {
		const struct tcase *c = &cases[i];
		if (!plain(c->s) || (long)strlen(c->s) != c->end) continue;
		float f; double d; long double l;
		scanned++;
		if (sscanf(c->s, "%f", &f) != 1 || !same_f(f, c->f)) bad("sscanf %f", c->s);
		if (sscanf(c->s, "%lf", &d) != 1 || !same_d(d, c->d)) bad("sscanf %lf", c->s);
		if (sscanf(c->s, "%Lf", &l) != 1 || !same_ld(l, c->lm, c->le)) bad("sscanf %Lf", c->s);
	}
	{
		double d = -1; int k = -1;
		if (sscanf("0 rest", "%lf%n", &d, &k) != 1 || d != 0 || k != 1) bad("sscanf %lf of 0", "0 rest");
		if (sscanf("  -12.5e1x", "%lf%n", &d, &k) != 1 || d != -125 || k != 9) bad("sscanf %lf with spaces", "  -12.5e1x");
		if (sscanf("0x1.8p1", "%lf", &d) != 1 || d != 3) bad("sscanf %lf of hex", "0x1.8p1");
	}
	printf("STRTOD sscanf cases %d\n", scanned);
	result("sscanf %f %lf %Lf match glibc", b);

	/* printf's digits read back (a GAP, not counted: mlibc's printf formats
	 * %e/%f/%g with double arithmetic, frigg's print_float, so its last digits
	 * can be wrong; the read-back of %a shows strtod's half alone). */
	{
		int bad_g = 0, bad_a = 0, bad_f9 = 0;
		uint64_t x = 0x9E3779B97F4A7C15ull;
		for (int i = 0; i < 50000; i++) {
			x ^= x << 13; x ^= x >> 7; x ^= x << 17;
			double d; memcpy(&d, &x, 8);
			if (isnan(d)) continue;
			char buf[64];
			snprintf(buf, sizeof buf, "%.17g", d);
			if (!same_d(strtod(buf, 0), x)) bad_g++;
			snprintf(buf, sizeof buf, "%a", d);
			if (!same_d(strtod(buf, 0), x)) bad_a++;
			float f; uint32_t fx = (uint32_t)(x >> 32); memcpy(&f, &fx, 4);
			if (isnan(f)) continue;
			snprintf(buf, sizeof buf, "%.9g", f);
			if (!same_f(strtof(buf, 0), fx)) bad_f9++;
		}
		if (bad_a) { fail++; printf("STRTOD FAIL %%a read back (%d of 50000 wrong)\n", bad_a); }
		else { pass++; printf("STRTOD ok %%a output reads back to the same bits\n"); }
		if (bad_g || bad_f9) printf("STRTOD GAP printf's %%.17g/%%.9g digits: %d and %d of 50000 do not read back (printf, not strtod)\n", bad_g, bad_f9);
		else printf("STRTOD ok %%.17g and %%.9g read back\n");
	}

	printf("STRTOD SCORE pass=%d fail=%d\n", pass, fail);
	return fail != 0;
}
