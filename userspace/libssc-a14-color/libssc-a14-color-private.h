/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef LIBSSC_A14_COLOR_PRIVATE_H
#define LIBSSC_A14_COLOR_PRIVATE_H
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

static inline bool
ssc_a14_color_model(const char *vendor, const char *product)
{
    return vendor && product &&
           strcmp(vendor, "ASUSTeK COMPUTER INC.") == 0 &&
           strcmp(product, "ASUS Zenbook A14 UX3407RA_UX3407RA") == 0;
}

/* VEML3328 reports lux, CCT, xy and XYZ, not raw RGB channels. */
static inline bool
ssc_a14_color_valid(const float *v, size_t n, int accuracy)
{
    if (!v || n != 7 || accuracy < 1 || accuracy > 3)
        return false;
    for (size_t i = 0; i < n; ++i)
        if (!isfinite(v[i]) || v[i] < 0.0f)
            return false;
    if (v[1] == 0.0f || v[2] > 1.0f || v[3] > 1.0f ||
        v[2] + v[3] > 1.0001f)
        return false;
    double sum = (double)v[4] + v[5] + v[6];
    if (sum <= 0.0 || fabs(v[4] / sum - v[2]) > 0.0001 ||
        fabs(v[5] / sum - v[3]) > 0.0001 ||
        fabs((double)v[0] - v[5]) > 0.001 * fmax(1.0, v[0]))
        return false;
    return true;
}
#endif
