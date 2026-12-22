// SPDX-License-Identifier: Apache-2.0
/* Native-preview stand-in for ESP-IDF's esp_attr.h. The preview has no
 * PSRAM tier, so the placement attributes are no-ops. */
#pragma once

#define EXT_RAM_BSS_ATTR
#define EXT_RAM_ATTR
#define EXT_RAM_RODATA_ATTR