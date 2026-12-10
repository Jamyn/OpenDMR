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

// YSF GPS positions: the DT fields of DN and V/D mode 1 (ysf_gps.h, ysf/facts.md). The layout is
// the one YSFGateway (GPS.cpp) and urfd-ng (YSFGps.cpp) decode; the bytes the gateways ignore are
// filled with the values seen from a real FTM-100D. Pure integer code, also built on the PC.
#include <string.h>

#include "ysf_gps.h"

#define GPS_SIGNATURE_SHORT 0x2262u
#define GPS_SIGNATURE_LONG  0x4764u
#define GPS_END             0x03u

// Hundredths of a minute -> 1/100000 degree: 1 / 6000 degree = 100000 / 6000 = 50 / 3 e5.
static int32_t to_e5(uint32_t hundredths)
{
    return (int32_t)(((int64_t)hundredths * 100000 + 3000) / 6000);
}

bool ysf_gps_decode(const uint8_t *buf, unsigned len, int32_t *latitude_e5, int32_t *longitude_e5)
{
    unsigned end = 0;
    bool valid = false;

    if (!buf || (len < 14)) {
        return false;
    }
    // The end marker and the 8-bit sum: the last 03 whose following byte is the sum of everything
    // up to and including it.
    for (unsigned i = len - 2; i > 0; i--) {
        if (buf[i] == GPS_END) {
            unsigned sum = 0;

            for (unsigned j = 0; j <= i; j++) {
                sum += buf[j];
            }
            if ((uint8_t)sum == buf[i + 1]) {
                end = i;
                valid = true;
                break;
            }
        }
    }
    if (!valid || (end < 13)) {
        return false;
    }
    if (((buf[1] << 8) | buf[2]) != GPS_SIGNATURE_SHORT && ((buf[1] << 8) | buf[2]) != GPS_SIGNATURE_LONG) {
        return false;
    }
    // The position digits: the high nibble is 3 or 5 on every one of these bytes.
    for (unsigned i = 5; i < 11; i++) {
        uint8_t high = buf[i] & 0xF0;

        if ((high != 0x50) && (high != 0x30)) {
            return false;
        }
    }

    unsigned lat_deg = (unsigned)(((buf[5] & 0x0F) * 10) + (buf[6] & 0x0F));
    unsigned lat_min = (unsigned)(((buf[7] & 0x0F) * 10) + (buf[8] & 0x0F));
    unsigned lat_frac = (unsigned)(((buf[9] & 0x0F) * 10) + (buf[10] & 0x0F));

    if (((buf[5] & 0x0F) > 9) || ((buf[6] & 0x0F) > 9) || (lat_deg > 89) || ((buf[7] & 0x0F) > 9) ||
        ((buf[8] & 0x0F) > 9) || (lat_min > 59) || ((buf[9] & 0x0F) > 9) || ((buf[10] & 0x0F) > 9) ||
        (lat_frac > 99)) {
        return false;
    }

    int lat_dir;
    switch (buf[8] & 0xF0) {
        case 0x50: lat_dir = 1; break;  // N
        case 0x30: lat_dir = -1; break; // S
        default: return false;
    }

    unsigned lon_deg;
    uint8_t x = buf[11];

    switch (buf[9] & 0xF0) {
        case 0x50: // 0 - 9, 100 - 179
            if ((x >= 0x76) && (x <= 0x7F)) {
                lon_deg = (unsigned)(x - 0x76);
            } else if ((x >= 0x6C) && (x <= 0x75)) {
                lon_deg = 100u + (unsigned)(x - 0x6C);
            } else if ((x >= 0x26) && (x <= 0x6B)) {
                lon_deg = 110u + (unsigned)(x - 0x26);
            } else {
                return false;
            }
            break;
        case 0x30: // 10 - 99
            if ((x >= 0x26) && (x <= 0x7F)) {
                lon_deg = 10u + (unsigned)(x - 0x26);
            } else {
                return false;
            }
            break;
        default:
            return false;
    }

    unsigned lon_min;
    x = buf[12];
    if ((x >= 0x58) && (x <= 0x61)) {
        lon_min = (unsigned)(x - 0x58);
    } else if ((x >= 0x26) && (x <= 0x57)) {
        lon_min = 10u + (unsigned)(x - 0x26);
    } else {
        return false;
    }

    x = buf[13];
    if ((x < 0x1C) || (x > 0x7F)) {
        return false;
    }
    unsigned lon_frac = (unsigned)(x - 0x1C);

    int lon_dir;
    switch (buf[10] & 0xF0) {
        case 0x30: lon_dir = 1; break;  // E
        case 0x50: lon_dir = -1; break; // W
        default: return false;
    }

    uint32_t lat_hundredths = (((uint32_t)lat_deg * 60u) + lat_min) * 100u + lat_frac;
    uint32_t lon_hundredths = (((uint32_t)lon_deg * 60u) + lon_min) * 100u + lon_frac;

    if (latitude_e5) {
        *latitude_e5 = lat_dir * to_e5(lat_hundredths);
    }
    if (longitude_e5) {
        *longitude_e5 = lon_dir * to_e5(lon_hundredths);
    }
    return true;
}

bool ysf_gps_encode(int32_t latitude_e5, int32_t longitude_e5, uint8_t out[YSF_GPS_DT_LEN])
{
    // 90 and 180 degrees are not in the format (the decoder's maximum is 89 / 179). Checked before
    // the absolute value so INT32_MIN cannot overflow it.
    if ((latitude_e5 <= -9000000) || (latitude_e5 >= 9000000) || (longitude_e5 <= -18000000) ||
        (longitude_e5 >= 18000000)) {
        return false;
    }

    int32_t lat_abs = (latitude_e5 < 0) ? -latitude_e5 : latitude_e5;
    int32_t lon_abs = (longitude_e5 < 0) ? -longitude_e5 : longitude_e5;

    uint32_t lat_hundredths = (uint32_t)(((int64_t)lat_abs * 6000 + 50000) / 100000);
    uint32_t lon_hundredths = (uint32_t)(((int64_t)lon_abs * 6000 + 50000) / 100000);

    if ((lat_hundredths >= 90u * 6000u) || (lon_hundredths >= 180u * 6000u)) {
        return false;
    }

    unsigned lat_deg = lat_hundredths / 6000u;
    unsigned lat_rem = lat_hundredths % 6000u;
    unsigned lat_min = lat_rem / 100u;
    unsigned lat_frac = lat_rem % 100u;

    unsigned lon_deg = lon_hundredths / 6000u;
    unsigned lon_rem = lon_hundredths % 6000u;
    unsigned lon_min = lon_rem / 100u;
    unsigned lon_frac = lon_rem % 100u;

    out[0] = 0x19; // the message's first byte: not documented; the gateways ignore it
    out[1] = 0x22; // short GPS
    out[2] = 0x62;
    out[3] = 0x5F;
    out[4] = 0x29; // radio model: FTM-100D
    out[5] = (uint8_t)(0x50 | (lat_deg / 10u));
    out[6] = (uint8_t)(0x30 | (lat_deg % 10u));
    out[7] = (uint8_t)(0x50 | (lat_min / 10u));
    out[8] = (uint8_t)(((latitude_e5 < 0) ? 0x30 : 0x50) | (lat_min % 10u));

    uint8_t lon_group = ((lon_deg < 10u) || (lon_deg >= 100u)) ? 0x50 : 0x30;

    out[9] = (uint8_t)(lon_group | (lat_frac / 10u));
    out[10] = (uint8_t)(((longitude_e5 < 0) ? 0x50 : 0x30) | (lat_frac % 10u));

    if (lon_deg < 10u) {
        out[11] = (uint8_t)(0x76 + lon_deg);
    } else if (lon_deg < 100u) {
        out[11] = (uint8_t)(0x26 + (lon_deg - 10u));
    } else if (lon_deg < 110u) {
        out[11] = (uint8_t)(0x6C + (lon_deg - 100u));
    } else {
        out[11] = (uint8_t)(0x26 + (lon_deg - 110u));
    }

    out[12] = (uint8_t)((lon_min < 10u) ? (0x58 + lon_min) : (0x26 + (lon_min - 10u)));
    out[13] = (uint8_t)(0x1C + lon_frac);

    // Unknown to the gateways; the values seen from a real radio.
    out[14] = 0x6C;
    out[15] = 0x20;
    out[16] = 0x1C;
    out[17] = 0x20;
    out[18] = GPS_END;

    uint8_t sum = 0;
    for (unsigned i = 0; i < YSF_GPS_DT_LEN - 1; i++) {
        sum = (uint8_t)(sum + out[i]);
    }
    out[19] = sum;
    return true;
}

/* ---- the reassembly of a call ---- */

static struct {
    uint8_t buf[100]; // V/D mode 1: DT1..DT5; DN uses the first 20
    bool have_dt1;    // DN: FN6 seen
} gps;

void ysf_gps_reset(void)
{
    memset(&gps, 0, sizeof(gps));
}

bool ysf_gps_add_vd2(uint8_t fn, uint8_t ft, const uint8_t dch[10], int32_t *latitude_e5, int32_t *longitude_e5)
{
    if (fn == 6) {
        memcpy(gps.buf, dch, 10);
        gps.have_dt1 = true;
        return false;
    }
    if ((fn == 7) && (ft >= 7) && gps.have_dt1) {
        memcpy(gps.buf + 10, dch, 10);
        gps.have_dt1 = false;
        return ysf_gps_decode(gps.buf, 20, latitude_e5, longitude_e5);
    }
    return false;
}

bool ysf_gps_add_vd1(uint8_t fn, uint8_t ft, const uint8_t dch[20], int32_t *latitude_e5, int32_t *longitude_e5)
{
    if ((fn < 3) || (fn > ft) || (ft > 7)) {
        return false;
    }
    memcpy(gps.buf + (fn - 3) * 20, dch, 20);
    if (fn != ft) {
        return false;
    }
    return ysf_gps_decode(gps.buf, (unsigned)(ft - 2) * 20, latitude_e5, longitude_e5);
}
