/************************************************************************************
* @file     : upgrade.h
* @brief    : App side of the board upgrade: GET_INFO, ENTER_UPGRADE and the boot fail count.
* @details  : MainID 0xA6 frames from the MCM carry cmd + data instead of sub-IDs, so
*             ProtocolProcessRxData() hands them to upgradeRequest() before the sub-ID parser.
*             Replies go out on MainID 0xA3 as cmd | 0x80 + status + data (same as VentVCMBoot
*             app/comm). Image transfer is the boot's job; the app answers every other command 0x02.
*             A flag page erase stalls code running from flash for about 45 ms, so records are
*             written only while no ventilation mode runs.
* @author   : Stellan
* @date     : 2026-12-21
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#ifndef USER_APP_UPGRADE_H
#define USER_APP_UPGRADE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Commands and reply status (Word spec chapter 5). */
#define UPGRADE_CMD_GET_INFO        0x01U
#define UPGRADE_CMD_ENTER_UPGRADE   0x02U
#define UPGRADE_RSP_FLAG            0x80U       /* reply cmd = request cmd | flag */
#define UPGRADE_RSP_OK              0x00U
#define UPGRADE_RSP_PARAM           0x01U       /* wrong request length */
#define UPGRADE_RSP_STATE           0x02U       /* command not valid in the app */
#define UPGRADE_RSP_CONDITION       0x03U       /* ENTER_UPGRADE refused: ventilation is running */
#define UPGRADE_RSP_MAX             16U         /* byte, GET_INFO reply is 15 */
#define UPGRADE_FRAME_MAX           32U         /* byte, a whole reply frame */

/* GET_INFO identity, must match VentVCMBoot app/upgrade/upgrade.h. */
#define UPGRADE_MODE_APP            1U
#define UPGRADE_BOARD_ID            2U          /* VCM */
#define UPGRADE_HW_VER              ((uint16_t)((0U << 8) | 4U))    /* V0.4, not yet confirmed for the VCM */
#define UPGRADE_BOOT_VER_UNKNOWN    0U          /* the app cannot read the boot version */
#define UPGRADE_APP_VER_NONE        0xFFFFFFFFU /* no valid flag record */

#define UPGRADE_PROTOCOL_INSTANCE   0U          /* protocol instance of the MCM link */
#define UPGRADE_STABLE_MS           10000U      /* ms of running before the boot fail count is cleared */
#define UPGRADE_ENTER_DELAY_MS      100U        /* ms from the ENTER_UPGRADE reply to the reset */

/** CommTask, once before the protocol runs: read the flag record. */
void upgradeInit(void);

/** CommTask (protocol RX): one MainID 0xA6 request, req = cmd + data, len >= 1. */
void upgradeRequest(const uint8_t *req, uint8_t len);

/** CommTask, every period: reset into the boot after ENTER_UPGRADE, clear the fail count once stable. */
void upgradeProcess(uint32_t nowMs);

#ifdef __cplusplus
}
#endif
#endif
/**************************End of file********************************/
