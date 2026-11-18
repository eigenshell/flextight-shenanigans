/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The preview's transport encoding (notes/specs/2026-11-17-preview-8bit-
 * design.md): Sancho sends each sample of a preview IMAGE line as one
 * byte, and the page turns it back into a 16-bit sample before anything
 * else reads it.
 *
 * The scanner sends 14-bit samples (0..16383) in 16-bit little-endian
 * containers. "sqrt1" maps a sample to
 *   code = floor(255 x sqrt(sample / 16383) + 0.5)
 * (a sample above 16383 counts as 16383). A square root, because the
 * CCD's noise grows with the square root of the light (photon shot
 * noise): the steps follow the noise, so dense film, which sits low on
 * the CCD, keeps its levels. Decoding gives the centre of each code's
 * sample range, back in the 14-bit domain. Code 1 never comes out
 * (sample 0 is code 0, sample 1 already code 2); it decodes to 1.
 *
 * The CCD never sends less than its dark level (about 300..330 DN), so
 * the codes below it would be wasted, and just above it a plain square
 * root's step (~20 DN) is far above the read noise (~3.5 DN): dense
 * film would quantise visibly. So each channel's samples are shifted
 * down by a dark offset before the table, and up by it after the
 * decode: the dark level is a fixed pedestal and carries no shot noise,
 * so taking it off puts the table's finest steps where only read noise
 * is left. The offset comes from the scan's own calibration lines (the
 * first FT_COMPANDING_DARK_LINES are dark in every mode): per channel,
 * the lowest sample minus FT_COMPANDING_DARK_MARGIN, floored at 0. Both
 * ends compute it from the same CAL lines, so nothing extra goes on the
 * wire.
 *
 * Both tables are generated (test/companding_gen.c, make companding)
 * into ft_companding_table.h as const arrays, so Sancho and the page use
 * the same bytes. On the RP2350 a const array stays in flash and is read
 * through the XIP cache: the 16 KiB encode table costs no SRAM.
 *
 * Pure C99: no allocation, no I/O. */
#ifndef FT_COMPANDING_H
#define FT_COMPANDING_H

#include <stdint.h>

/* the largest sample the scanner sends: its ADC is 14-bit */
#define FT_COMPANDING_SAMPLE_MAX 16383
/* the codes one byte holds */
#define FT_COMPANDING_CODES 256
/* the HEADER's encoding= for the square-root table */
#define FT_COMPANDING_SQRT1 "sqrt1"

/* the calibration lines that are dark in every mode (bin-1 white starts
 * at about line 185; never assume more dark lines) */
#define FT_COMPANDING_DARK_LINES 100
/* how far below the lowest dark sample the offset sits (DN), so the
 * read noise's low tail does not clip at code 0 */
#define FT_COMPANDING_DARK_MARGIN 8
/* the channels a line interleaves: R, G, B per pixel */
#define FT_COMPANDING_CHANNELS 3

/* The dark offsets being found, one calibration line at a time. */
typedef struct ft_companding_dark {
  /* the lowest sample seen per channel (R, G, B) */
  uint16_t lowest[FT_COMPANDING_CHANNELS];
  /* the calibration lines taken (at most FT_COMPANDING_DARK_LINES
   * count) */
  uint32_t line_count;
} ft_companding_dark;

/* Start finding a scan's dark offsets: no line taken yet. */
void ft_companding_dark_begin(ft_companding_dark* dark);

/* Take one calibration line, in the scan's order. Only the first
 * FT_COMPANDING_DARK_LINES count; later lines are ignored.
 *
 * dark          the state (ft_companding_dark_begin first)
 * line          sample_count samples, 2 bytes each, little-endian,
 *               R, G, B per pixel
 * sample_count  how many samples */
void ft_companding_dark_take_line(ft_companding_dark* dark, const uint8_t* line,
                                  uint32_t sample_count);

/* The dark offsets of the lines taken: per channel the lowest sample
 * minus FT_COMPANDING_DARK_MARGIN, floored at 0. With no line taken,
 * all 0 (the plain table).
 *
 * dark     the state
 * offsets  receives FT_COMPANDING_CHANNELS offsets (R, G, B) */
void ft_companding_dark_offsets(const ft_companding_dark* dark,
                                uint16_t offsets[FT_COMPANDING_CHANNELS]);

/* Encode samples, one byte each (sqrt1): code = table[sample - offset],
 * the difference clamped to 0..FT_COMPANDING_SAMPLE_MAX.
 *
 * samples       sample_count samples, 2 bytes each, little-endian (an
 *               IMAGE line as the scanner sends it, R, G, B per pixel)
 * sample_count  how many samples
 * offsets       the dark offsets (R, G, B); sample i is channel i % 3,
 *               counted from samples[0], which must start a pixel
 * codes         receives sample_count bytes; must not overlap samples */
void ft_encode_sqrt1(const uint8_t* samples, uint32_t sample_count,
                     const uint16_t offsets[FT_COMPANDING_CHANNELS],
                     uint8_t* codes);

/* Decode sqrt1 codes back to samples, each the centre of its code's
 * range plus its channel's dark offset (at most 65535), 2 bytes each,
 * little-endian.
 *
 * codes       code_count bytes, R, G, B per pixel, codes[0] a pixel's R
 * code_count  how many codes
 * offsets     the dark offsets the encoder used (R, G, B)
 * samples     receives 2 x code_count bytes; must not overlap codes */
void ft_decode_sqrt1(const uint8_t* codes, uint32_t code_count,
                     const uint16_t offsets[FT_COMPANDING_CHANNELS],
                     uint8_t* samples);

/* The decode table of an encoding, by its HEADER name (encoding=):
 * FT_COMPANDING_CODES samples, indexed by code.
 *
 * Returns NULL for NULL or an encoding libft does not know. */
const uint16_t* ft_find_decode_table(const char* encoding);

#endif
