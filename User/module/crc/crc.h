/************************************************************************************
* @file     : crc.h
* @brief    : CRC16 for the link layer, CRC32 for the image and the flag records.
* @details  : CRC16: poly 0x8005, init 0xFFFF, no reflection, no final XOR (same as ventcore
*             Crc16Compute), check value 0xAEE7. CRC32: CRC-32/ISO-HDLC (zlib crc32), poly
*             0x04C11DB7 reflected, init and final XOR 0xFFFFFFFF, check value 0xCBF43926.
*             Check values are of "123456789". No MCU dependency.
* @author   : Stellan
* @date     : 2026-12-02
* @version  : V1.0.0
* @copyright: Copyright (c) 2026 ResMed. All rights reserved.
***********************************************************************************/
#ifndef CRC_H
#define CRC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CRC16_INIT      ((uint16_t)0xFFFFU)
#define CRC32_INIT      ((uint32_t)0U)      /* zlib style: the init and final XOR are inside crc32Update */

/** Continue a CRC over the next segment; start with CRC16_INIT. data may be unaligned. */
uint16_t crc16Update(uint16_t crc, const void *data, uint32_t len);

/** CRC of one whole block. */
uint16_t crc16Calc(const void *data, uint32_t len);

/** Continue a CRC32 over the next segment; start with CRC32_INIT, pass the previous result after. */
uint32_t crc32Update(uint32_t crc, const void *data, uint32_t len);

/** CRC32 of one whole block, equal to zlib.crc32(data). */
uint32_t crc32Calc(const void *data, uint32_t len);

#ifdef __cplusplus
}
#endif
#endif
/**************************End of file********************************/
