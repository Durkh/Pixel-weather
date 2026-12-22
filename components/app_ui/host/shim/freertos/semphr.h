// SPDX-License-Identifier: Apache-2.0
/* Native-preview stand-in for FreeRTOS semphr.h: the controller's publish
 * path uses one mutex; implemented over pthread_mutex in platform_pc.c. */
#pragma once

#include <pthread.h>

#include "freertos/FreeRTOS.h"

typedef pthread_mutex_t *SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutex(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks_to_wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex);