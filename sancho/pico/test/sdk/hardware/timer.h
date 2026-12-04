/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_HARDWARE_TIMER_H
#define SDK_FAKE_HARDWARE_TIMER_H

#include <stdbool.h>

#include "pico/time.h"

typedef void (*hardware_alarm_callback_t)(unsigned int alarm_num);

int hardware_alarm_claim_unused(bool required);

void hardware_alarm_set_callback(unsigned int alarm_num,
                                 hardware_alarm_callback_t callback);

bool hardware_alarm_set_target(unsigned int alarm_num, absolute_time_t t);

void hardware_alarm_cancel(unsigned int alarm_num);

#endif
