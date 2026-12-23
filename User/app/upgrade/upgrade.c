/************************************************************************************
* @file     : upgrade.c
* @brief    : App side of the board upgrade: GET_INFO, ENTER_UPGRADE and the boot fail count.
* @details  : Ported from ventblower app/mcmlink; framing and the TX queue are ventcore's protocol.
*             Everything runs in CommTask, the only writer of the flag record.
* @author   : Stellan
* @date     : 2026-12-21
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#include "upgrade.h"

#include <stdbool.h>
#include <string.h>

#include "gd32f4xx.h"

#include "ProtoclOfMcm.h"
#include "ProtoclOfPackets.h"
#include "ProtoclOfProcess.h"
#include "breathscheduler.h"
#include "flag.h"
#include "log.h"
#include "rtos.h"

static const char *const gUpgradeTag = "upgrade";

static bool gUpgradeStableDone = false;
static bool gUpgradeEnterPending = false;
static uint32_t gUpgradeEnterMs = 0U;

/* Flash writes stall the CPU for the page erase: only while no ventilation mode runs. */
static bool upgradeIsIdle(void)
{
    return breathSchedulerModeGet() == VENT_MD_IDLE;
}

/* Write a flag record while idle; false (nothing written) during ventilation or on a flash error. */
static bool upgradeFlagWrite(const stFlagRec *rec)
{
    int8_t lRet;

    if (!upgradeIsIdle()) {
        return false;
    }
    lRet = flagWrite(rec);
    if (lRet != FLAG_STATUS_OK) {
        LOG_E(gUpgradeTag, "flag write failed (%d)", (int)lRet);
        return false;
    }

    return true;
}

static uint8_t upgradeGetInfo(uint8_t *rsp)
{
    const stFlagRec *lRec = flagGet();
    const uint16_t lHw = UPGRADE_HW_VER;
    const uint32_t lBoot = UPGRADE_BOOT_VER_UNKNOWN;
    /* Same meaning as in the boot: the version the boot installed and checked. */
    const uint32_t lApp = (lRec->appValid == 1U) ? lRec->imgVersion : UPGRADE_APP_VER_NONE;
    uint8_t lPos = 2U;

    rsp[lPos++] = UPGRADE_MODE_APP;
    rsp[lPos++] = UPGRADE_BOARD_ID;
    (void)memcpy(&rsp[lPos], &lHw, sizeof(lHw));
    lPos = (uint8_t)(lPos + sizeof(lHw));
    (void)memcpy(&rsp[lPos], &lBoot, sizeof(lBoot));
    lPos = (uint8_t)(lPos + sizeof(lBoot));
    (void)memcpy(&rsp[lPos], &lApp, sizeof(lApp));
    lPos = (uint8_t)(lPos + sizeof(lApp));
    rsp[lPos++] = lRec->bootFailCnt;

    return lPos;
}

void upgradeInit(void)
{
    const stFlagRec *lRec;

    flagInit();
    lRec = flagGet();
    LOG_I(gUpgradeTag, "flag seq %lu req %u valid %u fail %u ver 0x%08lx", (unsigned long)lRec->seq,
          (unsigned)lRec->upgradeReq, (unsigned)lRec->appValid, (unsigned)lRec->bootFailCnt,
          (unsigned long)lRec->imgVersion);
}

void upgradeRequest(const uint8_t *req, uint8_t len)
{
    uint8_t lRsp[UPGRADE_RSP_MAX];
    uint8_t lFrame[UPGRADE_FRAME_MAX];
    uint8_t lRspLen = 2U;
    uint8_t lStatus = (len == 1U) ? UPGRADE_RSP_OK : UPGRADE_RSP_PARAM;
    uint16_t lFrameLen;

    if (req[0] == UPGRADE_CMD_GET_INFO) {
        lRspLen = (lStatus == UPGRADE_RSP_OK) ? upgradeGetInfo(lRsp) : lRspLen;
    } else if (req[0] == UPGRADE_CMD_ENTER_UPGRADE) {
        lStatus = ((lStatus == UPGRADE_RSP_OK) && !upgradeIsIdle()) ? UPGRADE_RSP_CONDITION : lStatus;
    } else {
        lStatus = UPGRADE_RSP_STATE;
    }
    LOG_D(gUpgradeTag, "rx cmd 0x%02x status 0x%02x", (unsigned)req[0], (unsigned)lStatus);
    lRsp[0] = (uint8_t)(req[0] | UPGRADE_RSP_FLAG);
    lRsp[1] = lStatus;
    lFrameLen = ProtocolCreateDirectData(lFrame, PROTOCOL_ADDR_VCM_TO_MCM, false, PROTOCOL_TX_MID_UPGRADE_INFO,
                                         lRsp, lRspLen);
    if (ProtocolSendData(UPGRADE_PROTOCOL_INSTANCE, PROTOCOL_PRIORITY_HIGH, lFrame, lFrameLen) != PROTOCOL_OK) {
        LOG_W(gUpgradeTag, "reply 0x%02x not queued", (unsigned)lRsp[0]);
    }
    /* The reset waits for the reply to leave; a repeated request only restarts the wait. */
    if ((req[0] == UPGRADE_CMD_ENTER_UPGRADE) && (lStatus == UPGRADE_RSP_OK)) {
        gUpgradeEnterPending = true;
        gUpgradeEnterMs = repRtosGetTickMs();
    }
}

/* Record upgradeReq = 1 and reset: the boot stays and waits for the image. */
static void upgradeEnter(uint32_t nowMs)
{
    stFlagRec lRec;

    if (!gUpgradeEnterPending || ((uint32_t)(nowMs - gUpgradeEnterMs) < UPGRADE_ENTER_DELAY_MS)) {
        return;
    }
    gUpgradeEnterPending = false;
    (void)memcpy(&lRec, flagGet(), sizeof(lRec));
    lRec.upgradeReq = 1U;
    if (!upgradeFlagWrite(&lRec)) {
        LOG_W(gUpgradeTag, "enter upgrade dropped: ventilation started or flag write failed");
        return;     /* the MCM sees no boot within its wait and reports the failure */
    }
    LOG_I(gUpgradeTag, "enter upgrade: reset into the boot");
    (void)repRtosTaskDelayMs(UPGRADE_ENTER_DELAY_MS);  /* let the log leave */
    NVIC_SystemReset();
}

/* Clear the boot fail count once, after UPGRADE_STABLE_MS; waits while ventilation runs. */
static void upgradeStableCheck(uint32_t nowMs)
{
    stFlagRec lRec;

    if (gUpgradeStableDone || (nowMs < UPGRADE_STABLE_MS)) {
        return;
    }
    if ((flagGet()->seq == 0U) || (flagGet()->bootFailCnt == 0U)) {
        gUpgradeStableDone = true;      /* no record, or nothing to clear */
        return;
    }
    (void)memcpy(&lRec, flagGet(), sizeof(lRec));
    lRec.bootFailCnt = 0U;
    if (upgradeFlagWrite(&lRec)) {
        gUpgradeStableDone = true;
        LOG_I(gUpgradeTag, "stable: boot fail count cleared");
    }
}

void upgradeProcess(uint32_t nowMs)
{
    upgradeEnter(nowMs);
    upgradeStableCheck(nowMs);
}

/**************************End of file********************************/
