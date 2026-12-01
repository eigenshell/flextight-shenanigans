/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <lcms2.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_icc.h"
#include "ft_output_private.h"
#include "test/ftest.h"

#define SPACE_COUNT 4
#define BUFFER_TOO_SMALL_BYTES 100
#define UNKNOWN_SPACE 9

static unsigned long rd32(const unsigned char* p) {
  return (unsigned long)p[0] << 24 |
         (unsigned long)p[1] << 16 |
         (unsigned long)p[2] << 8 |
         p[3];
}

static void get_lcms_pcs_lab_d50_from_xyz_d65(const double xyz65[3],
                                              cmsCIELab* lab) {
  double a[9], v[3];
  cmsCIEXYZ x;
  int i;
  ft_get_bradford_d65_to_d50_matrix(a);
  for(i = 0; i < 3; i++)
    v[i] =
      a[3 * i] * xyz65[0] + a[3 * i + 1] * xyz65[1] + a[3 * i + 2] * xyz65[2];
  x.X = v[0];
  x.Y = v[1];
  x.Z = v[2];
  cmsXYZ2Lab(cmsD50_XYZ(), lab, &x);
}

static void test_bradford_maps_the_d65_white_to_icc_d50(void) {
  double a[9];
  int i;
  ft_get_bradford_d65_to_d50_matrix(a);
  double w[3] = {0.3127 / 0.3290, 1, (1 - 0.3127 - 0.3290) / 0.3290};
  double icc_d50[3] = {0.9642, 1.0, 0.8249};
  for(i = 0; i < 3; i++)
    CHECK_NEAR(a[3 * i] * w[0] + a[3 * i + 1] * w[1] + a[3 * i + 2] * w[2],
               icc_d50[i], 1e-9);
}

static void test_too_small_buffer_or_unknown_space_builds_nothing(void) {
  unsigned char p[FT_ICC_MAX_BYTES];
  CHECK(ft_build_icc_profile(FT_SPACE_SRGB, p, BUFFER_TOO_SMALL_BYTES) == 0);
  CHECK(ft_build_icc_profile((ft_space)UNKNOWN_SPACE, p, sizeof p) == 0);
}

static void test_header_is_v2_1_display_rgb_to_xyz_d50(const unsigned char* p,
                                                       size_t n) {
  CHECK(rd32(p) == n && rd32(p + 8) == 0x02100000UL);
  CHECK(memcmp(p + 12, "mntrRGB XYZ ", 12) == 0);
  CHECK(memcmp(p + 36, "acsp", 4) == 0);
  CHECK(rd32(p + 68) == 0xF6D6 &&
        rd32(p + 72) == 0x10000 &&
        rd32(p + 76) == 0xD32D);
  CHECK(rd32(p + 128) == 9);
}

static void get_target_rgb_in_rec2020(const ft_output* o, const float t[3],
                                      float in[3]) {
  double inv[9], m[9];
  int k;
  for(k = 0; k < 9; k++) m[k] = o->linear_rec2020_to_linear_target[k];
  ft_invert_matrix3(m, inv);
  for(k = 0; k < 3; k++)
    in[k] = (float)(inv[3 * k] * t[0] +
                    inv[3 * k + 1] * t[1] +
                    inv[3 * k + 2] * t[2]);
}

static unsigned short quantise_to_16_bits_rounded(float value) {
  return (unsigned short)(value <= 0   ? 0
                          : value >= 1 ? 65535
                                       : value * 65535.0f + 0.5f);
}

static void test_lcms_decodes_our_encoding_within_de2000_0_1(int sp,
                                                             cmsHPROFILE prof) {
  ft_output* o = ft_new_output();
  ft_err e;
  int i, k;
  double worst = 0;
  CHECK(o != NULL);
  CHECK(ft_compile_output((ft_space)sp, FT_GAMUT_CLIP, o, &e) == 0);
  cmsHPROFILE lab = cmsCreateLab4Profile(NULL);
  cmsHTRANSFORM tr = cmsCreateTransform(prof, TYPE_RGB_16, lab, TYPE_Lab_DBL,
                                        INTENT_RELATIVE_COLORIMETRIC, 0);
  CHECK(tr != NULL);
  srand(17 + sp);
  for(i = 0; i < 4000; i++) {
    float in[3], enc[3], t[3];
    unsigned short px[3];
    double xyz[3];
    cmsCIELab got, want;
    for(k = 0; k < 3; k++) t[k] = (float)(rand() / (RAND_MAX + 1.0));
    get_target_rgb_in_rec2020(o, t, in);
    ft_apply_output(o, in, enc, 1);
    for(k = 0; k < 3; k++) px[k] = quantise_to_16_bits_rounded(enc[k]);
    cmsDoTransform(tr, px, &got, 1);
    for(k = 0; k < 3; k++)
      xyz[k] = o->target_linear_to_xyz[3 * k] * t[0] +
               o->target_linear_to_xyz[3 * k + 1] * t[1] +
               o->target_linear_to_xyz[3 * k + 2] * t[2];
    get_lcms_pcs_lab_d50_from_xyz_d65(xyz, &want);
    if(cmsCIE2000DeltaE(&got, &want, 1, 1, 1) > worst)
      worst = cmsCIE2000DeltaE(&got, &want, 1, 1, 1);
  }
  CHECK(worst < 0.1);
  cmsDeleteTransform(tr);
  cmsCloseProfile(lab);
  ft_free_output(o);
}

static void test_profile_of_each_space(void) {
  static const size_t EXPECTED_PROFILE_BYTES[SPACE_COUNT] = {2524, 2532, 492,
                                                             2540};
  unsigned char p[FT_ICC_MAX_BYTES], q[FT_ICC_MAX_BYTES];
  for(int sp = 0; sp < SPACE_COUNT; sp++) {
    size_t n = ft_build_icc_profile((ft_space)sp, p, sizeof p);
    char name[100];
    CHECK(n > 128 && n <= FT_ICC_MAX_BYTES && n % 4 == 0);
    test_header_is_v2_1_display_rgb_to_xyz_d50(p, n);
    size_t rebuilt = ft_build_icc_profile((ft_space)sp, q, sizeof q);
    CHECK(rebuilt == n && memcmp(p, q, n) == 0);
    CHECK(n == EXPECTED_PROFILE_BYTES[sp]);
    cmsHPROFILE prof = cmsOpenProfileFromMem(p, (cmsUInt32Number)n);
    CHECK(prof != NULL);
    CHECK(cmsGetColorSpace(prof) == cmsSigRgbData);
    CHECK(cmsGetPCS(prof) == cmsSigXYZData);
    CHECK(cmsGetDeviceClass(prof) == cmsSigDisplayClass);
    CHECK(cmsIsMatrixShaper(prof));
    cmsGetProfileInfoASCII(prof, cmsInfoDescription, "en", "US", name,
                           sizeof name);
    CHECK(strstr(name, ft_describe_space((ft_space)sp)) != NULL);
    CHECK(strstr(name, "(flextight)") != NULL);
    test_lcms_decodes_our_encoding_within_de2000_0_1(sp, prof);
    cmsCloseProfile(prof);
  }
}

static void test_our_srgb_agrees_with_lcms_srgb(void) {
  unsigned char p[FT_ICC_MAX_BYTES];
  size_t n = ft_build_icc_profile(FT_SPACE_SRGB, p, sizeof p);
  cmsHPROFILE ours = cmsOpenProfileFromMem(p, (cmsUInt32Number)n);
  cmsHPROFILE theirs = cmsCreate_sRGBProfile();
  cmsHPROFILE lab = cmsCreateLab4Profile(NULL);
  cmsHTRANSFORM t1 = cmsCreateTransform(ours, TYPE_RGB_8, lab, TYPE_Lab_DBL,
                                        INTENT_RELATIVE_COLORIMETRIC, 0);
  cmsHTRANSFORM t2 = cmsCreateTransform(theirs, TYPE_RGB_8, lab, TYPE_Lab_DBL,
                                        INTENT_RELATIVE_COLORIMETRIC, 0);
  double worst = 0;
  for(int i = 0; i < 4096; i++) {
    unsigned char px[3];
    cmsCIELab l1, l2;
    px[0] = (unsigned char)(i * 37);
    px[1] = (unsigned char)(i * 101 >> 2);
    px[2] = (unsigned char)(i * 13 >> 1);
    cmsDoTransform(t1, px, &l1, 1);
    cmsDoTransform(t2, px, &l2, 1);
    if(cmsCIE2000DeltaE(&l1, &l2, 1, 1, 1) > worst)
      worst = cmsCIE2000DeltaE(&l1, &l2, 1, 1, 1);
  }
  CHECK(worst < 0.1);
  cmsDeleteTransform(t1);
  cmsDeleteTransform(t2);
  cmsCloseProfile(ours);
  cmsCloseProfile(theirs);
  cmsCloseProfile(lab);
}

int main(void) {
  test_bradford_maps_the_d65_white_to_icc_d50();
  test_too_small_buffer_or_unknown_space_builds_nothing();
  test_profile_of_each_space();
  test_our_srgb_agrees_with_lcms_srgb();
  return TEST_DONE();
}
