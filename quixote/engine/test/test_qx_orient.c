/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "qx_net_gpu.h"
#include "qx_orient.h"
#include "test/ftest.h"

#define MOST_FAKE_OBJECTS 64
#define MOST_DISPATCHES 64
#define PIPELINE_NAME_BYTES 32
#define UNIFORM_SLOT_BYTES 256

typedef struct fake_object {
  bool is_bind_group;
  bool is_released;
  size_t size_bytes;
  uint32_t usage_bits;
  char pipeline[PIPELINE_NAME_BYTES];
  size_t uniform_offset_bytes;
  uint32_t storage[8];
  uint32_t storage_count;
} fake_object;

typedef struct fake_dispatch {
  uint32_t bind_group;
  uint32_t groups[3];
} fake_dispatch;

static struct {
  fake_object objects[MOST_FAKE_OBJECTS];
  uint32_t object_count;
  fake_dispatch dispatches[MOST_DISPATCHES];
  uint32_t dispatch_count;
  uint32_t submits;
  uint32_t copies;
  size_t input_bytes_written;
  float answers[QX_ORIENT_CLASSES][QX_ORIENT_CLASSES];
  uint32_t reads;
  bool refuses_buffers;
  bool fails_reads;
} gpu;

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
  (void)bytes;
  CHECK(written->is_bind_group == false);
  CHECK(offset_bytes + length_bytes <= written->size_bytes);
  if(length_bytes == 3 * 256 * 256 * 4) gpu.input_bytes_written += length_bytes;
}

uint32_t qx_net_gpu_bind(const char* pipeline_name, uint32_t uniform_buffer,
                         size_t uniform_offset_bytes,
                         size_t uniform_length_bytes,
                         const uint32_t* storage_buffers,
                         uint32_t storage_buffer_count) {
  CHECK(object_of(uniform_buffer)->usage_bits & QX_NET_GPU_UNIFORM);
  CHECK(uniform_offset_bytes % UNIFORM_SLOT_BYTES == 0);
  CHECK(uniform_length_bytes == 64);
  CHECK(gpu.object_count < MOST_FAKE_OBJECTS);
  fake_object* group = &gpu.objects[gpu.object_count++];
  group->is_bind_group = true;
  snprintf(group->pipeline, sizeof group->pipeline, "%s", pipeline_name);
  group->uniform_offset_bytes = uniform_offset_bytes;
  memcpy(group->storage, storage_buffers,
         storage_buffer_count * sizeof *storage_buffers);
  group->storage_count = storage_buffer_count;
  return gpu.object_count;
}

void qx_net_gpu_dispatch(uint32_t bind_group, uint32_t workgroups_x,
                         uint32_t workgroups_y, uint32_t workgroups_z) {
  CHECK(object_of(bind_group)->is_bind_group);
  CHECK(gpu.dispatch_count < MOST_DISPATCHES);
  fake_dispatch* dispatch = &gpu.dispatches[gpu.dispatch_count++];
  dispatch->bind_group = bind_group;
  dispatch->groups[0] = workgroups_x;
  dispatch->groups[1] = workgroups_y;
  dispatch->groups[2] = workgroups_z;
}

void qx_net_gpu_copy(uint32_t from_buffer, size_t from_offset_bytes,
                     uint32_t to_buffer, size_t to_offset_bytes,
                     size_t length_bytes) {
  CHECK(object_of(from_buffer)->usage_bits & QX_NET_GPU_COPY_SRC);
  CHECK(object_of(to_buffer)->usage_bits & QX_NET_GPU_MAP_READ);
  CHECK(from_offset_bytes == 0);
  CHECK(to_offset_bytes ==
        gpu.copies % QX_ORIENT_CLASSES * QX_ORIENT_CLASSES * sizeof(float));
  CHECK(length_bytes == QX_ORIENT_CLASSES * sizeof(float));
  gpu.copies++;
}

void qx_net_gpu_submit(void) { gpu.submits++; }

int32_t qx_net_gpu_read(uint32_t map_read_buffer, size_t length_bytes,
                        void* into) {
  CHECK(object_of(map_read_buffer)->usage_bits & QX_NET_GPU_MAP_READ);
  if(gpu.fails_reads) return -1;
  CHECK(length_bytes == sizeof gpu.answers);
  memcpy(into, gpu.answers, sizeof gpu.answers);
  gpu.reads++;
  return 0;
}

void qx_net_gpu_release(uint32_t buffer_or_bind_group) {
  fake_object* released = object_of(buffer_or_bind_group);
  CHECK(released->is_released == false);
  released->is_released = true;
}

static void make_model(qx_orient_model* model) {
  memset(model, 0, sizeof *model);
  model->cutoff = 0.5f;
  model->layer_count = 4;
  qx_orient_layer first = {
    QX_ORIENT_LAYER_CONV, 3, 4, 3, 2, true, 256, 128, 0, 108};
  qx_orient_layer second = {
    QX_ORIENT_LAYER_CONV, 4, 70, 1, 2, false, 128, 64, 112, 392};
  qx_orient_layer gap = {
    QX_ORIENT_LAYER_GAP, 70, 70, 0, 0, false, 64, 1, 462, 462};
  qx_orient_layer linear = {
    QX_ORIENT_LAYER_LINEAR, 70, 4, 0, 0, false, 1, 1, 462, 742};
  model->layers[0] = first;
  model->layers[1] = second;
  model->layers[2] = gap;
  model->layers[3] = linear;
  model->most_activation_floats = 70 * 64 * 64;
  model->float_count = 746;
  model->malloced_weights_and_biases =
    calloc(model->float_count, sizeof(float));
  CHECK(model->malloced_weights_and_biases != NULL);
}

static void test_the_network_binds_each_layer(void) {
  memset(&gpu, 0, sizeof gpu);
  qx_orient_model model;
  make_model(&model);
  qx_orient_network network;
  ft_err error = {""};
  CHECK(qx_orient_network_open(&model, &network, &error) == 0);
  CHECK(model.malloced_weights_and_biases == NULL);
  const char* const want[] = {"orient/conv", "orient/conv", "orient/gap",
                              "orient/linear"};
  for(uint32_t n = 0; n < 4; n++) {
    fake_object* group = object_of(network.bind_groups[n]);
    CHECK(strcmp(group->pipeline, want[n]) == 0);
    CHECK(group->uniform_offset_bytes == n * UNIFORM_SLOT_BYTES);
  }
  uint32_t first = network.buffers[QX_ORIENT_BUFFER_FIRST_ACTIVATION];
  uint32_t second = network.buffers[QX_ORIENT_BUFFER_SECOND_ACTIVATION];
  CHECK(object_of(network.bind_groups[0])->storage[1] == first);
  CHECK(object_of(network.bind_groups[0])->storage[2] == second);
  CHECK(object_of(network.bind_groups[1])->storage[1] == second);
  CHECK(object_of(network.bind_groups[1])->storage[2] == first);
  CHECK(object_of(network.bind_groups[2])->storage[0] == first);
  CHECK(object_of(first)->size_bytes == 70 * 64 * 64 * 4);
  qx_orient_network_close(&network);
  for(uint32_t id = 1; id <= gpu.object_count; id++) {
    CHECK(object_of(id)->is_released);
  }
}

static void test_a_frame_is_four_turned_passes_whose_logits_vote(void) {
  memset(&gpu, 0, sizeof gpu);
  qx_orient_model model;
  make_model(&model);
  qx_orient_network network;
  ft_err error = {""};
  CHECK(qx_orient_network_open(&model, &network, &error) == 0);
  for(uint32_t turns = 0; turns < QX_ORIENT_CLASSES; turns++) {
    gpu.answers[turns][(1 + QX_ORIENT_CLASSES - turns) % QX_ORIENT_CLASSES] =
      2.0f;
  }
  gpu.answers[0][0] = 3.0f;
  uint8_t rgba[16 * 8 * 4];
  memset(rgba, 128, sizeof rgba);
  float probabilities[QX_ORIENT_CLASSES];
  CHECK(qx_orient_classify(&network, rgba, 16, 8, probabilities, &error) == 0);
  double others = exp(0.75) + 2.0;
  CHECK_NEAR(probabilities[1], exp(2.0) / (exp(2.0) + others), 1e-6);
  CHECK_NEAR(probabilities[0], exp(0.75) / (exp(2.0) + others), 1e-6);
  CHECK(gpu.input_bytes_written == 4 * 3 * 256 * 256 * 4);
  CHECK(gpu.submits == 4 && gpu.copies == 4 && gpu.dispatch_count == 16);
  CHECK(gpu.reads == 1);
  CHECK(gpu.dispatches[0].groups[0] == 16 && gpu.dispatches[0].groups[1] == 16);
  CHECK(gpu.dispatches[0].groups[2] == 4);
  CHECK(gpu.dispatches[1].groups[0] == 8 && gpu.dispatches[1].groups[2] == 70);
  CHECK(gpu.dispatches[2].groups[0] == 2);
  gpu.fails_reads = true;
  CHECK(qx_orient_classify(&network, rgba, 16, 8, probabilities, &error) == -1);
  CHECK(strcmp(error.message, "orientation: the GPU gave no logits") == 0);
  qx_orient_network_close(&network);
}

static void test_without_a_gpu_the_network_never_opens(void) {
  memset(&gpu, 0, sizeof gpu);
  gpu.refuses_buffers = true;
  qx_orient_model model;
  make_model(&model);
  qx_orient_network network;
  ft_err error = {""};
  CHECK(qx_orient_network_open(&model, &network, &error) == -1);
  CHECK(network.is_open == false);
  uint8_t rgba[4] = {0, 0, 0, 0};
  float probabilities[QX_ORIENT_CLASSES];
  CHECK(qx_orient_classify(&network, rgba, 1, 1, probabilities, &error) == -1);
  qx_orient_network_close(&network);
}

int main(void) {
  test_the_network_binds_each_layer();
  test_a_frame_is_four_turned_passes_whose_logits_vote();
  test_without_a_gpu_the_network_never_opens();
  return TEST_DONE();
}
