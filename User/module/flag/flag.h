/************************************************************************************
* @file     : flag.h
* @brief    : Boot / app flag records in two alternating flash pages.
* @details  : core: 32-byte records with magic, sequence number and CRC, one record per page at offset 0.
*             Every write erases and programs the page that does not hold the latest record, so a power
*             loss during a write never touches that record. No MCU dependency, the app copies flag.* as
*             is and provides its own portflag.*.
* @author   : Stellan
* @date     : 2026-12-02
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#ifndef FLAG_H
#define FLAG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FLAG_MAGIC              0xA5A5A5A5U

/* Status codes: 1 success, negative failure. */
#define FLAG_STATUS_OK          ((int8_t)1)
#define FLAG_STATUS_PARAM       ((int8_t)-1)
#define FLAG_STATUS_ERASE       ((int8_t)-2)
#define FLAG_STATUS_PROGRAM     ((int8_t)-3)

/* One record; little endian, layout shared with the app and the flag page generator. */
typedef struct {
    uint32_t magic;             /* FLAG_MAGIC */
    uint32_t seq;               /* +1 per record, the largest valid one is the latest */
    uint8_t upgradeReq;         /* 1: app asked the boot to wait for an image */
    uint8_t appValid;           /* 1: image in the app region passed its CRC */
    uint8_t bootFailCnt;        /* +1 by the boot before each jump, cleared by the app */
    uint8_t rsvd0;
    uint32_t imgVersion;
    uint32_t imgSize;           /* byte */
    uint32_t imgCrc;            /* CRC32 of the image */
    uint32_t rsvd1;
    uint32_t recCrc;            /* CRC32 of bytes [0, FLAG_REC_CRC_LEN) */
} stFlagRec;

_Static_assert(sizeof(stFlagRec) == 32U, "stFlagRec must be 32 bytes");

/* Bytes covered by recCrc: everything in front of it. */
#define FLAG_REC_CRC_LEN        ((uint32_t)offsetof(stFlagRec, recCrc))

/** Read both pages and cache the latest valid record; with none, cache an all-zero record (seq 0). */
void flagInit(void);

/** Cached latest record; seq == 0 means flash holds no valid record. Valid after flagInit(). */
const stFlagRec *flagGet(void);

/**
 * Write a record: copy flagGet(), change the wanted fields and pass it in. The module fills magic,
 * seq (cached seq + 1) and recCrc, then erases and programs the other page. On failure the cached
 * record is unchanged and still in flash. The page erase stalls code running from flash (45 ms typical).
 */
int8_t flagWrite(const stFlagRec *rec);

#ifdef __cplusplus
}
#endif
#endif
/**************************End of file********************************/
