// SPDX-License-Identifier: Apache-2.0
/* Native-preview stand-in for FreeRTOS.h: only the types and constants the
 * shared controller sources use. The mutex implementation lives in
 * platform_pc.c (pthreads). */
#pragma once

#include <stdint.h>

typedef int BaseType_t;
typedef unsigned int TickType_t;

#define pdTRUE ((BaseType_t)1)
#define pdFALSE ((BaseType_t)0)
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)