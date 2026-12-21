/************************************************************************************
* @file     : portflag.h
* @brief    : Flag record port: page addresses and flash access for the app.
* @details  : The flag core (flag.c / flag.h) is a copy of VentVCMBoot module/flag; only this port differs.
* @author   : Stellan
* @date     : 2026-12-16
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#ifndef PORTFLAG_H
#define PORTFLAG_H

#include <stdint.h>

#include "gd32f4xx_libopt.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FLAG_PORT_PAGE_A        BOOT_FLAG_PAGE_A
#define FLAG_PORT_PAGE_B        BOOT_FLAG_PAGE_B
#define FLAG_PORT_PAGE_SIZE     BOOT_FLAG_PAGE_SIZE

/** Erase one page. Returns FLAG_STATUS_OK or FLAG_STATUS_ERASE. */
int8_t flagPortErasePage(uint32_t addr);

/** Program and read back len byte. Returns FLAG_STATUS_OK or FLAG_STATUS_PROGRAM. */
int8_t flagPortProgram(uint32_t addr, const void *data, uint32_t len);

#ifdef __cplusplus
}
#endif
#endif
/**************************End of file********************************/
