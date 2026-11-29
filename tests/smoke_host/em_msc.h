/* Host stub of emlib MSC for tests/test_smoke_firmware.c: NOR semantics (a write can only clear
 * bits, an erase sets a page to 0xFF) plus failure injection, implemented in the test file. */
#ifndef EM_MSC_H
#define EM_MSC_H

#include <stdint.h>

typedef enum {
  mscReturnOk = 0,
  mscReturnInvalidAddr = -1,
  mscReturnTimeOut = -3,
} MSC_Status_TypeDef;

void MSC_Init(void);
void MSC_Deinit(void);
MSC_Status_TypeDef MSC_WriteWord(uint32_t *address, void const *data, uint32_t numBytes);
MSC_Status_TypeDef MSC_ErasePage(uint32_t *startAddress);

#endif /* EM_MSC_H */
