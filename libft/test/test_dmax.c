/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ft_dmax.h"
#include "ft_plan.h"
#include "test/ftest.h"

/* a measured row: R span and sigma at scale; G and B as R */
static ft_dmax_measure make_row(double scale_ppi, double span, double sigma) {
  ft_dmax_measure row;
  memset(&row, 0, sizeof row);
  row.scale_ppi = scale_ppi;
  row.dark_lines = 185;
  row.white_lines = 53;
  for(int channel = 0; channel < 3; channel++) {
    row.dark[channel] = 330;
    row.span[channel] = span;
    row.sigma[channel] = sigma;
    row.dmax[channel] = log10(span / sigma);
  }
  return row;
}

/* the light at scale relative to the light at measured_scale */
static double light_ratio(double scale, double measured_scale) {
  return ft_estimate_relative_light(&ft_lens_default, scale) /
         ft_estimate_relative_light(&ft_lens_default, measured_scale);
}

int main(void) {
  ft_dmax_table table = {0};
  ft_optics_limits now = {FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI, &ft_lens_default,
                          &table};
  ft_optics_limits low = {1200.0, FT_SCALE_MAX_PPI, &ft_lens_default, &table};
  const ft_dmax_measure* source = NULL;
  double d = -1, d2 = -1;

  /* nothing measured: no estimate, *dmax untouched */
  CHECK(!ft_estimate_dmax(&now, 2000, &d, &source) && d == -1);
  CHECK(source == NULL);

  /* one measurement, at the preview's 6300: every scale carries its span
   * by the light ratio (1220 ppi: bin 2, 2440, the most light in range) */
  ft_dmax_measure preview = make_row(6300, 3000, 3);
  ft_put_dmax_measure(&table, &preview);
  CHECK(ft_estimate_dmax(&now, 6300, &d, &source));
  CHECK_NEAR(d, log10(3000 / 3.0), 1e-12);
  CHECK(source == &table.rows[0]);
  CHECK(ft_estimate_dmax(&now, 1220, &d, NULL));
  CHECK_NEAR(d, log10(3000 * light_ratio(2440, 6300) / 3), 1e-12);
  CHECK(ft_estimate_dmax(&now, 1000, &d, NULL)); /* bins 6 4 3 2 */
  CHECK_NEAR(d, log10(3000 * light_ratio(2000, 6300) / 3), 1e-12);
  /* more light, more Dmax: down the scales it only rises */
  CHECK(ft_estimate_dmax(&now, 1500, &d, NULL));
  CHECK(ft_estimate_dmax(&now, 3000, &d2, NULL) && d > d2);

  /* a brighter lamp doubles the span: +log10(2) at every scale */
  ft_dmax_table brighter = {0};
  ft_dmax_measure bright = make_row(6300, 6000, 3);
  ft_put_dmax_measure(&brighter, &bright);
  ft_optics_limits after = now;
  after.measured = &brighter;
  CHECK(ft_estimate_dmax(&now, 3000, &d, NULL));
  CHECK(ft_estimate_dmax(&after, 3000, &d2, NULL));
  CHECK_NEAR(d2 - d, log10(2), 1e-12);

  /* a measurement at the scale itself wins; the nearest by ratio
   * otherwise (2450 is nearer 2000 than 6300) */
  ft_dmax_measure scan = make_row(2000, 11000, 3.1);
  ft_put_dmax_measure(&table, &scan);
  CHECK(ft_estimate_dmax(&now, 1000, &d, &source));
  CHECK_NEAR(d, log10(11000 / 3.1), 1e-12);
  CHECK(source->scale_ppi == 2000);
  CHECK(ft_estimate_dmax(&now, 2450, &d, &source));
  CHECK_NEAR(d, log10(11000 * light_ratio(2450, 2000) / 3.1), 1e-12);
  CHECK(source->scale_ppi == 2000);
  CHECK(ft_estimate_dmax(&now, 5000, &d, &source));
  CHECK(source->scale_ppi == 6300);

  /* the white cannot pass the ADC's top: 15000 at 2000 x ~1.24 at 1500
   * is capped at 16383 - dark */
  ft_dmax_measure bright_scan = make_row(2000, 15000, 3);
  ft_put_dmax_measure(&table, &bright_scan);
  CHECK(15000 * light_ratio(1500, 2000) > FT_RAW_MAX - 330);
  CHECK(ft_estimate_dmax(&now, 1500, &d, NULL));
  CHECK_NEAR(d, log10((FT_RAW_MAX - 330) / 3.0), 1e-12);

  /* equally near (by ratio) rows: the newest */
  ft_dmax_table pair = {0};
  ft_dmax_measure half = make_row(3000, 5000, 3);
  ft_dmax_measure twice = make_row(12000, 1000, 3);
  ft_put_dmax_measure(&pair, &half);
  ft_put_dmax_measure(&pair, &twice);
  ft_optics_limits on_pair = now;
  on_pair.measured = &pair;
  CHECK(ft_estimate_dmax(&on_pair, 6000, &d, &source));
  CHECK(source->scale_ppi == 12000);

  /* the limits are the caller's: a lower floor lets 1220 ppi use bin 1
   * (scale 1220), more light, a higher Dmax */
  CHECK(ft_estimate_dmax(&now, 1220, &d, NULL));
  CHECK(ft_estimate_dmax(&low, 1220, &d2, NULL));
  CHECK(d2 > d);
  /* the ceiling too: 4000 ppi has no bin under a 3000 ceiling */
  low.min_scale_ppi = FT_SCALE_MIN_PPI;
  low.max_scale_ppi = 3000;
  CHECK(!ft_estimate_dmax(&low, 4000, &d, NULL));

  /* no bin fits: no estimate, *dmax untouched */
  d = -1;
  CHECK(!ft_estimate_dmax(&now, 6301, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, 100, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, NAN, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, INFINITY, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, 0, &d, NULL) && d == -1);
  CHECK(!ft_estimate_dmax(&now, -2000, &d, NULL) && d == -1);
  /* no limits, no lens or no measurements: none either */
  CHECK(!ft_estimate_dmax(NULL, 2000, &d, NULL) && d == -1);
  low.lens = NULL;
  CHECK(!ft_estimate_dmax(&low, 2000, &d, NULL) && d == -1);
  now.measured = NULL;
  CHECK(!ft_estimate_dmax(&now, 2000, &d, NULL) && d == -1);

  return TEST_DONE();
}
