/************************************************************************************
* @file     : portflag.c
* @brief    : Flag record port for the app.
* @details  : Only CommTask (app/upgrade) writes records, so no lock is taken; a second writer
*             must add one here.
* @author   : Stellan
* @date     : 2026-12-16
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#include "portflag.h"

#include "flag.h"
#include "flash.h"

int8_t flagPortErasePage(uint32_t addr)
{
    return (flashErasePage(addr) == FLASH_STATUS_OK) ? FLAG_STATUS_OK : FLAG_STATUS_ERASE;
}

int8_t flagPortProgram(uint32_t addr, const void *data, uint32_t len)
{
    return (flashProgram(addr, data, len) == FLASH_STATUS_OK) ? FLAG_STATUS_OK : FLAG_STATUS_PROGRAM;
}

/**************************End of file********************************/
