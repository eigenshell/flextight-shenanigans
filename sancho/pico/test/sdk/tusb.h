/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_TUSB_H
#define SDK_FAKE_TUSB_H

#include <stdbool.h>
#include <stdint.h>

#define CFG_TUD_NET_MTU 1514

bool tud_ready(void);

void tud_mount_cb(void);

void tud_umount_cb(void);

void tud_suspend_cb(bool remote_wakeup_en);

void tud_resume_cb(void);

void tud_task(void);

bool tud_network_can_xmit(uint16_t size);

void tud_network_xmit(void* ref, uint16_t arg);

void tud_network_recv_renew(void);

bool tud_network_recv_cb(const uint8_t* src, uint16_t size);

uint16_t tud_network_xmit_cb(uint8_t* dst, void* ref, uint16_t arg);

#endif
