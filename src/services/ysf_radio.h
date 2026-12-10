/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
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
#ifndef YSF_RADIO_H
#define YSF_RADIO_H

#include <stdbool.h>
#include <stdint.h>

// The YSF (System Fusion) receiver and transmitter (ysf/README.md): the HR_C7000's recording of the discriminator
// (8 kHz) demodulated in software (p25_demod.c with YSF's sync: the same C4FM at 4800 symbols/s), the dibits into
// ysf_core.c, the V/D mode 2 ("DN") AMBE+2 frames through our vocoder to the speaker through the prompt FIFO.
// Transmits V/D mode 2 from the radio's callsign to ALL. Voice FR ("VW", IMBE) is received as a call (shown) but not
// played. Started by radio.c on a YSF channel, once the RF and the modem are set up as for DMR.

typedef struct {
    bool active;   // a call is being received
    bool muted;    // not V/D mode 1 or 2 (VW, data): not played
    char src[11];  // the caller ("" not known yet: late entry before its FN 1 frame)
    char dst[11];
    uint8_t dgid;  // its DG-ID (the FICH's squelch code)
    bool has_location;      // its GPS position, from the DT fields (ysf_gps.c)
    int32_t latitude_e5;    // 1/100000 degree, + north (position.h)
    int32_t longitude_e5;   // ... + east
} ysf_call_t;

void ysf_radio_start(void);
void ysf_radio_stop(void);
bool ysf_radio_call(ysf_call_t *out);     // the call now (false: none)
bool ysf_radio_heard_within(uint32_t ms); // a frame decoded in the last ms (the scan)
// The channel's DG-ID (tx_target_apply()): transmitted; any received (the call's shown)
void ysf_radio_set_dgid(uint8_t dgid);
// Our position in the DN calls (the DT1/DT2 fields): on when the option and APRS are on (radio_tx.c). The
// position itself is read at each transmission from position_own().
void ysf_radio_set_gps(bool on);
void ysf_radio_transmit(bool on);
bool ysf_radio_transmitting(void);
// Send a Wires-X room command as DTMF in V/D mode 2 frames (a one-shot transmission, the PTT held by the receiver's
// task). code: 0 - 15 ("0123456789ABCD*#"), 0xFF after the last one; e.g. {15, 1, 2, 3, 4, 5, 0xFF} for "#12345".
// The DG-ID of the call is not changed. false: no YSF receiver running, nothing pending, or an empty code.
bool ysf_radio_send_dtmf(const uint8_t *code);

// A standalone position beacon (no voice): two DN cycles with DT1/DT2, sent by the receiver's task.
// false: no usable position, the radio name has no callsign, a DTMF/GPS transmission is already pending,
// or the YSF receiver is busy. The result: gps_busy() while it is on the air, then gps_ok().
// A PTT pressed while it goes out cuts the beacon short (gps_ok() false).
bool ysf_radio_send_gps_position(int32_t latitude_e5, int32_t longitude_e5);
bool ysf_radio_gps_busy(void);
bool ysf_radio_gps_ok(void);

// counters, read over the cable
typedef struct {
    uint32_t halves, missed_halves, busy_us_max;
    uint32_t frames, fich_bad, dch_bad, voice_frames, rep_err, rep_bits, lost, calls, other_dgid;
    uint32_t pcm_drops, underruns, dec_us_max, demod_syncs;
} ysf_radio_stats_t;
extern volatile ysf_radio_stats_t ysf_radio_stats;

#endif
