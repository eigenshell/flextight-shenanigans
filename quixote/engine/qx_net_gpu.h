/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_NET_GPU_H
#define QX_NET_GPU_H

#include <stddef.h>
#include <stdint.h>

#define QX_NET_GPU_MAP_READ 0x1u
#define QX_NET_GPU_COPY_SRC 0x4u
#define QX_NET_GPU_COPY_DST 0x8u
#define QX_NET_GPU_UNIFORM 0x40u
#define QX_NET_GPU_STORAGE 0x80u

#ifdef __wasm__
#define QX_NET_GPU_IMPORT(name) \
  __attribute__((import_module("qx_gpu"), import_name(name)))
#else
#define QX_NET_GPU_IMPORT(name)
#endif

QX_NET_GPU_IMPORT("net_buffer")
uint32_t qx_net_gpu_buffer(size_t size_bytes, uint32_t usage_bits);

QX_NET_GPU_IMPORT("net_write")
void qx_net_gpu_write(uint32_t buffer, size_t offset_bytes, const void* bytes,
                      size_t length_bytes);

QX_NET_GPU_IMPORT("net_bind")
uint32_t qx_net_gpu_bind(const char* pipeline_name, uint32_t uniform_buffer,
                         size_t uniform_offset_bytes,
                         size_t uniform_length_bytes,
                         const uint32_t* storage_buffers,
                         uint32_t storage_buffer_count);

QX_NET_GPU_IMPORT("net_dispatch")
void qx_net_gpu_dispatch(uint32_t bind_group, uint32_t workgroups_x,
                         uint32_t workgroups_y, uint32_t workgroups_z);

QX_NET_GPU_IMPORT("net_copy")
void qx_net_gpu_copy(uint32_t from_buffer, size_t from_offset_bytes,
                     uint32_t to_buffer, size_t to_offset_bytes,
                     size_t length_bytes);

QX_NET_GPU_IMPORT("net_submit")
void qx_net_gpu_submit(void);

QX_NET_GPU_IMPORT("net_read")
int32_t qx_net_gpu_read(uint32_t map_read_buffer, size_t length_bytes,
                        void* into);

QX_NET_GPU_IMPORT("net_release")
void qx_net_gpu_release(uint32_t buffer_or_bind_group);

#endif
