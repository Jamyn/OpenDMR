/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the
 *    following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

// The GPS position Yaesu radios send in the DT fields of a YSF V/D frame (ysf/facts.md, the
// reverse-engineered layout in YSFGateway GPS.cpp and urfd-ng YSFGps.cpp): DN (V/D mode 2) has it
// in DT1/DT2 (FN6/FN7, 10 bytes each); V/D mode 1 in DT1..DT5 (FN3..FT, 20 bytes each). Short
// (22 62) and long (47 64) positions; latitude and longitude as digits; an end marker 0x03 and
// an 8-bit sum. The bytes' meanings outside the position are not documented.
#ifndef DM32_YSF_GPS_H
#define DM32_YSF_GPS_H

#include <stdbool.h>
#include <stdint.h>

// A complete position packet: 20 bytes, short GPS (22 62) from an FTM-100D-style radio.
#define YSF_GPS_DT_LEN 20

// A received packet, len bytes (the reassembled DT1..DTn), into 1/100000 degree, + north / + east.
// false: no end marker/sum, another signature, or an out-of-range digit.
bool ysf_gps_decode(const uint8_t *buf, unsigned len, int32_t *latitude_e5, int32_t *longitude_e5);

// A position into a 20-byte packet (DT1 + DT2). false: outside the range the format can carry.
bool ysf_gps_encode(int32_t latitude_e5, int32_t longitude_e5, uint8_t out[YSF_GPS_DT_LEN]);

// One DN call: reset() at its start, add_vd2() with each frame's 10-byte DCH. true: a position
// was completed by this frame (fn == ft); *latitude_e5 / *longitude_e5 set.
void ysf_gps_reset(void);
bool ysf_gps_add_vd2(uint8_t fn, uint8_t ft, const uint8_t dch[10], int32_t *latitude_e5, int32_t *longitude_e5);

// The same for V/D mode 1: 20-byte DCHs, FN3..FNft.
bool ysf_gps_add_vd1(uint8_t fn, uint8_t ft, const uint8_t dch[20], int32_t *latitude_e5, int32_t *longitude_e5);

#endif
