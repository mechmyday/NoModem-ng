/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The Seeed Studio XIAO ESP32-S3 only (CONFIG_CELL_SCAN_BOARD_XIAO_ESP32S3, xtal_temp.c): the chip's temperature
 * sensor and the crystal's temperature curve. Points (die temperature, crystal ppb) and the fitted curve are kept in
 * NVS (namespace "board"). The die runs warmer than the air; the curve is against the die, so that does not matter. */
#ifndef XTAL_TEMP_H_
#define XTAL_TEMP_H_

#include <stdint.h>

int xtal_temp_init(void);			/* the sensor up: 0 or -1 */
int xtal_temp_read(float *celsius);		/* the die temperature (average of a few reads): 0 or -1 */
/* The curve at the current temperature: 0 and *ppb (and *celsius), or -1 (no curve, or the temperature is more
 * than 5 °C outside the points it was fitted on: no extrapolation). */
int xtal_temp_ppb(int32_t *ppb, float *celsius);
/* A point at the current temperature for this crystal value (a scan's measurement). Writes flash: radio idle. */
void xtal_temp_add(int32_t ppb);
/* temp | temp log <MHz> <PCI> [minutes] | temp points | temp fit [degree] | temp clear */
void xtal_temp_cmd(char **w, int n);

#endif /* XTAL_TEMP_H_ */
