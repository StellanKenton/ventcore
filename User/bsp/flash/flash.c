/************************************************************************************
* @file     : flash.c
* @brief    : Internal flash access for the boot flag pages only.
* @details  : Same FMC sequence as VentVCMBoot bsp/flash, limited to the flag pages.
* @author   : Stellan
* @date     : 2026-12-16
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#include "flash.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "gd32f4xx.h"
#include "gd32f4xx_fmc.h"

/* Unlock the FMC and clear the status flags left by an earlier operation. */
static void flashUnlock(void)
{
    fmc_unlock();
    fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_OPERR | FMC_FLAG_WPERR | FMC_FLAG_PGMERR | FMC_FLAG_PGSERR | FMC_FLAG_RDDERR);
}

static bool flashIsFlagPage(uint32_t addr)
{
    return (addr == BOOT_FLAG_PAGE_A) || (addr == BOOT_FLAG_PAGE_B);
}

int8_t flashErasePage(uint32_t addr)
{
    fmc_state_enum lState;

    if (!flashIsFlagPage(addr)) {
        return FLASH_STATUS_RANGE;
    }
    flashUnlock();
    lState = fmc_page_erase(addr);
    fmc_lock();

    return (lState == FMC_READY) ? FLASH_STATUS_OK : FLASH_STATUS_ERASE;
}

int8_t flashProgram(uint32_t addr, const void *data, uint32_t len)
{
    const uint8_t *lByte = (const uint8_t *)data;
    const uint32_t lPage = addr & ~(BOOT_FLAG_PAGE_SIZE - 1U);
    fmc_state_enum lState = FMC_READY;
    uint32_t lOffset;
    uint32_t lWord;

    if ((data == NULL) || (len == 0U) || (((addr | len) & 0x3U) != 0U) || !flashIsFlagPage(lPage) ||
        (len > (BOOT_FLAG_PAGE_SIZE - (addr - lPage)))) {
        return FLASH_STATUS_RANGE;
    }
    flashUnlock();
    for (lOffset = 0U; (lOffset < len) && (lState == FMC_READY); lOffset += sizeof(lWord)) {
        (void)memcpy(&lWord, &lByte[lOffset], sizeof(lWord));    /* data may be unaligned */
        lState = fmc_word_program(addr + lOffset, lWord);
    }
    fmc_lock();
    if (lState != FMC_READY) {
        return FLASH_STATUS_PROGRAM;
    }

    return (memcmp((const void *)addr, data, len) == 0) ? FLASH_STATUS_OK : FLASH_STATUS_VERIFY;
}

/**************************End of file********************************/
