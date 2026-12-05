// Under the real satellite screen (satellite_screen.c, the SATELLITE_SCREEN program): the time shown, APRS, the polar
// plot of the GPS screen (counted: the track is worked out once a pass, #104) and the transmit screen it opens.
#include <string.h>

#include "harness.h"
#include "satellite_fakes.h"

#include "aprs.h"
#include "datetime.h"
#include "gps_screen.h"
#include "tx_screen.h"

int32_t fake_shown_offset; // datetime_shown() - datetime_now(): the time zone
bool fake_aprs_sending;
char fake_aprs_satellite[16];
int fake_aprs_satellite_sends;
int fake_sky_points;
codeplug_channel_t fake_tx_channel;
char fake_tx_label[32];
char fake_tx_title[32];
int fake_tx_opens;

uint32_t datetime_shown(void) { return datetime_now() + (uint32_t)fake_shown_offset; }

// days to a civil date (H. Hinnant, chrono-Compatible Low-Level Date Algorithms)
void datetime_to_fields(uint32_t seconds, datetime_fields_t *f)
{
    int64_t z = (int64_t)(seconds / 86400) + 719468;
    int64_t era = z / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t m = (mp < 10) ? mp + 3 : mp - 9;

    f->year = (uint16_t)(yoe + era * 400 + (m <= 2));
    f->month = (uint8_t)m;
    f->day = (uint8_t)(doy - (153 * mp + 2) / 5 + 1);
    f->hour = (uint8_t)((seconds / 3600) % 24);
    f->minute = (uint8_t)((seconds / 60) % 60);
    f->second = (uint8_t)(seconds % 60);
}

bool aprs_is_sending(void) { return fake_aprs_sending; }
void aprs_send_satellite(const char *name)
{
    strncpy(fake_aprs_satellite, name, sizeof(fake_aprs_satellite) - 1);
    fake_aprs_satellite_sends++;
}

void gps_screen_draw_sky(int32_t cx, int32_t cy, int32_t r, bool labels)
{
    (void)cx;
    (void)cy;
    (void)r;
    (void)labels;
}

void gps_screen_sky_point(int32_t cx, int32_t cy, int32_t r, int32_t azimuth, int32_t elevation, int32_t *x,
                          int32_t *y)
{
    (void)r;
    fake_sky_points++;
    *x = cx + azimuth / 10;
    *y = cy - elevation / 2;
}

void tx_screen_open(const char *label, const char *title, const codeplug_channel_t *channel)
{
    strncpy(fake_tx_label, label, sizeof(fake_tx_label) - 1);
    strncpy(fake_tx_title, title, sizeof(fake_tx_title) - 1);
    fake_tx_channel = *channel;
    fake_tx_opens++;
}
