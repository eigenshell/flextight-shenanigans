/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

#include "qx_cli_gpu.h"
#include "qx_cli_wgsl.h"
#include "qx_net_gpu.h"

#define NO_GPU_OBJECT 0u
#define READ 0
#define READ_REFUSED (-1)
#define PIPELINES_MOST 32
#define SAID_BYTES 512
#define FIRST_OBJECT_ID 1u
#define OBJECTS_AT_FIRST 256u
#define SHARED_WGSL_NAME "common"
#define NETWORK_NAME_BYTES 64
#define VULKAN_HINT_ON_LINUX                                              \
  " (Linux: a Vulkan driver for the graphics card; vulkaninfo --summary " \
  "says what Vulkan sees)"

typedef enum object_kind {
  OBJECT_NONE,
  OBJECT_BUFFER,
  OBJECT_BIND_GROUP
} object_kind;

typedef struct gpu_object {
  object_kind kind;
  WGPUBuffer buffer;
  WGPUBindGroup bind_group;
  WGPUComputePipeline pipeline;
} gpu_object;

typedef struct named_pipeline {
  const char* name;
  WGPUComputePipeline pipeline;
} named_pipeline;

typedef struct gpu_state {
  bool is_open;
  WGPUInstance instance;
  WGPUAdapter adapter;
  WGPUDevice device;
  WGPUQueue queue;
  uint64_t max_buffer_bytes;
  named_pipeline pipelines[PIPELINES_MOST];
  uint32_t pipeline_count;
  gpu_object* objects;
  uint32_t object_room;
  uint32_t next_object;
  WGPUCommandEncoder encoder;
  WGPUComputePassEncoder pass;
  bool is_lost;
  bool has_failed;
  char said[SAID_BYTES];
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES];
} gpu_state;

typedef struct adapter_answer {
  bool is_answered;
  WGPUAdapter adapter;
} adapter_answer;

typedef struct device_answer {
  bool is_answered;
  WGPUDevice device;
  char said[SAID_BYTES];
} device_answer;

typedef struct scope_answer {
  bool is_answered;
  bool has_error;
  char said[SAID_BYTES];
} scope_answer;

typedef struct map_answer {
  bool is_answered;
  bool is_mapped;
} map_answer;

static gpu_state gpu;

static const char* const CPU_ADAPTER_NAMES[] = {"swiftshader", "llvmpipe",
                                                "lavapipe",    "softpipe",
                                                "software",    "basic render"};

static WGPUStringView text_view(const char* text) {
  WGPUStringView view = {text, WGPU_STRLEN};
  return view;
}

static void copy_view(char* into, size_t room, WGPUStringView view) {
  size_t length = view.data == NULL            ? 0
                  : view.length == WGPU_STRLEN ? strlen(view.data)
                                               : view.length;
  if(length >= room) length = room - 1;
  if(length > 0) memcpy(into, view.data, length);
  into[length] = '\0';
}

static void keep_first_failure(WGPUStringView message) {
  if(gpu.has_failed) return;
  gpu.has_failed = true;
  copy_view(gpu.said, sizeof gpu.said, message);
}

static void on_uncaptured_error(WGPUDevice const* device, WGPUErrorType type,
                                WGPUStringView message, void* unused_first,
                                void* unused_second) {
  (void)device;
  (void)type;
  (void)unused_first;
  (void)unused_second;
  keep_first_failure(message);
}

static void on_device_lost(WGPUDevice const* device,
                           WGPUDeviceLostReason reason, WGPUStringView message,
                           void* unused_first, void* unused_second) {
  (void)device;
  (void)unused_first;
  (void)unused_second;
  if(reason == WGPUDeviceLostReason_Destroyed ||
     reason == WGPUDeviceLostReason_CallbackCancelled) {
    return;
  }
  gpu.is_lost = true;
  keep_first_failure(message);
}

static void on_adapter(WGPURequestAdapterStatus status, WGPUAdapter adapter,
                       WGPUStringView message, void* answer_pointer,
                       void* unused) {
  (void)message;
  (void)unused;
  adapter_answer* answer = answer_pointer;
  answer->is_answered = true;
  answer->adapter = status == WGPURequestAdapterStatus_Success ? adapter : NULL;
}

static void on_device(WGPURequestDeviceStatus status, WGPUDevice device,
                      WGPUStringView message, void* answer_pointer,
                      void* unused) {
  (void)unused;
  device_answer* answer = answer_pointer;
  answer->is_answered = true;
  answer->device = status == WGPURequestDeviceStatus_Success ? device : NULL;
  copy_view(answer->said, sizeof answer->said, message);
}

static void on_scope(WGPUPopErrorScopeStatus status, WGPUErrorType type,
                     WGPUStringView message, void* answer_pointer,
                     void* unused) {
  (void)unused;
  scope_answer* answer = answer_pointer;
  answer->is_answered = true;
  answer->has_error =
    status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError;
  copy_view(answer->said, sizeof answer->said, message);
}

static void on_map(WGPUMapAsyncStatus status, WGPUStringView message,
                   void* answer_pointer, void* unused) {
  (void)message;
  (void)unused;
  map_answer* answer = answer_pointer;
  answer->is_answered = true;
  answer->is_mapped = status == WGPUMapAsyncStatus_Success;
}

static void wait_for(const bool* is_answered) {
  while(*is_answered == false) {
    if(gpu.device != NULL) {
      wgpuDevicePoll(gpu.device, true, NULL);
    } else {
      wgpuInstanceProcessEvents(gpu.instance);
    }
  }
}

static void push_scopes_for_one_step(void) {
  wgpuDevicePushErrorScope(gpu.device, WGPUErrorFilter_OutOfMemory);
  wgpuDevicePushErrorScope(gpu.device, WGPUErrorFilter_Validation);
}

static bool pop_scopes_was_refused(char* said, size_t room) {
  bool is_refused = false;
  for(uint32_t scope = 0; scope < 2; scope++) {
    scope_answer answer = {false, false, ""};
    WGPUPopErrorScopeCallbackInfo info =
      WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
    info.mode = WGPUCallbackMode_AllowProcessEvents;
    info.callback = on_scope;
    info.userdata1 = &answer;
    wgpuDevicePopErrorScope(gpu.device, info);
    wait_for(&answer.is_answered);
    if(answer.has_error && is_refused == false && said != NULL) {
      snprintf(said, room, "%s", answer.said);
    }
    is_refused = is_refused || answer.has_error;
  }
  return is_refused;
}

static void append_name_part(char* name, size_t room, WGPUStringView part) {
  char text[QX_CLI_GPU_ADAPTER_NAME_BYTES];
  copy_view(text, sizeof text, part);
  if(text[0] == '\0') return;
  size_t used = strlen(name);
  snprintf(name + used, room - used, "%s%s", used > 0 ? " " : "", text);
}

static bool has_cpu_adapter_name(const char* name) {
  char lower[QX_CLI_GPU_ADAPTER_NAME_BYTES];
  size_t length = strlen(name);
  for(size_t index = 0; index <= length; index++) {
    lower[index] = (char)tolower((unsigned char)name[index]);
  }
  for(size_t index = 0;
      index < sizeof CPU_ADAPTER_NAMES / sizeof CPU_ADAPTER_NAMES[0]; index++) {
    if(strstr(lower, CPU_ADAPTER_NAMES[index]) != NULL) return true;
  }
  return false;
}

static int32_t take_the_adapter(ft_err* error) {
  adapter_answer answer = {false, NULL};
  WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
  options.powerPreference = WGPUPowerPreference_HighPerformance;
  WGPURequestAdapterCallbackInfo info = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
  info.mode = WGPUCallbackMode_AllowProcessEvents;
  info.callback = on_adapter;
  info.userdata1 = &answer;
  wgpuInstanceRequestAdapter(gpu.instance, &options, info);
  wait_for(&answer.is_answered);
  if(answer.adapter == NULL) {
    return ft_fail(error, "wgpu-native found no GPU to run on%s",
                   VULKAN_HINT_ON_LINUX);
  }
  gpu.adapter = answer.adapter;
  WGPUAdapterInfo adapter_info = WGPU_ADAPTER_INFO_INIT;
  if(wgpuAdapterGetInfo(gpu.adapter, &adapter_info) != WGPUStatus_Success) {
    return ft_fail(error, "the GPU adapter says nothing of itself");
  }
  char* name = gpu.adapter_name;
  name[0] = '\0';
  append_name_part(name, sizeof gpu.adapter_name, adapter_info.vendor);
  append_name_part(name, sizeof gpu.adapter_name, adapter_info.architecture);
  append_name_part(name, sizeof gpu.adapter_name, adapter_info.device);
  append_name_part(name, sizeof gpu.adapter_name, adapter_info.description);
  if(name[0] == '\0') {
    snprintf(name, sizeof gpu.adapter_name, "an adapter without a name");
  }
  bool is_cpu = adapter_info.adapterType == WGPUAdapterType_CPU;
  wgpuAdapterInfoFreeMembers(adapter_info);
  if(is_cpu || has_cpu_adapter_name(name)) {
    return ft_fail(error,
                   "wgpu-native runs on the CPU here (%s), not on the "
                   "graphics card%s",
                   name, VULKAN_HINT_ON_LINUX);
  }
  return 0;
}

static int32_t take_the_device(ft_err* error) {
  WGPULimits adapter_limits = WGPU_LIMITS_INIT;
  if(wgpuAdapterGetLimits(gpu.adapter, &adapter_limits) != WGPUStatus_Success) {
    return ft_fail(error, "the GPU adapter gives no limits");
  }
  WGPULimits wanted = WGPU_LIMITS_INIT;
  wanted.maxStorageBufferBindingSize =
    adapter_limits.maxStorageBufferBindingSize;
  wanted.maxBufferSize = adapter_limits.maxBufferSize;
  device_answer answer = {false, NULL, ""};
  WGPUDeviceDescriptor descriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
  descriptor.requiredLimits = &wanted;
  descriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
  descriptor.deviceLostCallbackInfo.callback = on_device_lost;
  descriptor.uncapturedErrorCallbackInfo.callback = on_uncaptured_error;
  WGPURequestDeviceCallbackInfo info = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
  info.mode = WGPUCallbackMode_AllowProcessEvents;
  info.callback = on_device;
  info.userdata1 = &answer;
  wgpuAdapterRequestDevice(gpu.adapter, &descriptor, info);
  wait_for(&answer.is_answered);
  if(answer.device == NULL) {
    answer.said[strcspn(answer.said, "\n")] = '\0';
    return ft_fail(error, "%s gives no device: %s", gpu.adapter_name,
                   answer.said);
  }
  gpu.device = answer.device;
  gpu.queue = wgpuDeviceGetQueue(gpu.device);
  gpu.max_buffer_bytes = adapter_limits.maxBufferSize;
  return 0;
}

static const char* wgsl_or_null(const char* name) {
  for(uint32_t index = 0; index < qx_cli_wgsl_file_count; index++) {
    if(strcmp(qx_cli_wgsl_files[index].pipeline_name, name) == 0) {
      return qx_cli_wgsl_files[index].source_without_its_license_line;
    }
  }
  return NULL;
}

static int32_t compile_one(const char* name, const char* shared,
                           ft_err* error) {
  const char* own = wgsl_or_null(name);
  size_t length = strlen(shared) + strlen(own);
  char* code = malloc(length + 1);
  if(code == NULL) return ft_fail(error, "out of memory");
  snprintf(code, length + 1, "%s%s", shared, own);
  push_scopes_for_one_step();
  WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
  source.code = text_view(code);
  WGPUShaderModuleDescriptor module_descriptor =
    WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
  module_descriptor.nextInChain = &source.chain;
  WGPUShaderModule module =
    wgpuDeviceCreateShaderModule(gpu.device, &module_descriptor);
  WGPUComputePipelineDescriptor pipeline_descriptor =
    WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
  pipeline_descriptor.compute.module = module;
  pipeline_descriptor.compute.entryPoint = text_view("main");
  WGPUComputePipeline pipeline =
    wgpuDeviceCreateComputePipeline(gpu.device, &pipeline_descriptor);
  char said[SAID_BYTES] = "";
  bool is_refused = pop_scopes_was_refused(said, sizeof said);
  wgpuShaderModuleRelease(module);
  free(code);
  if(is_refused) {
    if(pipeline != NULL) wgpuComputePipelineRelease(pipeline);
    return ft_fail(error, "the GPU step %s does not compile: %s", name, said);
  }
  gpu.pipelines[gpu.pipeline_count].name = name;
  gpu.pipelines[gpu.pipeline_count].pipeline = pipeline;
  gpu.pipeline_count++;
  return 0;
}

static const char* shared_wgsl_of(const char* pipeline_name) {
  char shared_name[NETWORK_NAME_BYTES + sizeof SHARED_WGSL_NAME];
  const char* slash = strchr(pipeline_name, '/');
  if(slash == NULL || slash - pipeline_name >= NETWORK_NAME_BYTES) return NULL;
  snprintf(shared_name, sizeof shared_name, "%.*s/%s",
           (int)(slash - pipeline_name), pipeline_name, SHARED_WGSL_NAME);
  return wgsl_or_null(shared_name);
}

static bool is_shared_wgsl(const char* pipeline_name) {
  const char* slash = strchr(pipeline_name, '/');
  return slash != NULL && strcmp(slash + 1, SHARED_WGSL_NAME) == 0;
}

static int32_t compile_the_steps(ft_err* error) {
  for(uint32_t index = 0; index < qx_cli_wgsl_file_count; index++) {
    const char* name = qx_cli_wgsl_files[index].pipeline_name;
    if(is_shared_wgsl(name)) continue;
    const char* shared = shared_wgsl_of(name);
    if(shared == NULL) return ft_fail(error, "no shared WGSL for %s", name);
    if(gpu.pipeline_count == PIPELINES_MOST) {
      return ft_fail(error, "more GPU steps than qx holds");
    }
    if(compile_one(name, shared, error) != 0) return -1;
  }
  return 0;
}

int32_t qx_cli_gpu_open(char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES],
                        ft_err* error) {
  adapter_name[0] = '\0';
  if(gpu.is_open && gpu.is_lost) {
    return ft_fail(error, "the GPU was lost: %s", gpu.said);
  }
  if(gpu.is_open) {
    snprintf(adapter_name, QX_CLI_GPU_ADAPTER_NAME_BYTES, "%s",
             gpu.adapter_name);
    return 0;
  }
  qx_cli_gpu_close();
  WGPUInstanceExtras vulkan_metal_or_dx12_as_browsers_take;
  memset(&vulkan_metal_or_dx12_as_browsers_take, 0,
         sizeof vulkan_metal_or_dx12_as_browsers_take);
  vulkan_metal_or_dx12_as_browsers_take.chain.sType =
    (WGPUSType)WGPUSType_InstanceExtras;
  vulkan_metal_or_dx12_as_browsers_take.backends = WGPUInstanceBackend_Primary;
  WGPUInstanceDescriptor descriptor = WGPU_INSTANCE_DESCRIPTOR_INIT;
  descriptor.nextInChain = &vulkan_metal_or_dx12_as_browsers_take.chain;
  gpu.instance = wgpuCreateInstance(&descriptor);
  if(gpu.instance == NULL) {
    return ft_fail(error, "wgpu-native gives no instance%s",
                   VULKAN_HINT_ON_LINUX);
  }
  if(take_the_adapter(error) != 0 ||
     take_the_device(error) != 0 ||
     compile_the_steps(error) != 0) {
    qx_cli_gpu_close();
    return -1;
  }
  gpu.next_object = FIRST_OBJECT_ID;
  gpu.is_open = true;
  snprintf(adapter_name, QX_CLI_GPU_ADAPTER_NAME_BYTES, "%s", gpu.adapter_name);
  return 0;
}

const char* qx_cli_gpu_failure_or_empty(void) {
  return gpu.has_failed ? gpu.said : "";
}

static void end_the_pass(void) {
  if(gpu.pass == NULL) return;
  wgpuComputePassEncoderEnd(gpu.pass);
  wgpuComputePassEncoderRelease(gpu.pass);
  gpu.pass = NULL;
}

static void release_object(gpu_object* object) {
  if(object->kind == OBJECT_BUFFER) {
    wgpuBufferDestroy(object->buffer);
    wgpuBufferRelease(object->buffer);
  }
  if(object->kind == OBJECT_BIND_GROUP)
    wgpuBindGroupRelease(object->bind_group);
  memset(object, 0, sizeof *object);
}

void qx_cli_gpu_close(void) {
  end_the_pass();
  if(gpu.encoder != NULL) wgpuCommandEncoderRelease(gpu.encoder);
  for(uint32_t id = FIRST_OBJECT_ID; id < gpu.next_object; id++) {
    release_object(&gpu.objects[id]);
  }
  free(gpu.objects);
  for(uint32_t index = 0; index < gpu.pipeline_count; index++) {
    wgpuComputePipelineRelease(gpu.pipelines[index].pipeline);
  }
  if(gpu.queue != NULL) wgpuQueueRelease(gpu.queue);
  if(gpu.device != NULL) wgpuDeviceRelease(gpu.device);
  if(gpu.adapter != NULL) wgpuAdapterRelease(gpu.adapter);
  if(gpu.instance != NULL) wgpuInstanceRelease(gpu.instance);
  memset(&gpu, 0, sizeof gpu);
}

static gpu_object* object_or_null(uint32_t id, object_kind kind) {
  if(gpu.is_open == false || id < FIRST_OBJECT_ID || id >= gpu.next_object) {
    return NULL;
  }
  gpu_object* object = &gpu.objects[id];
  return object->kind == kind ? object : NULL;
}

static uint32_t keep_object(const gpu_object* object) {
  if(gpu.next_object >= gpu.object_room) {
    uint32_t room =
      gpu.object_room == 0 ? OBJECTS_AT_FIRST : 2 * gpu.object_room;
    gpu_object* grown = realloc(gpu.objects, room * sizeof *grown);
    if(grown == NULL) return NO_GPU_OBJECT;
    memset(grown + gpu.object_room, 0,
           (room - gpu.object_room) * sizeof *grown);
    gpu.objects = grown;
    gpu.object_room = room;
  }
  uint32_t id = gpu.next_object++;
  gpu.objects[id] = *object;
  return id;
}

uint32_t qx_net_gpu_buffer(size_t size_bytes, uint32_t usage_bits) {
  if(gpu.is_open == false || gpu.is_lost || size_bytes > gpu.max_buffer_bytes) {
    return NO_GPU_OBJECT;
  }
  push_scopes_for_one_step();
  WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
  descriptor.size = size_bytes;
  descriptor.usage = usage_bits;
  WGPUBuffer buffer = wgpuDeviceCreateBuffer(gpu.device, &descriptor);
  bool is_refused = pop_scopes_was_refused(NULL, 0);
  if(buffer == NULL) return NO_GPU_OBJECT;
  gpu_object object = {OBJECT_BUFFER, buffer, NULL, NULL};
  uint32_t id = is_refused ? NO_GPU_OBJECT : keep_object(&object);
  if(id == NO_GPU_OBJECT) release_object(&object);
  return id;
}

void qx_net_gpu_write(uint32_t buffer, size_t offset_bytes, const void* bytes,
                      size_t length_bytes) {
  gpu_object* object = object_or_null(buffer, OBJECT_BUFFER);
  if(object == NULL) return;
  wgpuQueueWriteBuffer(gpu.queue, object->buffer, offset_bytes, bytes,
                       length_bytes);
}

static const named_pipeline* pipeline_or_null(const char* name) {
  for(uint32_t index = 0; index < gpu.pipeline_count; index++) {
    if(strcmp(gpu.pipelines[index].name, name) == 0) {
      return &gpu.pipelines[index];
    }
  }
  return NULL;
}

uint32_t qx_net_gpu_bind(const char* pipeline_name, uint32_t uniform_buffer,
                         size_t uniform_offset_bytes,
                         size_t uniform_length_bytes,
                         const uint32_t* storage_buffers,
                         uint32_t storage_buffer_count) {
  const named_pipeline* named = pipeline_or_null(pipeline_name);
  gpu_object* uniform = object_or_null(uniform_buffer, OBJECT_BUFFER);
  if(named == NULL || uniform == NULL) return NO_GPU_OBJECT;
  WGPUBindGroupEntry* entries =
    calloc((size_t)storage_buffer_count + 1, sizeof *entries);
  if(entries == NULL) return NO_GPU_OBJECT;
  WGPUBindGroupEntry first = WGPU_BIND_GROUP_ENTRY_INIT;
  first.binding = 0;
  first.buffer = uniform->buffer;
  first.offset = uniform_offset_bytes;
  first.size = uniform_length_bytes;
  entries[0] = first;
  for(uint32_t index = 0; index < storage_buffer_count; index++) {
    gpu_object* storage = object_or_null(storage_buffers[index], OBJECT_BUFFER);
    if(storage == NULL) {
      free(entries);
      return NO_GPU_OBJECT;
    }
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = index + 1;
    entry.buffer = storage->buffer;
    entries[index + 1] = entry;
  }
  WGPUBindGroupLayout layout =
    wgpuComputePipelineGetBindGroupLayout(named->pipeline, 0);
  WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
  descriptor.layout = layout;
  descriptor.entryCount = (size_t)storage_buffer_count + 1;
  descriptor.entries = entries;
  WGPUBindGroup group = wgpuDeviceCreateBindGroup(gpu.device, &descriptor);
  wgpuBindGroupLayoutRelease(layout);
  free(entries);
  if(group == NULL) return NO_GPU_OBJECT;
  gpu_object object = {OBJECT_BIND_GROUP, NULL, group, named->pipeline};
  uint32_t id = keep_object(&object);
  if(id == NO_GPU_OBJECT) release_object(&object);
  return id;
}

static WGPUCommandEncoder encoder(void) {
  if(gpu.encoder == NULL) {
    gpu.encoder = wgpuDeviceCreateCommandEncoder(gpu.device, NULL);
  }
  return gpu.encoder;
}

void qx_net_gpu_dispatch(uint32_t bind_group, uint32_t workgroups_x,
                         uint32_t workgroups_y, uint32_t workgroups_z) {
  gpu_object* bound = object_or_null(bind_group, OBJECT_BIND_GROUP);
  if(bound == NULL) {
    keep_first_failure(text_view("a dispatch of no bind group"));
    return;
  }
  if(gpu.pass == NULL) {
    gpu.pass = wgpuCommandEncoderBeginComputePass(encoder(), NULL);
  }
  wgpuComputePassEncoderSetPipeline(gpu.pass, bound->pipeline);
  wgpuComputePassEncoderSetBindGroup(gpu.pass, 0, bound->bind_group, 0, NULL);
  wgpuComputePassEncoderDispatchWorkgroups(gpu.pass, workgroups_x, workgroups_y,
                                           workgroups_z);
}

void qx_net_gpu_copy(uint32_t from_buffer, size_t from_offset_bytes,
                     uint32_t to_buffer, size_t to_offset_bytes,
                     size_t length_bytes) {
  gpu_object* from = object_or_null(from_buffer, OBJECT_BUFFER);
  gpu_object* to = object_or_null(to_buffer, OBJECT_BUFFER);
  if(from == NULL || to == NULL) {
    keep_first_failure(text_view("a copy of no buffer"));
    return;
  }
  end_the_pass();
  wgpuCommandEncoderCopyBufferToBuffer(encoder(), from->buffer,
                                       from_offset_bytes, to->buffer,
                                       to_offset_bytes, length_bytes);
}

void qx_net_gpu_submit(void) {
  if(gpu.is_open == false) return;
  end_the_pass();
  if(gpu.encoder == NULL) return;
  WGPUCommandBuffer commands = wgpuCommandEncoderFinish(gpu.encoder, NULL);
  wgpuCommandEncoderRelease(gpu.encoder);
  gpu.encoder = NULL;
  wgpuQueueSubmit(gpu.queue, 1, &commands);
  wgpuCommandBufferRelease(commands);
}

int32_t qx_net_gpu_read(uint32_t map_read_buffer, size_t length_bytes,
                        void* into) {
  gpu_object* read = object_or_null(map_read_buffer, OBJECT_BUFFER);
  if(read == NULL || gpu.is_lost || gpu.has_failed) return READ_REFUSED;
  map_answer answer = {false, false};
  WGPUBufferMapCallbackInfo info = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
  info.mode = WGPUCallbackMode_AllowProcessEvents;
  info.callback = on_map;
  info.userdata1 = &answer;
  wgpuBufferMapAsync(read->buffer, WGPUMapMode_Read, 0, length_bytes, info);
  wait_for(&answer.is_answered);
  if(answer.is_mapped == false || gpu.has_failed) return READ_REFUSED;
  const void* mapped =
    wgpuBufferGetConstMappedRange(read->buffer, 0, length_bytes);
  if(mapped == NULL) {
    wgpuBufferUnmap(read->buffer);
    return READ_REFUSED;
  }
  memcpy(into, mapped, length_bytes);
  wgpuBufferUnmap(read->buffer);
  return READ;
}

void qx_net_gpu_release(uint32_t buffer_or_bind_group) {
  if(gpu.is_open == false ||
     buffer_or_bind_group < FIRST_OBJECT_ID ||
     buffer_or_bind_group >= gpu.next_object) {
    return;
  }
  release_object(&gpu.objects[buffer_or_bind_group]);
}
