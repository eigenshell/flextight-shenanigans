/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_sha256.h"
#include "qx_dust.h"
#include "qx_net_gpu.h"
#include "test/ftest.h"

#define DUST_BIN_FROM_ENGINE_DIRECTORY "../www/dust.bin"
#define MOST_FAKE_OBJECTS 128
#define MOST_FAKE_EVENTS 4096
#define MOST_UNIFORM_WORDS 16
#define UNIFORM_BYTES (2 * 32 * 256)
#define SAMPLE_BYTES 2
#define PIXEL_BYTES 6

static const uint32_t MEASURED_CHANNELS[QX_DUST_LEVELS] = {16, 32, 48, 48, 48};

typedef enum fake_event_kind {
  EVENT_WRITE,
  EVENT_DISPATCH,
  EVENT_COPY,
  EVENT_SUBMIT,
  EVENT_READ
} fake_event_kind;

typedef struct fake_event {
  fake_event_kind kind;
  uint32_t object;
  size_t offset_bytes;
  size_t length_bytes;
  uint32_t to_object;
  size_t to_offset_bytes;
  uint32_t groups[3];
  uint32_t words[MOST_UNIFORM_WORDS];
} fake_event;

typedef struct fake_object {
  bool is_bind_group;
  bool is_released;
  size_t size_bytes;
  uint32_t usage_bits;
  char pipeline[16];
  uint32_t uniform_buffer;
  size_t uniform_offset_bytes;
  uint32_t storage[8];
  uint32_t storage_count;
  uint8_t sha256_of_first_write[FT_SHA256_DIGEST_BYTES];
} fake_object;

static struct {
  fake_object objects[MOST_FAKE_OBJECTS];
  uint32_t object_count;
  fake_event events[MOST_FAKE_EVENTS];
  uint32_t event_count;
  uint32_t pending_dispatches[64];
  uint32_t pending_count;
  uint8_t uniforms[UNIFORM_BYTES];
  uint32_t reads;
  bool refuses_buffers;
  bool fails_reads;
} gpu;

static void reset_fake_gpu(void) { memset(&gpu, 0, sizeof gpu); }

static fake_event* add_event(fake_event_kind kind) {
  CHECK(gpu.event_count < MOST_FAKE_EVENTS);
  fake_event* event = &gpu.events[gpu.event_count++];
  memset(event, 0, sizeof *event);
  event->kind = kind;
  return event;
}

static fake_object* object_of(uint32_t id) {
  CHECK(id >= 1 && id <= gpu.object_count);
  return &gpu.objects[id - 1];
}

uint32_t qx_net_gpu_buffer(size_t size_bytes, uint32_t usage_bits) {
  if(gpu.refuses_buffers) return 0;
  CHECK(gpu.object_count < MOST_FAKE_OBJECTS);
  fake_object* buffer = &gpu.objects[gpu.object_count++];
  buffer->size_bytes = size_bytes;
  buffer->usage_bits = usage_bits;
  return gpu.object_count;
}

void qx_net_gpu_write(uint32_t buffer, size_t offset_bytes, const void* bytes,
                      size_t length_bytes) {
  fake_object* written = object_of(buffer);
  CHECK(!written->is_bind_group &&
        offset_bytes + length_bytes <= written->size_bytes);
  if(written->usage_bits & QX_NET_GPU_UNIFORM)
    memcpy(gpu.uniforms + offset_bytes, bytes, length_bytes);
  else
    ft_sha256(bytes, length_bytes, written->sha256_of_first_write);
  fake_event* event = add_event(EVENT_WRITE);
  event->object = buffer;
  event->offset_bytes = offset_bytes;
  event->length_bytes = length_bytes;
}

uint32_t qx_net_gpu_bind(const char* pipeline_name, uint32_t uniform_buffer,
                         size_t uniform_offset_bytes,
                         size_t uniform_length_bytes,
                         const uint32_t* storage_buffers,
                         uint32_t storage_buffer_count) {
  CHECK(uniform_length_bytes == MOST_UNIFORM_WORDS * 4);
  CHECK(storage_buffer_count <= 8);
  CHECK(gpu.object_count < MOST_FAKE_OBJECTS);
  fake_object* group = &gpu.objects[gpu.object_count++];
  group->is_bind_group = true;
  snprintf(group->pipeline, sizeof group->pipeline, "%s", pipeline_name);
  group->uniform_buffer = uniform_buffer;
  group->uniform_offset_bytes = uniform_offset_bytes;
  memcpy(group->storage, storage_buffers,
         storage_buffer_count * sizeof *storage_buffers);
  group->storage_count = storage_buffer_count;
  return gpu.object_count;
}

void qx_net_gpu_dispatch(uint32_t bind_group, uint32_t workgroups_x,
                         uint32_t workgroups_y, uint32_t workgroups_z) {
  CHECK(object_of(bind_group)->is_bind_group);
  fake_event* event = add_event(EVENT_DISPATCH);
  event->object = bind_group;
  event->groups[0] = workgroups_x;
  event->groups[1] = workgroups_y;
  event->groups[2] = workgroups_z;
  gpu.pending_dispatches[gpu.pending_count++] = gpu.event_count - 1;
}

void qx_net_gpu_copy(uint32_t from_buffer, size_t from_offset_bytes,
                     uint32_t to_buffer, size_t to_offset_bytes,
                     size_t length_bytes) {
  CHECK(from_offset_bytes + length_bytes <= object_of(from_buffer)->size_bytes);
  CHECK(to_offset_bytes + length_bytes <= object_of(to_buffer)->size_bytes);
  fake_event* event = add_event(EVENT_COPY);
  event->object = from_buffer;
  event->offset_bytes = from_offset_bytes;
  event->to_object = to_buffer;
  event->to_offset_bytes = to_offset_bytes;
  event->length_bytes = length_bytes;
}

void qx_net_gpu_submit(void) {
  for(uint32_t n = 0; n < gpu.pending_count; n++) {
    fake_event* dispatched = &gpu.events[gpu.pending_dispatches[n]];
    const fake_object* group = object_of(dispatched->object);
    memcpy(dispatched->words, gpu.uniforms + group->uniform_offset_bytes,
           sizeof dispatched->words);
  }
  gpu.pending_count = 0;
  add_event(EVENT_SUBMIT);
}

int32_t qx_net_gpu_read(uint32_t map_read_buffer, size_t length_bytes,
                        void* into) {
  CHECK(object_of(map_read_buffer)->usage_bits & QX_NET_GPU_MAP_READ);
  CHECK(gpu.pending_count == 0);
  if(gpu.fails_reads) return -1;
  gpu.reads++;
  memset(into, (int)gpu.reads, length_bytes);
  fake_event* event = add_event(EVENT_READ);
  event->object = map_read_buffer;
  event->length_bytes = length_bytes;
  return 0;
}

void qx_net_gpu_release(uint32_t buffer_or_bind_group) {
  fake_object* released = object_of(buffer_or_bind_group);
  CHECK(!released->is_released);
  released->is_released = true;
}

static qx_dust_network measured_network_without_weights(void) {
  qx_dust_network network;
  memset(&network, 0, sizeof network);
  qx_dust_model_place_convs(MEASURED_CHANNELS, &network.shapes_without_weights);
  float taps[QX_DUST_BLUR_TAPS_MOST];
  qx_dust_blur_kernels(network.blur_kernels, taps, QX_DUST_BLUR_TAPS_MOST);
  for(int32_t r = 0; r < 3; r++)
    network.ellipse_bits_by_radius[r] = qx_dust_ellipse_bits_row_major(r);
  network.weights_buffer = qx_net_gpu_buffer(16, QX_NET_GPU_STORAGE);
  network.kernels_buffer = qx_net_gpu_buffer(16, QX_NET_GPU_STORAGE);
  return network;
}

static uint8_t* frame_of_one_sample_per_colour(int32_t columns, int32_t rows,
                                               const uint16_t rgb[3]) {
  size_t length = (size_t)columns * rows * PIXEL_BYTES;
  uint8_t* frame = malloc(length);
  CHECK(frame != NULL);
  for(size_t at = 0; at < length; at += SAMPLE_BYTES) {
    uint16_t sample = rgb[at / SAMPLE_BYTES % 3];
    frame[at] = (uint8_t)(sample & 0xff);
    frame[at + 1] = (uint8_t)(sample >> 8);
  }
  return frame;
}

static const uint16_t GREY[3] = {30000, 20000, 10000};

typedef struct run {
  qx_dust_network network;
  qx_dust* dust;
  qx_out finished;
  uint32_t first_frame_object;
} run;

static void begin_run(run* r, int32_t columns, int32_t rows, double ppi) {
  reset_fake_gpu();
  memset(r, 0, sizeof *r);
  r->network = measured_network_without_weights();
  r->first_frame_object = gpu.object_count + 1;
  ft_err error;
  r->dust = qx_dust_begin(&r->network, columns, rows, ppi, &error);
  CHECK(r->dust != NULL);
}

static void push_whole_frame(run* r, int32_t columns, int32_t rows) {
  uint8_t* frame = frame_of_one_sample_per_colour(columns, rows, GREY);
  ft_err error;
  CHECK(qx_dust_push(r->dust, frame, (size_t)columns * rows * PIXEL_BYTES,
                     &r->finished, &error) == 0);
  CHECK(qx_dust_end(r->dust, &error) == 0);
  free(frame);
}

static void end_run(run* r) {
  qx_dust_free(r->dust);
  qx_out_free(&r->finished);
}

static const fake_object* frame_buffer(const run* r, uint32_t nth) {
  return object_of(r->first_frame_object + nth);
}

static const fake_event* nth_event(fake_event_kind kind, uint32_t nth) {
  for(uint32_t n = 0; n < gpu.event_count; n++) {
    if(gpu.events[n].kind != kind) continue;
    if(nth-- == 0) return &gpu.events[n];
  }
  CHECK(false);
  return NULL;
}

static uint32_t count_events(fake_event_kind kind) {
  uint32_t count = 0;
  for(uint32_t n = 0; n < gpu.event_count; n++)
    count += gpu.events[n].kind == kind;
  return count;
}

static const char* pipeline_of(const fake_event* event) {
  return object_of(event->object)->pipeline;
}

static bool words_are(const fake_event* event, const uint32_t* want,
                      size_t count) {
  return memcmp(event->words, want, count * sizeof *want) == 0;
}

static bool groups_are(const fake_event* event, uint32_t x, uint32_t y,
                       uint32_t z) {
  return event->groups[0] == x &&
         event->groups[1] == y &&
         event->groups[2] == z;
}

static uint32_t float32_bits(float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof bits);
  return bits;
}

static void test_frames_under_64_pixels_a_side_are_refused(void) {
  ft_err error;
  CHECK(qx_dust_check(64, 64, 6300, &error) == 0);
  CHECK(qx_dust_check(63, 900, 6300, &error) == -1);
  CHECK(strcmp(error.message,
               "a frame of 63 x 900 pixels is too small for dust "
               "removal") == 0);
  CHECK(qx_dust_check(-1, 64, 6300, &error) == -1);
  CHECK(strcmp(error.message,
               "a frame of -1 x 64 pixels is too small for dust "
               "removal") == 0);
}

static void test_unmeasured_ppi_is_refused_listing_the_measured_ones(void) {
  ft_err error;
  CHECK(qx_dust_check(640, 480, 1000, &error) == -1);
  CHECK(strcmp(error.message,
               "dust removal is not measured at 1000 ppi (only 525, 1220, "
               "1730, 2450, 3000, 3460, 4000, 4800, 6300)") == 0);
}

static void test_refusal_writes_ppi_as_js_string_does(void) {
  ft_err error;
  CHECK(qx_dust_check(640, 480, 1220.5, &error) == -1);
  CHECK(strstr(error.message, " at 1220.5 ppi ") != NULL);
  CHECK(qx_dust_check(640, 480, NAN, &error) == -1);
  CHECK(strstr(error.message, " at NaN ppi ") != NULL);
  CHECK(qx_dust_check(640, 480, -0.0, &error) == -1);
  CHECK(strstr(error.message, " at 0 ppi ") != NULL);
  CHECK(qx_dust_check(640, 480, -INFINITY, &error) == -1);
  CHECK(strstr(error.message, " at -Infinity ppi ") != NULL);
}

static void test_begin_refuses_as_its_check_does_before_the_gpu(void) {
  reset_fake_gpu();
  qx_dust_network network = measured_network_without_weights();
  uint32_t objects_before = gpu.object_count;
  ft_err error;
  CHECK(qx_dust_begin(&network, 640, 480, 1000, &error) == NULL);
  CHECK(strstr(error.message, "not measured at 1000 ppi") != NULL);
  CHECK(gpu.object_count == objects_before);
}

static void test_a_gpu_without_room_refuses_and_frees_what_it_made(void) {
  reset_fake_gpu();
  qx_dust_network network = measured_network_without_weights();
  gpu.refuses_buffers = true;
  ft_err error;
  CHECK(qx_dust_begin(&network, 64, 64, 6300, &error) == NULL);
  CHECK(strcmp(error.message,
               "dust removal: the GPU gave no buffer of 10350592 bytes") == 0);
}

static void test_one_tile_buffers_hold_the_largest_tile_band_and_lift(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  const double float_bytes = 4, sample_bytes = 2, lift_pixel_bytes = 8;
  const double span = 512 + 2 * 48, columns = 64, colours = 3;
  CHECK(frame_buffer(&r, 0)->size_bytes == 7 * span * span * float_bytes);
  CHECK(frame_buffer(&r, 1)->size_bytes == 4435968);
  const size_t conv[] = {23658496, 11829248, 4435968, 1108992, 277248};
  const size_t pool[] = {5914624, 2957312, 1108992, 277248};
  uint32_t at = 2;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    CHECK(frame_buffer(&r, at + k)->size_bytes == conv[k]);
    CHECK(frame_buffer(&r, at + QX_DUST_LEVELS + k)->size_bytes == conv[k]);
    if(k > 0)
      CHECK(frame_buffer(&r, at + 2 * QX_DUST_LEVELS + k - 1)->size_bytes ==
            pool[k - 1]);
  }
  at += 3 * QX_DUST_LEVELS - 1;
  const fake_object* band = frame_buffer(&r, at++);
  CHECK(band->size_bytes == 624 * columns * colours * sample_bytes);
  CHECK(band->usage_bits == (QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_DST));
  for(int lift = 0; lift < 2; lift++) {
    const fake_object* buffer = frame_buffer(&r, at++);
    CHECK(buffer->size_bytes == 576 * columns * lift_pixel_bytes);
    CHECK(buffer->usage_bits ==
          (QX_NET_GPU_STORAGE | QX_NET_GPU_COPY_SRC | QX_NET_GPU_COPY_DST));
  }
  for(int plane = 0; plane < 5; plane++)
    CHECK(frame_buffer(&r, at++)->size_bytes == 49152);
  for(int planes = 0; planes < 3; planes++)
    CHECK(frame_buffer(&r, at++)->size_bytes == 147456);
  CHECK(frame_buffer(&r, at++)->size_bytes == 49152);
  const fake_object* read = frame_buffer(&r, at++);
  CHECK(read->size_bytes == 49152 &&
        read->usage_bits == (QX_NET_GPU_MAP_READ | QX_NET_GPU_COPY_DST));
  const fake_object* uniforms = frame_buffer(&r, at++);
  CHECK(uniforms->size_bytes == UNIFORM_BYTES &&
        uniforms->usage_bits == (QX_NET_GPU_UNIFORM | QX_NET_GPU_COPY_DST));
  CHECK(frame_buffer(&r, at)->is_bind_group);
  end_run(&r);
}

static void test_every_buffer_is_whole_16_bytes_and_at_least_16(void) {
  run r;
  begin_run(&r, 65, 65, 6300);
  for(uint32_t id = r.first_frame_object; id <= gpu.object_count; id++) {
    const fake_object* buffer = object_of(id);
    if(buffer->is_bind_group) continue;
    CHECK(buffer->size_bytes >= 16 && buffer->size_bytes % 16 == 0);
  }
  end_run(&r);
}

static void test_free_releases_every_buffer_and_bind_group_it_made(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  uint32_t made = gpu.object_count;
  qx_dust_free(r.dust);
  for(uint32_t id = r.first_frame_object; id <= made; id++)
    CHECK(object_of(id)->is_released);
  CHECK(!object_of(r.network.weights_buffer)->is_released);
  CHECK(made - r.first_frame_object + 1 == 30 + 27 + 15);
}

static void test_band_samples_fill_whole_u32s(void) {
  run r;
  begin_run(&r, 65, 65, 6300);
  push_whole_frame(&r, 65, 65);
  const fake_event* band = nth_event(EVENT_WRITE, 0);
  CHECK(band->object == r.first_frame_object + 16);
  CHECK(band->length_bytes == (65 * 65 * 3 + 1) * SAMPLE_BYTES);
  end_run(&r);
}

static void test_one_tile_row_waits_for_the_whole_frame(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  uint8_t* frame = frame_of_one_sample_per_colour(64, 64, GREY);
  ft_err error;
  CHECK(qx_dust_push(r.dust, frame, 63 * 64 * PIXEL_BYTES, &r.finished,
                     &error) == 0);
  CHECK(gpu.event_count == 0 && r.finished.length == 0);
  CHECK(qx_dust_end(r.dust, &error) == -1);
  CHECK(strcmp(error.message,
               "dust removal: the frame ended at row 63 of 64") == 0);
  CHECK(qx_dust_push(r.dust, frame + 63 * 64 * PIXEL_BYTES, 64 * PIXEL_BYTES,
                     &r.finished, &error) == 0);
  CHECK(r.finished.length == 64 * 64 * PIXEL_BYTES);
  CHECK(count_events(EVENT_COPY) == 1);
  CHECK(qx_dust_end(r.dust, &error) == 0);
  free(frame);
  end_run(&r);
}

static void test_rows_must_be_whole_and_no_more_than_the_frame(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  uint8_t* frame = frame_of_one_sample_per_colour(64, 65, GREY);
  ft_err error;
  CHECK(qx_dust_push(r.dust, frame, 64 * PIXEL_BYTES + 2, &r.finished,
                     &error) == -1);
  CHECK(strcmp(error.message, "dust removal: not whole rows") == 0);
  CHECK(qx_dust_push(r.dust, frame, 65 * 64 * PIXEL_BYTES, &r.finished,
                     &error) == -1);
  CHECK(strcmp(error.message, "dust removal: more than the frame's 64 rows") ==
        0);
  free(frame);
  end_run(&r);
}

static void test_a_failed_read_says_so(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  gpu.fails_reads = true;
  uint8_t* frame = frame_of_one_sample_per_colour(64, 64, GREY);
  ft_err error;
  CHECK(qx_dust_push(r.dust, frame, 64 * 64 * PIXEL_BYTES, &r.finished,
                     &error) == -1);
  CHECK(strcmp(error.message, "dust removal: the GPU gave no repaired rows") ==
        0);
  free(frame);
  end_run(&r);
}

static void test_tile_dispatches_prep_2_blurs_4_pools_18_convs_a_head(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  push_whole_frame(&r, 64, 64);
  CHECK(count_events(EVENT_DISPATCH) == 1 + 2 + 4 + 18 + 1 + 13);
  const uint32_t blur_y[] = {64, 64, 3, 1, 0, 64, 16, 0, 0, 12288};
  CHECK(strcmp(pipeline_of(nth_event(EVENT_DISPATCH, 2)), "dust/blur") == 0);
  CHECK(words_are(nth_event(EVENT_DISPATCH, 2), blur_y, 10));
  const fake_event* head = nth_event(EVENT_DISPATCH, 25);
  CHECK(strcmp(pipeline_of(head), "dust/head") == 0);
  CHECK(object_of(head->object)->storage[2] == r.first_frame_object + 17);
  const uint32_t head_words[] = {64, 64, 0, 0,      64,    64,
                                 64, 0,  0, 301200, 301248};
  CHECK(words_are(head, head_words, 11));
  end_run(&r);
}

static float density_of(uint16_t sample) {
  float transmittance = (float)(sample / 65535.0);
  return (float)-log10(transmittance > 1e-5 ? (double)transmittance : 1e-5);
}

static void test_prep_takes_each_colours_median_density(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  push_whole_frame(&r, 64, 64);
  const fake_event* prep = nth_event(EVENT_DISPATCH, 0);
  CHECK(strcmp(pipeline_of(prep), "dust/prep") == 0);
  const uint32_t prep_words[] = {64,
                                 0,
                                 0,
                                 64,
                                 64,
                                 float32_bits(density_of(GREY[0])),
                                 float32_bits(density_of(GREY[1])),
                                 float32_bits(density_of(GREY[2])),
                                 0};
  CHECK(words_are(prep, prep_words, 9));
  end_run(&r);
}

static void test_an_even_count_takes_the_mean_of_both_middle_densities(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  uint8_t* frame = frame_of_one_sample_per_colour(64, 64, GREY);
  for(size_t pixel = 0; pixel < 64 * 32; pixel++) {
    frame[pixel * PIXEL_BYTES] = 0;
    frame[pixel * PIXEL_BYTES + 1] = 0;
  }
  ft_err error;
  CHECK(qx_dust_push(r.dust, frame, 64 * 64 * PIXEL_BYTES, &r.finished,
                     &error) == 0);
  float mean = (float)(((double)density_of(0) + density_of(GREY[0])) / 2);
  CHECK(nth_event(EVENT_DISPATCH, 0)->words[5] == float32_bits(mean));
  free(frame);
  end_run(&r);
}

static void test_first_up_conv_at_level_3_8x8_reads_level_4_4x4(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  push_whole_frame(&r, 64, 64);
  const fake_event* up = nth_event(EVENT_DISPATCH, 17);
  CHECK(strcmp(pipeline_of(up), "dust/conv") == 0);
  CHECK(groups_are(up, 1, 1, 3));
  const qx_dust_model* network = &r.network.shapes_without_weights;
  const uint32_t up_words[] = {8,
                               8,
                               48,
                               48,
                               48,
                               network->weights_offset_floats[10] / 4,
                               network->biases_offset_floats[10],
                               1,
                               4,
                               4,
                               1};
  CHECK(words_are(up, up_words, 11));
  end_run(&r);
}

static void test_one_tile_repair_is_one_sub_band_of_13_dispatches(void) {
  run r;
  begin_run(&r, 64, 64, 6300);
  push_whole_frame(&r, 64, 64);
  CHECK(count_events(EVENT_READ) == 1);
  CHECK(nth_event(EVENT_READ, 0)->length_bytes == 24576);
  const fake_event* copy = nth_event(EVENT_COPY, 0);
  CHECK(copy->length_bytes == 24576 && copy->to_object == copy->object + 1);
  const uint32_t grow[] = {64, 64, 0, 64, 0, 0, 0, 64, 2, 5242852};
  CHECK(strcmp(pipeline_of(nth_event(EVENT_DISPATCH, 28)), "dust/dilate") == 0);
  CHECK(words_are(nth_event(EVENT_DISPATCH, 28), grow, 10));
  const uint32_t colour_y[] = {64, 64, 3, 1, 0, 64, 16, 55, 0, 0};
  CHECK(words_are(nth_event(EVENT_DISPATCH, 37), colour_y, 10));
  const fake_event* out = nth_event(EVENT_DISPATCH, 38);
  CHECK(strcmp(pipeline_of(out), "dust/out") == 0);
  CHECK(groups_are(out, 24, 1, 1));
  CHECK(r.finished.length == 24576);
  end_run(&r);
}

static void test_repair_reach_covers_spots_grows_and_both_blurs(void) {
  const uint32_t spots_shader_reach_rows = 5;
  const uint32_t spot_grow_rows = 2, gate_edge_grow_rows = 1;
  qx_dust_kernel_span spans[QX_DUST_BLUR_COUNT];
  float taps[QX_DUST_BLUR_TAPS_MOST];
  qx_dust_blur_kernels(spans, taps, QX_DUST_BLUR_TAPS_MOST);
  CHECK(QX_DUST_REPAIR_REACH_ROWS >=
        spots_shader_reach_rows +
          spot_grow_rows +
          spans[QX_DUST_BLUR_COLOUR_SMOOTHING].radius_taps +
          gate_edge_grow_rows +
          spans[QX_DUST_BLUR_GATE_EDGE].radius_taps);
}

static uint32_t tiles_before(uint32_t nth_prep) {
  uint32_t preps = 0;
  for(uint32_t n = 0; n < gpu.event_count; n++) {
    const fake_event* event = &gpu.events[n];
    if(event->kind == EVENT_DISPATCH &&
       strcmp(pipeline_of(event), "dust/prep") == 0)
      if(preps++ == nth_prep) return n;
  }
  return gpu.event_count;
}

static void test_a_1100_by_1300_frame_at_3000_ppi(void) {
  run r;
  begin_run(&r, 1100, 1300, 3000);
  uint8_t* frame = frame_of_one_sample_per_colour(1100, 1300, GREY);
  ft_err error;
  size_t row = 1100 * PIXEL_BYTES;
  CHECK(qx_dust_push(r.dust, frame, 559 * row, &r.finished, &error) == 0);
  CHECK(count_events(EVENT_SUBMIT) == 0);
  CHECK(qx_dust_push(r.dust, frame + 559 * row, (1072 - 559) * row, &r.finished,
                     &error) == 0);
  CHECK(r.finished.length == 992 * row);
  CHECK(qx_dust_push(r.dust, frame + 1072 * row, (1300 - 1072) * row,
                     &r.finished, &error) == 0);
  CHECK(r.finished.length == 1300 * row);
  CHECK(count_events(EVENT_DISPATCH) == 9 * 26 + (4 + 4 + 3) * 13);
  CHECK(count_events(EVENT_COPY) == 2 + 11);
  const fake_event* carry = nth_event(EVENT_COPY, 4);
  const size_t lift_row_bytes = 1100 * 8;
  CHECK(carry->offset_bytes == 448 * lift_row_bytes &&
        carry->to_offset_bytes == 0 &&
        carry->length_bytes == 64 * lift_row_bytes);
  CHECK(carry->object == r.first_frame_object + 17 &&
        carry->to_object == r.first_frame_object + 18);
  const fake_event* last_prep = &gpu.events[tiles_before(5)];
  const uint32_t prep[] = {1100, 976, 16, 124, 608};
  CHECK(words_are(last_prep, prep, 5));
  CHECK(last_prep->words[8] == 1049166468);
  CHECK(groups_are(last_prep, 8, 38, 1));
  const fake_event* accept =
    nth_event(EVENT_DISPATCH, 3 * 26 + 4 * 13 + 3 * 26);
  CHECK(strcmp(pipeline_of(accept), "dust/accept") == 0);
  CHECK(object_of(accept->object)->storage[0] == r.first_frame_object + 18);
  const uint32_t accept_words[] = {1100, 192, 448, 1300, 448, 448, 480, 128};
  CHECK(words_are(accept, accept_words, 8));
  CHECK(groups_are(accept, 69, 12, 1));
  CHECK(nth_event(EVENT_READ, 10)->length_bytes == 52 * 3300 * 2);
  CHECK(qx_dust_end(r.dust, &error) == 0);
  free(frame);
  end_run(&r);
}

static void test_the_finished_rows_follow_the_reads_in_order(void) {
  run r;
  begin_run(&r, 1100, 1300, 3000);
  push_whole_frame(&r, 1100, 1300);
  size_t at = 0;
  for(uint32_t n = 0; n < count_events(EVENT_READ); n++) {
    size_t rows = n == 10 ? 52 : 128;
    if(n == 3) rows = 96;
    CHECK(r.finished.bytes[at] == n + 1);
    at += rows * 1100 * PIXEL_BYTES;
  }
  CHECK(at == r.finished.length);
  end_run(&r);
}

static void test_scale_bits_are_node_fround_of_log2_6300_over_ppi_over_4(void) {
  const double ppis[] = {525, 1220, 1730, 2450, 3000, 3460, 4000, 4800, 6300};
  const uint32_t bits[] = {1063612423, 1058510086, 1055828621,
                           1051617458, 1049166468, 1046304026,
                           1042793763, 1036574164, 0};
  for(size_t n = 0; n < sizeof ppis / sizeof ppis[0]; n++) {
    run r;
    begin_run(&r, 64, 64, ppis[n]);
    push_whole_frame(&r, 64, 64);
    CHECK(nth_event(EVENT_DISPATCH, 0)->words[8] == bits[n]);
    end_run(&r);
  }
}

static uint8_t* read_whole_file_malloced(const char* path, size_t* length) {
  FILE* file = fopen(path, "rb");
  CHECK(file != NULL);
  fseek(file, 0, SEEK_END);
  *length = (size_t)ftell(file);
  fseek(file, 0, SEEK_SET);
  uint8_t* bytes = malloc(*length);
  CHECK(bytes != NULL && fread(bytes, 1, *length, file) == *length);
  fclose(file);
  return bytes;
}

static void test_the_network_uploads_its_weights_and_every_kernel_tap(void) {
  reset_fake_gpu();
  size_t length = 0;
  uint8_t* bytes =
    read_whole_file_malloced(DUST_BIN_FROM_ENGINE_DIRECTORY, &length);
  qx_dust_network network;
  ft_err error;
  CHECK(qx_dust_network_open(bytes, length, &network, &error) == 0);
  const fake_object* weights = object_of(network.weights_buffer);
  CHECK(weights->size_bytes == 301252 * 4);
  char hex[FT_SHA256_HEX_BYTES];
  ft_sha256_hex(weights->sha256_of_first_write, hex);
  CHECK(strcmp(hex,
               "417df30e54adc120eade8cd8a7c0b949cf80e1987db84e3f97e8dc9bc"
               "8df9a21") == 0);
  CHECK(object_of(network.kernels_buffer)->size_bytes == 22 * 16);
  CHECK(nth_event(EVENT_WRITE, 1)->length_bytes == 88 * 4);
  CHECK(network.ellipse_bits_by_radius[2] == 5242852);
  CHECK(network.blur_kernels[QX_DUST_BLUR_COLOUR_SMOOTHING].first_tap_index ==
        55);
  qx_dust_network_close(&network);
  CHECK(object_of(1)->is_released && object_of(2)->is_released);
  bytes[99] ^= 1;
  CHECK(qx_dust_network_open(bytes, length, &network, &error) == -1);
  CHECK(strstr(error.message,
               "dust.bin is not the dust network this page was "
               "measured with (SHA-256 ") == error.message);
  free(bytes);
}

static void test_without_a_gpu_the_network_never_opens(void) {
  reset_fake_gpu();
  gpu.refuses_buffers = true;
  size_t length = 0;
  uint8_t* bytes =
    read_whole_file_malloced(DUST_BIN_FROM_ENGINE_DIRECTORY, &length);
  qx_dust_network network;
  ft_err error;
  CHECK(qx_dust_network_open(bytes, length, &network, &error) == -1);
  CHECK(strcmp(error.message,
               "dust removal: the GPU gave no buffer of 1205008 bytes") == 0);
  CHECK(network.weights_buffer == 0 && network.kernels_buffer == 0);
  free(bytes);
}

int main(void) {
  test_frames_under_64_pixels_a_side_are_refused();
  test_unmeasured_ppi_is_refused_listing_the_measured_ones();
  test_refusal_writes_ppi_as_js_string_does();
  test_begin_refuses_as_its_check_does_before_the_gpu();
  test_a_gpu_without_room_refuses_and_frees_what_it_made();
  test_one_tile_buffers_hold_the_largest_tile_band_and_lift();
  test_every_buffer_is_whole_16_bytes_and_at_least_16();
  test_free_releases_every_buffer_and_bind_group_it_made();
  test_band_samples_fill_whole_u32s();
  test_one_tile_row_waits_for_the_whole_frame();
  test_rows_must_be_whole_and_no_more_than_the_frame();
  test_a_failed_read_says_so();
  test_tile_dispatches_prep_2_blurs_4_pools_18_convs_a_head();
  test_prep_takes_each_colours_median_density();
  test_an_even_count_takes_the_mean_of_both_middle_densities();
  test_first_up_conv_at_level_3_8x8_reads_level_4_4x4();
  test_one_tile_repair_is_one_sub_band_of_13_dispatches();
  test_repair_reach_covers_spots_grows_and_both_blurs();
  test_a_1100_by_1300_frame_at_3000_ppi();
  test_the_finished_rows_follow_the_reads_in_order();
  test_scale_bits_are_node_fround_of_log2_6300_over_ppi_over_4();
  test_the_network_uploads_its_weights_and_every_kernel_tap();
  test_without_a_gpu_the_network_never_opens();
  return TEST_DONE();
}
