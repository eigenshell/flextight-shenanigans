/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ft_companding.h"

#define ENCODE_VALUES_PER_80_COLUMN_LINE 12
#define DECODE_VALUES_PER_80_COLUMN_LINE 10

static double round_half_up(double value) { return floor(value + 0.5); }

static uint8_t sqrt1_code_of_sample(uint32_t sample) {
  double code =
    255.0 * sqrt((double)sample / FT_COMPANDING_LARGEST_14_BIT_SAMPLE);
  return (uint8_t)round_half_up(code);
}

static uint16_t centre_rounded_up(uint32_t lowest, uint32_t highest) {
  return (uint16_t)((lowest + highest + 1) / 2);
}

int main(void) {
  static uint8_t encode[FT_COMPANDING_LARGEST_14_BIT_SAMPLE + 1];
  uint32_t code_lowest_sample[FT_COMPANDING_CODES];
  uint32_t code_highest_sample[FT_COMPANDING_CODES];
  bool is_code_used[FT_COMPANDING_CODES] = {false};
  uint16_t decode[FT_COMPANDING_CODES];

  for(uint32_t sample = 0; sample <= FT_COMPANDING_LARGEST_14_BIT_SAMPLE;
      sample++) {
    uint8_t code = sqrt1_code_of_sample(sample);
    encode[sample] = code;
    if(is_code_used[code] == false) {
      is_code_used[code] = true;
      code_lowest_sample[code] = sample;
    }
    code_highest_sample[code] = sample;
  }
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    if(is_code_used[code]) {
      decode[code] =
        centre_rounded_up(code_lowest_sample[code], code_highest_sample[code]);
    } else {
      uint32_t next_used_code = code + 1;
      while(is_code_used[next_used_code] == false) next_used_code++;
      decode[code] = (uint16_t)code_lowest_sample[next_used_code];
    }
  }

  printf(
    "/* SPDX-License-Identifier: GPL-2.0-or-later */\n"
    "#ifndef FT_COMPANDING_TABLE_H\n"
    "#define FT_COMPANDING_TABLE_H\n\n"
    "#include <stdint.h>\n\n"
    "static const uint8_t sqrt1_code_of_sample[%d] = {\n",
    FT_COMPANDING_LARGEST_14_BIT_SAMPLE + 1);
  for(uint32_t sample = 0; sample <= FT_COMPANDING_LARGEST_14_BIT_SAMPLE;
      sample++) {
    if(sample % ENCODE_VALUES_PER_80_COLUMN_LINE == 0) printf("  ");
    printf("%3u,", (unsigned)encode[sample]);
    bool is_line_end = sample % ENCODE_VALUES_PER_80_COLUMN_LINE ==
                         ENCODE_VALUES_PER_80_COLUMN_LINE - 1 ||
                       sample == FT_COMPANDING_LARGEST_14_BIT_SAMPLE;
    putchar(is_line_end ? '\n' : ' ');
  }
  printf(
    "};\n\n"
    "static const uint16_t sqrt1_centre_sample_of_code[%d] = {\n",
    FT_COMPANDING_CODES);
  for(uint32_t code = 0; code < FT_COMPANDING_CODES; code++) {
    if(code % DECODE_VALUES_PER_80_COLUMN_LINE == 0) printf("  ");
    printf("%5u,", (unsigned)decode[code]);
    bool is_line_end = code % DECODE_VALUES_PER_80_COLUMN_LINE ==
                         DECODE_VALUES_PER_80_COLUMN_LINE - 1 ||
                       code == FT_COMPANDING_CODES - 1;
    putchar(is_line_end ? '\n' : ' ');
  }
  printf("};\n\n#endif\n");
  return 0;
}
