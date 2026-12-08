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

#include "radio_internal.h"
#include "settings.h"
#include "trx.h"

// trxCheckFrequencyInAmateurBand(): off, the legacy default bands (also 220 MHz), the CPS bands (VHF, UHF)
static bool in_band_limits(uint32_t frequency)
{
    static const uint32_t limits[3][2] = {{14400000, 14800000}, {22200000, 22500000}, {42000000, 45000000}};

    if (settings.tx_freq_limited == 0) {
        return true;
    }
    for (int band = 0; band < 3; band++) {
        if ((band == 1) && (settings.tx_freq_limited != 1)) {
            continue;
        }
        if ((frequency >= limits[band][0]) && (frequency <= limits[band][1])) {
            return true;
        }
    }
    return false;
}

// A frequency the radio may transmit on (the hardware's bands and the band limits of the settings)
bool tx_frequency_ok(uint32_t frequency)
{
    return trx_locked() && codeplug_frequency_can_transmit(frequency) && in_band_limits(frequency);
}

radio_tx_check_t tx_check(const codeplug_channel_t *c, bool valid)
{
    if (!trx_locked()) {
        return RADIO_TX_RF_NO_LOCK;
    }
    if (!valid) {
        return RADIO_TX_NO_CHANNEL;
    }
    if (codeplug_channel_rx_only(c)) {
        return RADIO_TX_RX_ONLY;
    }
    if (!codeplug_mode_can_transmit(c->mode)) {
        return RADIO_TX_RX_MODE;
    }
    if (!codeplug_frequency_can_transmit(c->tx_freq) || !in_band_limits(c->tx_freq)) {
        return RADIO_TX_OUT_OF_BAND;
    }
    if ((c->mode == CODEPLUG_MODE_M17) || (c->mode == CODEPLUG_MODE_YSF) || (c->mode == CODEPLUG_MODE_DSTAR)) {
        char name[9];

        codeplug_get_radio_name(name);
        if (!codeplug_name_is_callsign(name)) {
            return RADIO_TX_NO_CALLSIGN;
        }
    }
    return RADIO_TX_OK;
}

// For the UI: the channel asked for (the radio task checks the one it tunes when the PTT comes)
radio_tx_check_t radio_tx_check(void)
{
    return tx_check(&rs.requested, rs.has_requested);
}
