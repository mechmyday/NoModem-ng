/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The crystal's temperature curve on the Seeed Studio XIAO ESP32-S3 (xtal_temp.h). Built only for that board
 * (CONFIG_CELL_SCAN_BOARD_XIAO_ESP32S3, main/CMakeLists.txt). */
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "driver/temperature_sensor.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <esp_sdr/esp_sdr.h>

#include "scan.h"
#include "sdr_os.h"
#include "xtal_temp.h"

#define P sdr_console_printf

enum {
	POINTS_MAX = 48,
	SAME_DC = 3,		/* measurements closer than 0.3 °C share a point: their running average */
	AVG_MAX = 8,		/* a point averages up to this many (older ones fade: the crystal ages) */
	MARGIN_DC = 50,		/* the curve is used up to 5 °C outside its points, not further */
	LOG_PERIOD_MS = 20000,
};

struct point {
	int16_t dc;		/* die temperature, 0.1 °C */
	int16_t count;		/* measurements averaged (0 in points stored before averaging: counts as 1) */
	int32_t ppb;
};

struct curve {
	uint8_t version, deg, n, pad;
	int16_t tmin_dc, tmax_dc;
	float t0;		/* ppb = c0 + c1 x + c2 x^2 + c3 x^3, x = (T - t0) / 10 */
	float c[4];
	float rms;		/* ppb, the points around the curve */
};

static const char space[] = "board", key_points[] = "xtal_tpts", key_curve[] = "xtal_tfit";
static temperature_sensor_handle_t g_tsens;
static struct point g_pts[POINTS_MAX];
static int g_npts = -1;		/* -1: not loaded yet */

int xtal_temp_init(void)
{
	/* -10..80 °C: the sensor's most accurate range (< 1 °C). The die is warmer than the air, so a cold room still
	 * reads inside it. */
	temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
	if (temperature_sensor_install(&cfg, &g_tsens) != ESP_OK) return -1;
	if (temperature_sensor_enable(g_tsens) != ESP_OK) return -1;
	return 0;
}

int xtal_temp_read(float *celsius)
{
	if (!g_tsens) return -1;
	float sum = 0;
	for (int i = 0; i < 8; i++) {
		float t;
		if (temperature_sensor_get_celsius(g_tsens, &t) != ESP_OK) return -1;
		sum += t;
	}
	*celsius = sum / 8;
	return 0;
}

/* NVS: blobs in namespace "board" (board_xtal's). */
static bool nvs_up(void)
{
	esp_err_t err = nvs_flash_init();
	if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
		if (nvs_flash_erase() != ESP_OK) return false;
		err = nvs_flash_init();
	}
	return err == ESP_OK;
}

static int blob_get(const char *key, void *v, size_t *size)
{
	nvs_handle_t h;
	if (!nvs_up() || nvs_open(space, NVS_READONLY, &h) != ESP_OK) return -1;
	const esp_err_t err = nvs_get_blob(h, key, v, size);
	nvs_close(h);
	return err == ESP_OK ? 0 : -1;
}

/* v NULL: erase. */
static int blob_set(const char *key, const void *v, size_t size)
{
	nvs_handle_t h;
	if (!nvs_up() || nvs_open(space, NVS_READWRITE, &h) != ESP_OK) return -1;
	esp_err_t err = v ? nvs_set_blob(h, key, v, size) : nvs_erase_key(h, key);
	if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
	if (err == ESP_OK) err = nvs_commit(h);
	nvs_close(h);
	return err == ESP_OK ? 0 : -1;
}

static void points_load(void)
{
	if (g_npts >= 0) return;
	size_t size = sizeof(g_pts);
	g_npts = blob_get(key_points, g_pts, &size) == 0 ? (int)(size / sizeof(g_pts[0])) : 0;
}

static int curve_load(struct curve *c)
{
	size_t size = sizeof(*c);
	if (blob_get(key_curve, c, &size) != 0 || size != sizeof(*c) || c->version != 1 || c->deg > 3) return -1;
	return 0;
}

static float curve_at(const struct curve *c, float celsius)
{
	const float x = (celsius - c->t0) / 10.0f;
	return c->c[0] + x * (c->c[1] + x * (c->c[2] + x * c->c[3]));
}

int xtal_temp_ppb(int32_t *ppb, float *celsius)
{
	struct curve c;
	float t;
	if (curve_load(&c) != 0 || xtal_temp_read(&t) != 0) return -1;
	const int dc = (int)lroundf(t * 10.0f);
	if (dc < c.tmin_dc - MARGIN_DC || dc > c.tmax_dc + MARGIN_DC) return -1;
	*ppb = (int32_t)lroundf(curve_at(&c, t));
	if (celsius) *celsius = t;
	return 0;
}

/* Adds a point, or averages into the one within SAME_DC (that point then moves to the end: newest); the oldest goes
 * when full. Its index, or -1 (NVS error). */
static int point_put(float celsius, int32_t ppb)
{
	points_load();
	struct point p = {(int16_t)lroundf(celsius * 10.0f), 1, ppb};
	int i = 0;
	while (i < g_npts && abs(g_pts[i].dc - p.dc) >= SAME_DC) i++;
	if (i < g_npts) { /* the running average, weighted by the measurements it holds */
		const int k = g_pts[i].count > 0 ? g_pts[i].count : 1;
		p.dc = (int16_t)lroundf((float)(g_pts[i].dc * k + p.dc) / (float)(k + 1));
		p.ppb = (int32_t)lroundf((float)((double)g_pts[i].ppb * k + ppb) / (float)(k + 1));
		p.count = (int16_t)(k + 1 < AVG_MAX ? k + 1 : AVG_MAX);
	} else if (g_npts == POINTS_MAX) {
		i = 0; /* full: drop the oldest */
	}
	if (i < g_npts) {
		memmove(&g_pts[i], &g_pts[i + 1], (size_t)(g_npts - i - 1) * sizeof(g_pts[0]));
		g_npts--;
	}
	g_pts[g_npts++] = p;
	return blob_set(key_points, g_pts, (size_t)g_npts * sizeof(g_pts[0])) == 0 ? g_npts - 1 : -1;
}

void xtal_temp_add(int32_t ppb)
{
	float t;
	if (xtal_temp_read(&t) != 0) return;
	const int i = point_put(t, ppb);
	if (i < 0) P("temp: point %.1f °C %ld ppb NOT stored (NVS error)\n", (double)t, (long)ppb);
	else P("temp: point %.1f °C %ld ppb stored (%d points)\n", (double)t, (long)ppb, g_npts);
}

/* Least squares, degree deg, on x = (T - t0) / 10 (keeps the normal equations well conditioned). 0 or -1. */
static int fit(int deg, struct curve *out)
{
	const int m = deg + 1;
	double t0 = 0, a[4][5] = {{0}};
	int tmin = INT16_MAX, tmax = INT16_MIN;
	for (int i = 0; i < g_npts; i++) {
		t0 += g_pts[i].dc / 10.0;
		if (g_pts[i].dc < tmin) tmin = g_pts[i].dc;
		if (g_pts[i].dc > tmax) tmax = g_pts[i].dc;
	}
	t0 /= g_npts;
	for (int i = 0; i < g_npts; i++) { /* weighted by the measurements each point averages */
		const double x = (g_pts[i].dc / 10.0 - t0) / 10.0, w = g_pts[i].count > 0 ? g_pts[i].count : 1;
		double xp[7] = {1};
		for (int k = 1; k < 7; k++) xp[k] = xp[k - 1] * x;
		for (int r = 0; r < m; r++) {
			for (int c = 0; c < m; c++) a[r][c] += w * xp[r + c];
			a[r][m] += w * xp[r] * g_pts[i].ppb;
		}
	}
	for (int c = 0; c < m; c++) { /* Gauss-Jordan, partial pivoting */
		int p = c;
		for (int r = c + 1; r < m; r++)
			if (fabs(a[r][c]) > fabs(a[p][c])) p = r;
		if (fabs(a[p][c]) < 1e-9) return -1;
		for (int k = 0; k <= m; k++) {
			const double s = a[c][k];
			a[c][k] = a[p][k];
			a[p][k] = s;
		}
		for (int r = 0; r < m; r++) {
			if (r == c) continue;
			const double f = a[r][c] / a[c][c];
			for (int k = c; k <= m; k++) a[r][k] -= f * a[c][k];
		}
	}
	memset(out, 0, sizeof(*out));
	out->version = 1;
	out->deg = (uint8_t)deg;
	out->n = (uint8_t)g_npts;
	out->tmin_dc = (int16_t)tmin;
	out->tmax_dc = (int16_t)tmax;
	out->t0 = (float)t0;
	for (int k = 0; k < m; k++) out->c[k] = (float)(a[k][m] / a[k][k]);
	double se = 0;
	for (int i = 0; i < g_npts; i++) {
		const double e = curve_at(out, g_pts[i].dc / 10.0f) - g_pts[i].ppb;
		se += e * e;
	}
	out->rms = (float)sqrt(se / g_npts);
	return 0;
}

/* The degree the points support: each needs more points and a wider temperature span. */
static int auto_degree(int span_dc)
{
	if (g_npts >= 10 && span_dc >= 300) return 3;
	if (g_npts >= 6 && span_dc >= 150) return 2;
	if (g_npts >= 3 && span_dc >= 50) return 1;
	return 0;
}

static void curve_print(const struct curve *c)
{
	P("temp: curve degree %d, %d points, %.1f-%.1f °C, rms %.0f ppb\n", c->deg, c->n, c->tmin_dc / 10.0,
	  c->tmax_dc / 10.0, (double)c->rms);
	P("temp:   ppb = %.1f", (double)c->c[0]);
	for (int k = 1; k <= c->deg; k++) P(" %+.2f x%s", (double)c->c[k], k == 1 ? "" : k == 2 ? "^2" : "^3");
	P("   (x = (T - %.1f) / 10)\n", (double)c->t0);
}

static int32_t mhz_to_khz(const char *s) { return (int32_t)lroundf(strtof(s, NULL) * 10.0f) * 100; }

/* temp log <MHz> <PCI> [minutes]: a point every LOG_PERIOD_MS on that cell; any key stops. */
static void cmd_log(int32_t khz, int pci, int minutes)
{
	P("temp log: %ld.%ld MHz PCI %d, a point every %d s for %d min; any key stops. Warm or cool the board slowly.\n",
	  (long)(khz / 1000), (long)(khz % 1000 / 100), pci, LOG_PERIOD_MS / 1000, minutes);
	while (sdr_console_getc() >= 0) {
	}
	const int64_t end = esp_timer_get_time() + (int64_t)minutes * 60 * 1000000;
	bool stop = false;
	while (!stop && esp_timer_get_time() < end) {
		const int64_t t = esp_timer_get_time();
		struct cell c = {.khz = khz, .pci = pci, .xtal_ok = true};
		int32_t ppb;
		int which;
		float before, after;
		if (xtal_temp_read(&before) != 0) {
			P("temp log: sensor read failed\n");
			return;
		}
		if (scan_xtal_measure(&c, 1, &ppb, &which) != 0) {
			P("temp log: %.1f °C, no crystal value (cell not found, or its MIB did not decode: check `lock`)\n",
			  (double)before);
		} else if (labs(ppb) > SCAN_XTAL_MAX_PPB) {
			P("temp log: %ld ppb is beyond +-%d ppm: skipped\n", (long)ppb, SCAN_XTAL_MAX_PPB / 1000);
		} else if (xtal_temp_read(&after) == 0) {
			const float mid = (before + after) / 2; /* the temperature during the measurement */
			const int i = point_put(mid, ppb);
			P("temp log: %.1f °C %ld ppb%s (%d points)\n", (double)mid, (long)ppb, i < 0 ? " NOT stored" : "",
			  g_npts);
		}
		while (!stop && esp_timer_get_time() - t < (int64_t)LOG_PERIOD_MS * 1000) {
			sdr_sleep_ms(100);
			stop = sdr_console_getc() >= 0;
		}
	}
	P("temp log: stopped; `temp fit` makes the curve\n");
}

static void cmd_fit(int deg)
{
	points_load();
	int tmin = INT16_MAX, tmax = INT16_MIN;
	for (int i = 0; i < g_npts; i++) {
		if (g_pts[i].dc < tmin) tmin = g_pts[i].dc;
		if (g_pts[i].dc > tmax) tmax = g_pts[i].dc;
	}
	const int span = g_npts ? tmax - tmin : 0;
	if (deg < 0) deg = auto_degree(span);
	if (deg < 1 || deg > 3) {
		P("temp fit: %d points over %.1f °C is not enough (degree 1: 3 points over 5 °C; 2: 6 over 15; 3: 10 over 30)\n",
		  g_npts, span / 10.0);
		return;
	}
	if (g_npts < deg + 2) {
		P("temp fit: degree %d needs at least %d points (%d stored)\n", deg, deg + 2, g_npts);
		return;
	}
	struct curve c;
	if (fit(deg, &c) != 0) {
		P("temp fit: the points do not give a curve (all at one temperature?)\n");
		return;
	}
	curve_print(&c);
	if (blob_set(key_curve, &c, sizeof(c)) != 0) {
		P("temp fit: NOT stored (NVS error)\n");
		return;
	}
	int32_t ppb;
	float t;
	if (xtal_temp_ppb(&ppb, &t) == 0) {
		(void)esp_sdr_set_freq_corr_ppb(ppb);
		P("temp fit: stored; now %.1f °C: crystal set to %ld ppb\n", (double)t, (long)ppb);
	} else {
		P("temp fit: stored\n");
	}
}

void xtal_temp_cmd(char **w, int n)
{
	if (n == 1) {
		float t;
		int32_t ppb;
		if (xtal_temp_read(&t) != 0) {
			P("temp: sensor read failed\n");
			return;
		}
		P("temp: %.1f °C (die)", (double)t);
		struct curve c;
		if (xtal_temp_ppb(&ppb, NULL) == 0) P(", curve: %ld ppb", (long)ppb);
		else if (curve_load(&c) == 0) P(", outside the curve's %.1f-%.1f °C", c.tmin_dc / 10.0, c.tmax_dc / 10.0);
		P(", crystal set to %ld ppb\n", (long)esp_sdr_get_freq_corr_ppb());
	} else if (!strcmp(w[1], "log") && (n == 4 || n == 5)) {
		const int minutes = n == 5 ? atoi(w[4]) : 10;
		if (minutes < 1 || minutes > 600) P("temp log: minutes 1-600\n");
		else cmd_log(mhz_to_khz(w[2]), atoi(w[3]), minutes);
	} else if (!strcmp(w[1], "points") && n == 2) {
		points_load();
		P("temp: %d points\n", g_npts);
		struct curve c;
		const bool have = curve_load(&c) == 0;
		for (int i = 0; i < g_npts; i++) {
			P("  %5.1f °C  %7ld ppb  x%d", g_pts[i].dc / 10.0, (long)g_pts[i].ppb,
			  g_pts[i].count > 0 ? g_pts[i].count : 1);
			if (have) P("  curve %+5.0f", (double)(g_pts[i].ppb - curve_at(&c, g_pts[i].dc / 10.0f)));
			P("\n");
		}
		if (have) curve_print(&c);
	} else if (!strcmp(w[1], "fit") && (n == 2 || n == 3)) {
		cmd_fit(n == 3 ? atoi(w[2]) : -1);
	} else if (!strcmp(w[1], "clear") && n == 2) {
		g_npts = 0;
		const int rc = blob_set(key_points, NULL, 0) | blob_set(key_curve, NULL, 0);
		P("temp: %s\n", rc == 0 ? "points and curve cleared" : "clear failed");
	} else {
		P("temp | temp log <MHz> <PCI> [minutes] | temp points | temp fit [1-3] | temp clear\n");
	}
}
