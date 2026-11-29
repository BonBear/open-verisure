/* Host stub of the Silicon Labs device header for tests/test_smoke_firmware.c: the last two
 * flash pages (the GW-SD3 counter log) map onto a RAM array, see em_msc.h. */
#ifndef EM_DEVICE_H
#define EM_DEVICE_H

#include <stdint.h>

#define FLASH_PAGE_SIZE  2048u
#define FLASH_SIZE       (256u * 1024u)

extern uint32_t g_host_flash[2u * FLASH_PAGE_SIZE / 4u];

/* FLASH_BASE + FLASH_SIZE - 2 pages == &g_host_flash[0] */
#define FLASH_BASE  ((uintptr_t)g_host_flash - (FLASH_SIZE - 2u * FLASH_PAGE_SIZE))

#endif /* EM_DEVICE_H */
