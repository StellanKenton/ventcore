/************************************************************************************
* @file     : flash.h
* @brief    : Internal flash access for the boot flag pages only.
* @details  : The app never erases or programs its own region or the boot; only the two flag pages
*             shared with VentVCMBoot. An erase stalls code running from flash (45 ms typical).
* @author   : Stellan
* @date     : 2026-12-16
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#ifndef USER_BSP_FLASH_H
#define USER_BSP_FLASH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FLASH_STATUS_OK         ((int8_t)1)
#define FLASH_STATUS_RANGE      ((int8_t)-1)
#define FLASH_STATUS_ERASE      ((int8_t)-2)
#define FLASH_STATUS_PROGRAM    ((int8_t)-3)
#define FLASH_STATUS_VERIFY     ((int8_t)-4)

/** Erase one flag page; addr must be BOOT_FLAG_PAGE_A or BOOT_FLAG_PAGE_B. Task context. */
int8_t flashErasePage(uint32_t addr);

/** Program len byte at addr word by word and read back; addr and len 4-byte aligned, inside one flag page. */
int8_t flashProgram(uint32_t addr, const void *data, uint32_t len);

#ifdef __cplusplus
}
#endif
#endif
/**************************End of file********************************/
