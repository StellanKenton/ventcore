/************************************************************************************
* @file     : flag.c
* @brief    : Boot / app flag records in two alternating flash pages.
* @details  : One record per page. A write always goes to the page that does not hold the latest record:
*             erase it, program the record, and only then take it as the latest. The page with the
*             latest record is never erased or programmed, whatever the moment of a power loss.
* @author   : Stellan
* @date     : 2026-12-02
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#include "flag.h"

#include <string.h>

#include "crc.h"
#include "portflag.h"

static stFlagRec gFlagRec;                          /* latest valid record, all zero when none */
static uint32_t gFlagPage = FLAG_PORT_PAGE_B;       /* page holding gFlagRec; B when none, so A is written first */

/* Take the record of the page when it is valid and newer than the cached one. */
static void flagLoadPage(uint32_t page)
{
    stFlagRec lRec;

    /* Copy once and check only the copy: a page cut off in an erase or program can hold bits that read
       differently each time, so checking the flash and then copying it again could keep data the CRC never saw. */
    (void)memcpy(&lRec, (const void *)page, sizeof(lRec));
    if ((lRec.magic == FLAG_MAGIC) && (lRec.recCrc == crc32Calc(&lRec, FLAG_REC_CRC_LEN)) &&
        (lRec.seq > gFlagRec.seq)) {
        (void)memcpy(&gFlagRec, &lRec, sizeof(gFlagRec));
        gFlagPage = page;
    }
}

void flagInit(void)
{
    (void)memset(&gFlagRec, 0, sizeof(gFlagRec));
    gFlagPage = FLAG_PORT_PAGE_B;
    flagLoadPage(FLAG_PORT_PAGE_A);
    flagLoadPage(FLAG_PORT_PAGE_B);
}

const stFlagRec *flagGet(void)
{
    return &gFlagRec;
}

int8_t flagWrite(const stFlagRec *rec)
{
    const uint32_t lPage = (gFlagPage == FLAG_PORT_PAGE_A) ? FLAG_PORT_PAGE_B : FLAG_PORT_PAGE_A;
    stFlagRec lRec;

    if (rec == NULL) {
        return FLAG_STATUS_PARAM;
    }

    (void)memcpy(&lRec, rec, sizeof(lRec));
    lRec.magic = FLAG_MAGIC;
    lRec.seq = gFlagRec.seq + 1U;
    lRec.recCrc = crc32Calc(&lRec, FLAG_REC_CRC_LEN);

    /* Always erase, even a page that reads blank: an interrupted erase can look blank and still be weak. */
    if (flagPortErasePage(lPage) != FLAG_STATUS_OK) {
        return FLAG_STATUS_ERASE;
    }
    if (flagPortProgram(lPage, &lRec, sizeof(lRec)) != FLAG_STATUS_OK) {
        return FLAG_STATUS_PROGRAM;
    }

    (void)memcpy(&gFlagRec, &lRec, sizeof(gFlagRec));
    gFlagPage = lPage;

    return FLAG_STATUS_OK;
}

/**************************End of file********************************/
