// APRS position beacons (src/services/aprs.c), PC test. The frame the radio task would send is decoded here on its
// own terms: NRZI, HDLC flags and bit stuffing, the AX.25 FCS (CRC-16/X.25), the address fields and the APRS position
// (APRS101 ch. 8 and 9; the QSY text: aprs.org/info/freqspec.txt). The radio, codeplug, GPS and UI are fakes below.
// pytest -k position, or: ./position_aprs <scenario>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aprs.h"
#include "aprs_dmr.h"
#include "codeplug.h"
#include "dmr.h"
#include "extra_options.h"
#include "gps.h"
#include "hotspot.h"
#include "nxdn_radio.h"
#include "ysf_radio.h"
#include "p25_radio.h"
#include "radio.h"
#include "settings.h"
#include "sound.h"
#include "systime.h"
#include "tones.h"
#include "ui.h"

static int failures;

static void fail(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    printf("FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    failures++;
}

#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fail(__VA_ARGS__);                                                                                         \
        }                                                                                                              \
    } while (0)

/* Fakes */

settings_t settings;
static bool settings_ok = true;
static uint32_t now_ms = 1000;
static codeplug_aprs_config_t configs[CODEPLUG_APRS_CONFIGS_MAX + 1];
static bool config_present[CODEPLUG_APRS_CONFIGS_MAX + 1];
static char radio_name[9] = "VA3XYZ";
static uint32_t own_dmr_id;
static codeplug_channel_t channel;
static bool has_channel = true;
static bool receiving, scanning, transmitting, hotspot;
static bool dmr_in_call, p25_present, p25_active, nxdn_present, nxdn_active;
static uint8_t via = APRS_VIA_AFSK;
static uint32_t gateway;
static gps_data_t gps;

#define REQUESTS 512
static radio_result_t results[REQUESTS];
static radio_request_t next_request = 1;
static bool refuse_afsk, refuse_data;

static uint8_t frame[256];
static uint16_t frame_bit_count;
static bool frame_baud300;
static uint32_t frame_frequency;
static int frames;
static uint32_t frame_time; // ms
static radio_request_t afsk_request;

static const radio_data_t *data_burst;
static int data_bursts;
static radio_request_t data_request;

static struct {
    int32_t lat_e7, lon_e7;
    uint16_t speed, course;
    uint32_t gateway, own_id;
    int calls;
} lrrp;
static bool dmr_start_ok = true, dmr_busy, dmr_failed, repeater_failed;
static int dmr_cancels;

static const int16_t *last_sound;
static int sounds;
static text_id_t last_notice;
static ui_notice_kind_t last_notice_kind;
static int notices;
static ui_event_t last_post;
static int posts;

const int16_t SOUND_ACK[1], SOUND_NACK[1], SOUND_ERROR[1];

uint32_t systime_get_ms(void) { return now_ms; }
bool settings_valid(void) { return settings_ok; }

bool codeplug_get_aprs_config(int index, codeplug_aprs_config_t *config)
{
    if ((index < 1) || (index > CODEPLUG_APRS_CONFIGS_MAX) || !config_present[index]) {
        return false;
    }
    *config = configs[index];
    return true;
}

void codeplug_get_radio_name(char *out) { memcpy(out, radio_name, sizeof(radio_name)); }
uint32_t codeplug_get_dmr_id(void) { return own_dmr_id; }

bool radio_get_channel(codeplug_channel_t *c)
{
    if (has_channel) {
        *c = channel;
    }
    return has_channel;
}

bool radio_is_receiving(void) { return receiving; }
bool radio_is_scanning(void) { return scanning; }
bool radio_is_transmitting(void) { return transmitting; }
bool hotspot_active(void) { return hotspot; }

radio_request_t radio_aprs_send(const uint8_t *bits, uint16_t bit_count, bool baud300, uint32_t frequency)
{
    if (refuse_afsk) {
        return 0;
    }
    memset(frame, 0, sizeof(frame));
    memcpy(frame, bits, (bit_count + 7U) / 8U);
    frame_bit_count = bit_count;
    frame_baud300 = baud300;
    frame_frequency = frequency;
    frame_time = now_ms;
    frames++;
    afsk_request = next_request++;
    results[afsk_request] = RADIO_PENDING;
    return afsk_request;
}

radio_request_t radio_data_send(const radio_data_t *burst)
{
    if (refuse_data) {
        return 0;
    }
    data_burst = burst;
    data_bursts++;
    data_request = next_request++;
    results[data_request] = RADIO_PENDING;
    return data_request;
}

radio_result_t radio_result(radio_request_t request) { return results[request]; }

bool dmr_aprs_send_position(int32_t latitude_e7, int32_t longitude_e7, uint16_t speed_knots, uint16_t course,
                            uint32_t gw, uint32_t id)
{
    lrrp.lat_e7 = latitude_e7;
    lrrp.lon_e7 = longitude_e7;
    lrrp.speed = speed_knots;
    lrrp.course = course;
    lrrp.gateway = gw;
    lrrp.own_id = id;
    lrrp.calls++;
    return dmr_start_ok;
}

bool dmr_aprs_busy(void) { return dmr_busy; }
bool dmr_aprs_failed(void) { return dmr_failed; }
void dmr_aprs_cancel(void) { dmr_cancels++; }
bool dmr_repeater_failed(void) { return repeater_failed; }

bool dmr_call(dmr_call_t *call)
{
    memset(call, 0, sizeof(*call));
    return dmr_in_call;
}

bool p25_radio_call(p25_call_t *out)
{
    memset(out, 0, sizeof(*out));
    out->active = p25_active;
    return p25_present;
}

bool nxdn_radio_call(nxdn_call_t *out)
{
    memset(out, 0, sizeof(*out));
    out->active = nxdn_active;
    return nxdn_present;
}

// YSF (#483): a call on the channel, and the position burst "Send via YSF" hands to the YSF receiver's task
static bool ysf_active, ysf_present;
static bool ysf_send_ok = true, ysf_busy, ysf_ok = true;
static struct {
    int32_t lat_e5, lon_e5;
    int calls;
} ysf_gps;
bool ysf_radio_call(ysf_call_t *out)
{
    memset(out, 0, sizeof(*out));
    out->active = ysf_active;
    return ysf_present;
}
bool ysf_radio_send_gps_position(int32_t latitude_e5, int32_t longitude_e5)
{
    ysf_gps.lat_e5 = latitude_e5;
    ysf_gps.lon_e5 = longitude_e5;
    ysf_gps.calls++;
    return ysf_send_ok;
}
bool ysf_radio_gps_busy(void) { return ysf_busy; }
bool ysf_radio_gps_ok(void) { return ysf_ok; }

void sound_play(const int16_t *melody)
{
    last_sound = melody;
    sounds++;
}

bool ui_notify(text_id_t line1, text_id_t line2, ui_notice_kind_t kind, uint32_t ms)
{
    (void)line1, (void)ms;
    last_notice = line2;
    last_notice_kind = kind;
    notices++;
    return true;
}

bool ui_post(const ui_event_t *ev)
{
    last_post = *ev;
    posts++;
    return true;
}

uint8_t extra_options_aprs_via(void) { return via; }
uint32_t extra_options_aprs_dmr_gateway(void) { return gateway; }
void gps_read(gps_data_t *data) { *data = gps; }

/* The decoder: everything from the specs, nothing from aprs.c */

// CRC-16/X.25 (the AX.25 FCS): reflected 0x1021, init 0xFFFF, final complement, sent low octet first
static uint16_t fcs(const uint8_t *data, size_t length)
{
    uint16_t crc = 0xFFFF;

    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (uint16_t)(crc >> 1);
        }
    }
    return (uint16_t)~crc;
}

typedef struct {
    char call[7];
    int ssid;
} address_t;

typedef struct {
    address_t address[10];
    int addresses;
    char info[300];
    int info_length;
    int leading_flags;
} ax25_t;

// NRZI (a 0 is a change of level, the level starts low), flags 01111110, a 0 removed after five 1s, octets LSB first
static bool ax25_decode(const uint8_t *buffer, unsigned bit_count, ax25_t *out, char *why)
{
    static uint8_t bits[2048];
    static uint8_t octets[256];
    unsigned n = 0;
    int level = 0;
    int flag_at[64];
    int flags = 0;

    memset(out, 0, sizeof(*out));
    if (bit_count > sizeof(bits)) {
        sprintf(why, "%u bits", bit_count);
        return false;
    }
    for (unsigned i = 0; i < bit_count; i++) {
        int now = (buffer[i / 8] >> (i % 8)) & 1;

        bits[n++] = (uint8_t)(now == level);
        level = now;
    }
    for (unsigned i = 0; (i + 8) <= n; i++) {
        static const uint8_t flag[8] = {0, 1, 1, 1, 1, 1, 1, 0};

        if ((memcmp(&bits[i], flag, 8) == 0) && (flags < 64)) {
            flag_at[flags++] = (int)i;
            i += 7;
        }
    }
    // One frame: the flags before it back to back, then the frame, then flags to the end
    int start = -1;
    int end = -1;

    for (int f = 0; f + 1 < flags; f++) {
        if (flag_at[f + 1] != flag_at[f] + 8) {
            if (start >= 0) {
                sprintf(why, "two frames");
                return false;
            }
            out->leading_flags = f + 1;
            start = flag_at[f] + 8;
            end = flag_at[f + 1];
        }
    }
    if (start < 0) {
        sprintf(why, "no frame between flags (%d flags)", flags);
        return false;
    }
    if (flag_at[flags - 1] + 8 != (int)n) {
        sprintf(why, "%d bits after the last flag", (int)n - (flag_at[flags - 1] + 8));
        return false;
    }

    size_t length = 0;
    int ones = 0;
    unsigned bit = 0;

    memset(octets, 0, sizeof(octets));
    for (int i = start; i < end; i++) {
        if (ones == 5) {
            if (bits[i] != 0) {
                sprintf(why, "six 1s inside the frame at bit %d", i);
                return false;
            }
            ones = 0;
            continue;
        }
        ones = bits[i] ? (ones + 1) : 0;
        if (bits[i]) {
            octets[bit / 8] |= (uint8_t)(1U << (bit % 8));
        }
        bit++;
    }
    if (bit % 8) {
        sprintf(why, "%u bits, not whole octets", bit);
        return false;
    }
    length = bit / 8;
    if (length < 18) {
        sprintf(why, "%u octets", (unsigned)length);
        return false;
    }
    if (fcs(octets, length - 2) != (octets[length - 2] | (octets[length - 1] << 8))) {
        sprintf(why, "FCS 0x%04X, computed 0x%04X", octets[length - 2] | (octets[length - 1] << 8),
                fcs(octets, length - 2));
        return false;
    }
    length -= 2;

    size_t p = 0;
    bool last = false;

    while (!last) {
        address_t *a = &out->address[out->addresses];

        if ((p + 7 > length) || (out->addresses == 10)) {
            sprintf(why, "address field not ended");
            return false;
        }
        for (int i = 0; i < 6; i++) {
            if (octets[p + i] & 1) {
                sprintf(why, "address %d: extension bit in character %d", out->addresses, i);
                return false;
            }
            a->call[i] = (char)(octets[p + i] >> 1);
        }
        for (int i = 5; (i >= 0) && (a->call[i] == ' '); i--) {
            a->call[i] = 0;
        }
        if ((octets[p + 6] & 0x60) != 0x60) {
            sprintf(why, "address %d: SSID octet 0x%02X, reserved bits not 1", out->addresses, octets[p + 6]);
            return false;
        }
        a->ssid = (octets[p + 6] >> 1) & 0x0F;
        last = octets[p + 6] & 1;
        out->addresses++;
        p += 7;
    }
    if ((p + 2 > length) || (octets[p] != 0x03) || (octets[p + 1] != 0xF0)) {
        sprintf(why, "control / PID not UI 0x03 0xF0");
        return false;
    }
    p += 2;
    out->info_length = (int)(length - p);
    memcpy(out->info, &octets[p], length - p);
    out->info[length - p] = 0;
    return true;
}

typedef struct {
    bool compressed;
    double lat, lon;
    char table, symbol;
    bool has_course;
    double course; // degrees
    double speed;  // knots
    const char *comment;
    char cs_type;  // compressed: the T octet
} position_t;

static bool digits(const char *s, int n)
{
    for (int i = 0; i < n; i++) {
        if ((s[i] < '0') || (s[i] > '9')) {
            return false;
        }
    }
    return true;
}

static bool base91(const char *s, long *out)
{
    long v = 0;

    for (int i = 0; i < 4; i++) {
        if ((s[i] < '!') || (s[i] > '{')) {
            return false;
        }
        v = (v * 91) + (s[i] - '!');
    }
    *out = v;
    return true;
}

// "!" then DDMM.hhN<table>DDDMM.hhE<symbol>[CCC/SSS], or the compressed /YYYYXXXX$csT (APRS101 ch. 8, 9)
static bool position_decode(const char *info, position_t *p, char *why)
{
    memset(p, 0, sizeof(*p));
    if (info[0] != '!') {
        sprintf(why, "data type '%c', not '!'", info[0]);
        return false;
    }
    if ((info[1] >= '0') && (info[1] <= '9')) {
        const char *la = &info[1];
        const char *lo = &info[10];

        if ((strlen(info) < 20) || !digits(la, 4) || (la[4] != '.') || !digits(la + 5, 2) ||
            ((la[7] != 'N') && (la[7] != 'S')) || !digits(lo, 5) || (lo[5] != '.') || !digits(lo + 6, 2) ||
            ((lo[8] != 'E') && (lo[8] != 'W'))) {
            sprintf(why, "uncompressed position not DDMM.hhN/DDDMM.hhW: \"%.20s\"", info + 1);
            return false;
        }
        p->lat = ((la[0] - '0') * 10 + (la[1] - '0')) + atof(la + 2) / 60.0;
        p->lon = ((lo[0] - '0') * 100 + (lo[1] - '0') * 10 + (lo[2] - '0')) + atof(lo + 3) / 60.0;
        p->lat = (la[7] == 'S') ? -p->lat : p->lat;
        p->lon = (lo[8] == 'W') ? -p->lon : p->lon;
        p->table = info[9];
        p->symbol = info[19];
        p->comment = &info[20];
        if ((strlen(p->comment) >= 7) && digits(p->comment, 3) && (p->comment[3] == '/') &&
            digits(p->comment + 4, 3)) {
            p->has_course = true;
            p->course = atoi(p->comment);
            p->speed = atoi(p->comment + 4);
            p->comment += 7;
        }
        return true;
    }

    long y;
    long x;

    if ((strlen(info) < 14) || !base91(&info[2], &y) || !base91(&info[6], &x)) {
        sprintf(why, "compressed position not /YYYYXXXX$csT: \"%.14s\"", info + 1);
        return false;
    }
    p->compressed = true;
    p->table = info[1];
    p->lat = 90.0 - (y / 380926.0);
    p->lon = -180.0 + (x / 190463.0);
    p->symbol = info[10];
    p->cs_type = info[13];
    if (info[11] != ' ') {
        p->has_course = true;
        p->course = (info[11] - '!') * 4.0;
        p->speed = pow(1.08, info[12] - '!') - 1.0;
    }
    p->comment = &info[14];
    return true;
}

static ax25_t ax;
static position_t pos;

// The last frame sent, decoded; false (and a FAIL) when it is not a valid AX.25 frame with a position
static bool decoded(const char *name)
{
    char why[128] = "";

    if (frames == 0) {
        fail("%s: no frame sent", name);
        return false;
    }
    if (!ax25_decode(frame, frame_bit_count, &ax, why)) {
        fail("%s: not a valid AX.25 frame: %s", name, why);
        return false;
    }
    if (!position_decode(ax.info, &pos, why)) {
        fail("%s: %s (info \"%s\")", name, why, ax.info);
        return false;
    }
    return true;
}

static void expect_address(const char *name, int n, const char *call, int ssid)
{
    if ((n >= ax.addresses) || strcmp(ax.address[n].call, call) || (ax.address[n].ssid != ssid)) {
        fail("%s: address %d is %s-%d, expected %s-%d", name, n, (n < ax.addresses) ? ax.address[n].call : "(none)",
             (n < ax.addresses) ? ax.address[n].ssid : -1, call, ssid);
    }
}

/* Set up */

// The settings' fixed point location: sign bit 31, degrees in bits 30..23, 1/100000 below (gps.c location_fixed())
static uint32_t location_fixed(double degrees)
{
    uint32_t e5 = (uint32_t)llround(fabs(degrees) * 1E5);

    return ((e5 / 100000) << 23) | (e5 % 100000) | ((degrees < 0) ? 0x80000000UL : 0);
}

// The configuration's 24 bit position: sign bit 23, degrees 22..15, 1/10000 below (codeplug.h)
static void config_position(codeplug_aprs_config_t *c, double lat, double lon)
{
    uint32_t v[2];
    double d[2] = {lat, lon};

    for (int i = 0; i < 2; i++) {
        uint32_t e4 = (uint32_t)llround(fabs(d[i]) * 1E4);

        v[i] = ((e4 / 10000) << 15) | (e4 % 10000) | ((d[i] < 0) ? 0x800000UL : 0);
    }
    for (int i = 0; i < 3; i++) {
        c->latitude[i] = (uint8_t)(v[0] >> (8 * i));
        c->longitude[i] = (uint8_t)(v[1] >> (8 * i));
    }
    c->flags |= 0x02;
}

static void config_name(codeplug_aprs_config_t *c, const char *name)
{
    memset(c->name, 0xFF, sizeof(c->name));
    memcpy(c->name, name, strlen(name));
}

static void config_path(codeplug_aprs_config_t *c, int n, const char *name, uint8_t ssid)
{
    memset(c->paths[n].name, 0xFF, sizeof(c->paths[n].name));
    memcpy(c->paths[n].name, name, strlen(name));
    c->paths[n].ssid = ssid;
}

static void config_comment(codeplug_aprs_config_t *c, const char *comment)
{
    memset(c->comment, 0xFF, sizeof(c->comment));
    memcpy(c->comment, comment, strlen(comment));
}

static void config_frequency(codeplug_aprs_config_t *c, uint32_t f)
{
    for (int i = 0; i < 4; i++) {
        c->beacon_freq[i] = (uint8_t)(f >> (8 * i));
    }
}

// A configuration as the CPS writes one: unused octets 0xFF, symbol '>' (car) in the primary table
static codeplug_aprs_config_t new_config(const char *name)
{
    codeplug_aprs_config_t c;

    memset(&c, 0xFF, sizeof(c));
    config_name(&c, name);
    c.sender_ssid = 9;
    c.icon_table = 0;
    c.icon_index = '>' - '!';
    c.flags = 0;
    c.reserved[0] = c.reserved[1] = 0;
    config_frequency(&c, 0);
    return c;
}

enum { MODE_OFF, MODE_MANUAL, MODE_PTT, MODE_AUTO, MODE_SMART };
#define ST_GPS        0x04
#define ST_DECAY      0x08
#define ST_COMPRESSED 0x10

// The beaconing options as aprs_options.c packs them: part1[0] mode 31..29, low speed 28..24, fast rate 23..16,
// turn slope 15..8, turn time 7..0; part1[1] slow rate 20..14, high speed 13..7, turn angle 6..0; part2 state 11..4,
// interval 3..0
static void beaconing(int mode, uint8_t state, int interval)
{
    settings.aprs_beaconing_settings_part1[0] =
        (settings.aprs_beaconing_settings_part1[0] & 0x1FFFFFFFUL) | ((uint32_t)mode << 29);
    settings.aprs_beaconing_settings_part2 = (uint16_t)((state << 4) | interval);
}

static void smart_settings(int low_kmh, int high_kmh, int slow_min, int fast_s, int angle, int slope, int turn_s)
{
    settings.aprs_beaconing_settings_part1[0] = (settings.aprs_beaconing_settings_part1[0] & 0xE0000000UL) |
                                                ((uint32_t)low_kmh << 24) | ((uint32_t)fast_s << 16) |
                                                ((uint32_t)slope << 8) | (uint32_t)turn_s;
    settings.aprs_beaconing_settings_part1[1] = ((uint32_t)slow_min << 14) | ((uint32_t)high_kmh << 7) | angle;
}

static void fm_channel(int config_index)
{
    memset(&channel, 0, sizeof(channel));
    channel.rx_freq = 14439000;
    channel.tx_freq = 14439000;
    channel.mode = CODEPLUG_MODE_FM;
    channel.rx_tone = CODEPLUG_CSS_NONE;
    channel.tx_tone = CODEPLUG_CSS_NONE;
    channel.flag4 = 0x02;
    channel.aprs_config_index = (uint8_t)config_index;
    has_channel = true;
}

static void put_config(int index, const codeplug_aprs_config_t *c)
{
    configs[index] = *c;
    config_present[index] = true;
}

static void tick(void)
{
    aprs_tick();
}

// A configuration on the channel: in another slot each time, so the beaconing reads it again
static void use_config(const codeplug_aprs_config_t *c)
{
    static int alternate;
    int index = 6 + (alternate++ % 2);

    put_config(index, c);
    channel.aprs_config_index = (uint8_t)index;
    tick();
}

// The radio task's outcome of the last frame / report, then the tick that sees it
static void finish(radio_result_t afsk, radio_result_t data)
{
    if (afsk_request) {
        results[afsk_request] = afsk;
    }
    if (data_request) {
        results[data_request] = data;
    }
    tick();
}

static void advance(uint32_t ms)
{
    now_ms += ms;
}

static void setup(void)
{
    memset(&settings, 0, sizeof(settings));
    settings.location_lat = 0x7F000000UL; // never set
    settings.location_lon = 0;
    settings.gps = GPS_MODE_OFF;
    memset(configs, 0, sizeof(configs));
    memset(config_present, 0, sizeof(config_present));
    fm_channel(1);
}

static const double LAT = 45.1234;
static const double LON = -75.6789;

// A manual beacon: send, the tick that handles it, the radio's result
static bool manual_beacon(radio_result_t result)
{
    int before = frames;

    aprs_send();
    tick();
    if (frames == before) {
        return false;
    }
    finish(result, RADIO_SENT);
    return true;
}

/* Scenarios */

static void crc_reference(void)
{
    // The CRC-16/X.25 check value (the catalogue of parametrised CRC algorithms)
    CHECK(fcs((const uint8_t *)"123456789", 9) == 0x906E, "the test's own CRC-16/X.25 is wrong");
}

// A plain beacon with two paths: the frame is valid AX.25, the addresses and position decode as configured
static void frame_plain(void)
{
    codeplug_aprs_config_t c = new_config("HOME");

    setup();
    config_position(&c, LAT, LON);
    config_path(&c, 0, "WIDE1", 1);
    config_path(&c, 1, "WIDE2", 2);
    config_comment(&c, "Hello");
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    CHECK(aprs_is_active(), "manual mode: beaconing is not on");
    CHECK(manual_beacon(RADIO_SENT), "manual beacon not sent");
    if (!decoded("plain")) {
        return;
    }
    CHECK(ax.addresses == 4, "plain: %d addresses, expected 4", ax.addresses);
    expect_address("plain", 0, "APOG77", 0);
    expect_address("plain", 1, "VA3XYZ", 9);
    expect_address("plain", 2, "WIDE1", 1);
    expect_address("plain", 3, "WIDE2", 2);
    CHECK(ax.leading_flags >= 16, "plain: %d flags before the frame", ax.leading_flags);
    // 45.1234 N = 45 07.404', 75.6789 W = 75 40.734'
    CHECK(strcmp(ax.info, "!4507.40N/07540.73W>Hello") == 0, "plain: info \"%s\"", ax.info);
    CHECK(fabs(pos.lat - LAT) <= 0.005 / 60 + 1e-9 && fabs(pos.lon - LON) <= 0.005 / 60 + 1e-9,
          "plain: position %.6f %.6f, expected %.6f %.6f", pos.lat, pos.lon, LAT, LON);
    CHECK(!frame_baud300 && frame_frequency == 0, "plain: 300 baud %d, frequency %u", frame_baud300,
          (unsigned)frame_frequency);
    CHECK(notices == 2 && last_notice == TEXT_NOTICE_SENT && last_notice_kind == UI_NOTICE_OK,
          "plain: %d notices, last %d, expected sending then sent", notices, (int)last_notice);
    CHECK(sounds == 0, "plain: %d sounds", sounds);
}

// The southern / eastern hemispheres, and the compressed format at the corners of its range
static void frame_hemispheres(void)
{
    static const double places[][2] = {
        {-33.8688, 151.2093}, {0.0, 0.0}, {-0.5, -0.5}, {89.9999, 179.9999}, {-89.9999, -179.9999},
        {90.0, 180.0},        {-90.0, -180.0},
    };
    char name[64];
    int k = 0;

    setup();
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    for (int compressed = 0; compressed < 2; compressed++) {
        beaconing(MODE_MANUAL, compressed ? ST_COMPRESSED : 0, 0);
        for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
            codeplug_aprs_config_t c = new_config("P");
            int index = 2 + (k++ % 2); // another configuration: read again

            config_position(&c, places[i][0], places[i][1]);
            put_config(index, &c);
            channel.aprs_config_index = (uint8_t)index;
            tick();
            advance(1000);
            snprintf(name, sizeof(name), "%s %.4f %.4f", compressed ? "compressed" : "plain", places[i][0],
                     places[i][1]);
            if (!manual_beacon(RADIO_SENT)) {
                fail("%s: not sent", name);
                continue;
            }
            if (!decoded(name)) {
                continue;
            }
            double tol = compressed ? (0.5 / 190463.0 + 1e-9) : (0.005 / 60 + 1e-9);

            CHECK(pos.compressed == (compressed != 0), "%s: compressed %d", name, pos.compressed);
            CHECK(fabs(pos.lat - places[i][0]) <= tol && fabs(pos.lon - places[i][1]) <= tol,
                  "%s: decoded %.7f %.7f", name, pos.lat, pos.lon);
        }
    }
}

// The compressed format: base 91 position, the symbol table / code, no course: csT ignored (c is a space)
static void frame_compressed(void)
{
    codeplug_aprs_config_t c = new_config("HOME");

    setup();
    config_position(&c, LAT, LON);
    c.icon_table = 1;
    c.icon_index = 'k' - '!';
    config_comment(&c, "");
    put_config(1, &c);
    beaconing(MODE_MANUAL, ST_COMPRESSED, 0);
    tick();
    CHECK(manual_beacon(RADIO_SENT), "compressed beacon not sent");
    if (!decoded("compressed")) {
        return;
    }
    CHECK(ax.addresses == 2, "compressed, no path: %d addresses", ax.addresses);
    CHECK(pos.compressed, "compressed: sent uncompressed \"%s\"", ax.info);
    CHECK(fabs(pos.lat - LAT) <= 0.5 / 380926.0 + 1e-9, "compressed: latitude %.7f, expected %.7f", pos.lat, LAT);
    CHECK(fabs(pos.lon - LON) <= 0.5 / 190463.0 + 1e-9, "compressed: longitude %.7f, expected %.7f", pos.lon, LON);
    CHECK(pos.table == '\\' && pos.symbol == 'k', "compressed: symbol %c%c", pos.table, pos.symbol);
    CHECK(!pos.has_course && ax.info_length == 14, "compressed: course %d, info length %d", pos.has_course,
          ax.info_length);
}

// Minutes whose hundredths round up: 45.0166 N is 45 00.996', to be sent as 45 01.00' (DDMM.hhN, 8 characters,
// APRS101 ch. 6); likewise 75.0166 W as 075 01.00'
static void minutes_round_up(void)
{
    codeplug_aprs_config_t c = new_config("HOME");

    setup();
    config_position(&c, 45.0166, -75.0166);
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    CHECK(manual_beacon(RADIO_SENT), "beacon not sent");
    if (!decoded("minutes round up")) {
        return;
    }
    CHECK(strncmp(ax.info, "!4501.00N/07501.00W", 19) == 0, "minutes round up: info \"%s\", expected "
          "\"!4501.00N/07501.00W...\"", ax.info);
}

// Position ambiguity (flags 7:4): the position sent is never more precise than the one configured, coarser with
// each level, and never wrong by more than the coarsest level (a few tenths of a degree)
static void ambiguity(void)
{
    double last_error = -1;

    setup();
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    for (int level = 0; level < 8; level++) {
        codeplug_aprs_config_t c = new_config("AMB");
        char name[32];
        config_position(&c, 45.6789, -75.4321);
        c.flags |= (uint8_t)(level << 4);
        use_config(&c);
        snprintf(name, sizeof(name), "ambiguity %d", level);
        if (!manual_beacon(RADIO_SENT) || !decoded(name)) {
            fail("%s: no position", name);
            continue;
        }
        double error = fmax(fabs(pos.lat - 45.6789), fabs(pos.lon + 75.4321));

        CHECK(fabs(pos.lat) <= 45.6789 + 1e-4 && fabs(pos.lon) <= 75.4321 + 1e-4, "%s: %.5f %.5f moved away from 0",
              name, pos.lat, pos.lon);
        CHECK(error >= last_error - 0.005 / 60, "%s: error %.5f less than the level below (%.5f)", name, error,
              last_error);
        CHECK(level || error <= 0.005 / 60 + 1e-9, "%s: error %.5f", name, error);
        CHECK(error < 0.25, "%s: error %.5f degrees", name, error);
        last_error = error;
    }
    CHECK(last_error > 0.05, "ambiguity 7: error only %.5f degrees", last_error);
}

// The QSY text (freqspec.txt): "FFF.FFFMHz Tnnn +ooo" first in the comment
static void qsy(void)
{
    static const struct {
        uint32_t rx, tx;
        uint16_t tone;
        uint8_t flag4;
        const char *comment;
        const char *expected; // after the position and symbol
    } cases[] = {
        {14652000, 14652000, 1000, 0x02, "Hi", "146.520MHz T100 +000 Hi"},
        {14694000, 14634000, 1230, 0x00, "", "146.940MHz t123 -060"},
        {44200000, 44700000, TONES_DCS | 0x023, 0x02, "x", "442.000MHz D023 +500 x"},
        {44200000, 44700000, TONES_DCS | 0x754, 0x00, "", "442.000MHz d754 +500"},
        {14652000, 43500000, CODEPLUG_CSS_NONE, 0x02, "", "146.520MHz Toff"},
        {14652000, 14652000, CODEPLUG_CSS_NONE, 0x00, "", "146.520MHz toff +000"},
        {5250000, 5150000, 1000, 0x02, "", " 52.500MHz T100 -100"},
    };

    setup();
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        codeplug_aprs_config_t c = new_config("QSY");

        config_position(&c, LAT, LON);
        config_comment(&c, cases[i].comment);
        c.flags |= 0x04;
        fm_channel(0);
        channel.rx_freq = cases[i].rx;
        channel.tx_freq = cases[i].tx;
        channel.tx_tone = cases[i].tone;
        channel.flag4 = cases[i].flag4;
        use_config(&c);
        if (!manual_beacon(RADIO_SENT) || !decoded(cases[i].expected)) {
            continue;
        }
        CHECK(strcmp(pos.comment, cases[i].expected) == 0, "QSY: comment \"%s\", expected \"%s\"", pos.comment,
              cases[i].expected);
    }

    // Not ticked, or a channel at 1 GHz or more: no QSY
    codeplug_aprs_config_t c = new_config("QSY");

    config_position(&c, LAT, LON);
    config_comment(&c, "plain");
    fm_channel(0);
    use_config(&c);
    if (manual_beacon(RADIO_SENT) && decoded("QSY not ticked")) {
        CHECK(strcmp(pos.comment, "plain") == 0, "QSY not ticked: comment \"%s\"", pos.comment);
    }
    c.flags |= 0x04;
    channel.rx_freq = channel.tx_freq = 129600000; // 1296 MHz
    use_config(&c);
    if (manual_beacon(RADIO_SENT) && decoded("QSY 1296 MHz")) {
        CHECK(strcmp(pos.comment, "plain") == 0, "QSY 1296 MHz: comment \"%s\"", pos.comment);
    }
}

// Paths as the CPS leaves them (0 or 0xFF filled, either slot), a short callsign, full 6 character names and a full
// comment without its terminator
static void paths(void)
{
    setup();
    beaconing(MODE_MANUAL, 0, 0);
    tick();

    // No path: the source is the last address
    codeplug_aprs_config_t c = new_config("NOPATH");

    config_position(&c, LAT, LON);
    put_config(1, &c);
    memcpy(radio_name, "K1AB\0\0\0\0", 9);
    tick();
    if (manual_beacon(RADIO_SENT) && decoded("no path")) {
        CHECK(ax.addresses == 2, "no path: %d addresses", ax.addresses);
        expect_address("no path", 1, "K1AB", 9);
    }

    // Only the second slot, its first slot zero filled
    c = new_config("SECOND");
    config_position(&c, LAT, LON);
    memset(c.paths[0].name, 0, sizeof(c.paths[0].name));
    config_path(&c, 1, "WIDE2", 1);
    c.sender_ssid = 15;
    put_config(2, &c);
    channel.aprs_config_index = 2;
    tick();
    if (manual_beacon(RADIO_SENT) && decoded("second path")) {
        CHECK(ax.addresses == 3, "second path: %d addresses", ax.addresses);
        expect_address("second path", 1, "K1AB", 15);
        expect_address("second path", 2, "WIDE2", 1);
    }

    // The longest frame: full 6 character names, a full comment, QSY
    c = new_config("LONGEST1");
    config_position(&c, LAT, LON);
    config_path(&c, 0, "ABCDEF", 7);
    config_path(&c, 1, "GHIJKL", 15);
    memset(c.comment, '~', sizeof(c.comment)); // "~" (0x7E, the flag) six 1s in a row: stuffed
    c.flags |= 0x04;
    put_config(1, &c);
    channel.aprs_config_index = 1;
    channel.rx_freq = 14652000;
    channel.tx_freq = 14652000;
    memcpy(radio_name, "VA3XYZQQ", 9); // 8 characters: the call is cut to 6
    tick();
    if (manual_beacon(RADIO_SENT) && decoded("longest")) {
        CHECK(ax.addresses == 4, "longest: %d addresses", ax.addresses);
        expect_address("longest", 1, "VA3XYZ", 9);
        expect_address("longest", 2, "ABCDEF", 7);
        expect_address("longest", 3, "GHIJKL", 15);
        CHECK(strcmp(pos.comment, "146.520MHz Toff +000 ~~~~~~~~~~~~~~~~~~~~~~~~") == 0, "longest: comment \"%s\"",
              pos.comment);
    }
}

// GPS: the position from the module (1/10000 degree); moving: course and speed, compressed (APRS101 ch. 9)
static void gps_moving(void)
{
    codeplug_aprs_config_t c = new_config("GPS");

    setup();
    put_config(1, &c);
    settings.gps = GPS_MODE_ON;
    beaconing(MODE_MANUAL, ST_GPS | ST_COMPRESSED, 0);
    memset(&gps, 0, sizeof(gps));
    gps.fix = gps.has_position = gps.has_speed = true;
    gps.latitude = 455000;
    gps.longitude = -735000;
    gps.speed_ckn = 0;
    tick();
    CHECK(manual_beacon(RADIO_SENT), "GPS: beacon not sent");
    if (decoded("GPS standing")) {
        CHECK(fabs(pos.lat - 45.5) < 1e-5 && fabs(pos.lon + 73.5) < 1e-5, "GPS standing: %.6f %.6f", pos.lat,
              pos.lon);
        CHECK(!pos.has_course, "GPS standing: course and speed sent");
    }
    // East at 20 knots: 0.0010 degree a step, each check 1 s apart
    gps.speed_ckn = 2000;
    for (int i = 0; i < 5; i++) {
        advance(1000);
        gps.longitude += 10;
        tick();
    }
    CHECK(manual_beacon(RADIO_SENT), "GPS moving: beacon not sent");
    if (decoded("GPS moving")) {
        CHECK(pos.has_course && fabs(pos.course - 90.0) <= 4.0, "GPS moving: course %.1f, expected 90",
              pos.has_course ? pos.course : -1);
        CHECK(fabs(pos.speed - 20.0) <= 20.0 * 0.08 + 0.5, "GPS moving: speed %.2f knots, expected 20", pos.speed);
        CHECK(fabs(pos.lon - (-73.5 + 0.0050)) < 1e-5, "GPS moving: longitude %.6f", pos.lon);
    }
    // Plain format, the same move
    beaconing(MODE_MANUAL, ST_GPS, 0);
    tick();
    for (int i = 0; i < 3; i++) {
        advance(1000);
        gps.longitude += 10;
        tick();
    }
    CHECK(manual_beacon(RADIO_SENT), "GPS plain: beacon not sent");
    if (decoded("GPS plain")) {
        CHECK(pos.has_course && pos.course >= 89 && pos.course <= 91 && pos.speed == 20,
              "GPS plain: course / speed \"%s\"", ax.info);
    }
    // The fix lost: no position for a manual beacon
    gps.fix = false;
    advance(1000);
    tick();
    int before = frames;

    aprs_send();
    tick();
    CHECK(frames == before && last_notice == TEXT_UI_NO_FIX && last_sound == SOUND_ERROR,
          "GPS fix lost: frame %d, notice %d", frames - before, (int)last_notice);
}

// The first beacon after a fix, moving north: its course is north (or none), not the bearing from 0 N 0 E
static void first_course(void)
{
    codeplug_aprs_config_t c = new_config("GPS");

    setup();
    put_config(1, &c);
    settings.gps = GPS_MODE_ON;
    beaconing(MODE_SMART, ST_GPS, 0);
    smart_settings(5, 60, 10, 60, 20, 24, 10);
    memset(&gps, 0, sizeof(gps));
    gps.fix = gps.has_position = gps.has_speed = true;
    gps.latitude = 455000;
    gps.longitude = -735000;
    gps.speed_ckn = 3000;
    tick();
    if (decoded("first course") && pos.has_course) {
        double off = fmod(fabs(pos.course - 0.0), 360.0);

        off = (off > 180) ? 360 - off : off;
        CHECK(off <= 20, "first course: the first beacon moving north has course %.0f", pos.course);
    }
}

// A manual beacon in the tick that read the channel's configuration (after a channel change): the location of the
// settings, not 0 N 0 E
static void beacon_after_channel_change(void)
{
    codeplug_aprs_config_t c = new_config("SET");

    setup();
    put_config(1, &c);
    put_config(2, &c);
    settings.location_lat = location_fixed(LAT);
    settings.location_lon = location_fixed(LON);
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    advance(5000);
    tick();
    channel.aprs_config_index = 2;
    aprs_send();
    tick();
    if (decoded("after a channel change")) {
        CHECK(fabs(pos.lat - LAT) < 1e-3 && fabs(pos.lon - LON) < 1e-3,
              "after a channel change: beacon at %.4f %.4f, expected %.4f %.4f", pos.lat, pos.lon, LAT, LON);
    }
}

// The location of the settings when the configuration has none
static void settings_location(void)
{
    codeplug_aprs_config_t c = new_config("SET");
    uint32_t flags;
    int32_t lat_e7;
    int32_t lon_e7;

    setup();
    put_config(1, &c);
    settings.location_lat = location_fixed(-12.34567);
    settings.location_lon = location_fixed(123.45678);
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    aprs_debug_status(&flags, &lat_e7, &lon_e7);
    CHECK(flags == (0x01 | 0x02 | 0x04 | (MODE_MANUAL << 5)), "debug status: flags 0x%X", (unsigned)flags);
    CHECK(lat_e7 == -123456700 && lon_e7 == 1234567800, "debug status: %ld %ld", (long)lat_e7, (long)lon_e7);
    CHECK(manual_beacon(RADIO_SENT), "settings location: beacon not sent");
    if (decoded("settings location")) {
        CHECK(fabs(pos.lat + 12.34567) <= 0.005 / 60 + 1e-6 && fabs(pos.lon - 123.45678) <= 0.005 / 60 + 1e-6,
              "settings location: %.6f %.6f", pos.lat, pos.lon);
    }
}

// What stops a manual beacon, and what the user is told
static void manual_refused(void)
{
    codeplug_aprs_config_t c = new_config("HOME");
    int before;

    setup();
    config_position(&c, LAT, LON);
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    tick();

#define REFUSED(what, expected_notice)                                                                                 \
    do {                                                                                                               \
        before = frames;                                                                                               \
        int sounds_before = sounds;                                                                                    \
        aprs_send();                                                                                                   \
        tick();                                                                                                        \
        CHECK(frames == before, "%s: a frame was sent", what);                                                         \
        CHECK(sounds == sounds_before + 1 && last_sound == SOUND_ERROR, "%s: %d sounds, expected one error tone",       \
              what, sounds - sounds_before);                                                                           \
        CHECK(last_notice == (expected_notice) && last_notice_kind == UI_NOTICE_ERROR, "%s: notice %d, expected %d",  \
              what, (int)last_notice, (int)(expected_notice));                                                         \
    } while (0)

    scanning = true;
    REFUSED("scanning", TEXT_NOTICE_NOT_SENT);
    scanning = false;
    transmitting = true;
    REFUSED("transmitting", TEXT_NOTICE_NOT_SENT);
    transmitting = false;
    hotspot = true;
    REFUSED("hotspot", TEXT_NOTICE_NOT_SENT);
    hotspot = false;
    has_channel = false;
    REFUSED("no channel", TEXT_NOTICE_NOT_SENT);
    has_channel = true;
    channel.flag4 |= 0x04;
    REFUSED("receive only channel", TEXT_NOTICE_NOT_SENT);
    channel.flag4 &= (uint8_t)~0x04;
    refuse_afsk = true;
    REFUSED("the radio refused", TEXT_NOTICE_NOT_SENT);
    refuse_afsk = false;

    // A frame with the radio task: a second one is refused until its result
    aprs_send();
    tick();
    CHECK(aprs_is_sending(), "a frame with the radio task: not sending");
    REFUSED("a frame already with the radio", TEXT_NOTICE_NOT_SENT);
    finish(RADIO_BUSY, RADIO_SENT);
    CHECK(last_notice == TEXT_NOTICE_BUSY && last_sound == SOUND_ERROR, "busy channel: notice %d", (int)last_notice);
    CHECK(!aprs_is_sending(), "after the result: still sending");
    CHECK(manual_beacon(RADIO_FAILED) && last_notice == TEXT_NOTICE_NOT_SENT, "failed: notice %d", (int)last_notice);
    CHECK(manual_beacon(RADIO_ABANDONED) && last_notice == TEXT_NOTICE_NOT_SENT, "abandoned: notice %d",
          (int)last_notice);

    // No configuration on the channel (it opts in by naming one)
    channel.aprs_config_index = 0;
    tick();
    REFUSED("no configuration, no location", TEXT_UI_NO_FIX);
    settings.location_lat = location_fixed(LAT);
    settings.location_lon = location_fixed(LON);
    channel.aprs_config_index = 3; // not in the codeplug
    tick();
    REFUSED("a configuration not in the codeplug", TEXT_NOTICE_NOT_SENT);

    // No position at all
    c = new_config("NOPOS");
    put_config(2, &c);
    settings.location_lat = 0x7F000000UL;
    channel.aprs_config_index = 2;
    tick();
    REFUSED("no position", TEXT_UI_NO_FIX);

    // Beaconing off (SK1 + 1), then the mode off
    channel.aprs_config_index = 1;
    tick();
    aprs_toggle();
    tick();
    CHECK(!aprs_is_active() && last_sound == SOUND_NACK, "toggled off: active %d", aprs_is_active());
    CHECK(posts == 1 && last_post.type == UI_EVENT_DATA, "toggled off: %d UI events", posts);
    REFUSED("beaconing toggled off", TEXT_NOTICE_NOT_SENT);
    aprs_toggle();
    tick();
    CHECK(aprs_is_active() && last_sound == SOUND_ACK && posts == 2, "toggled on: active %d", aprs_is_active());
    CHECK(manual_beacon(RADIO_SENT), "toggled on: no beacon");
    beaconing(MODE_OFF, 0, 0);
    tick();
    CHECK(!aprs_is_active(), "mode off: active");
    REFUSED("mode off", TEXT_NOTICE_NOT_SENT);
    before = sounds;
    aprs_toggle();
    tick();
    CHECK(sounds == before && !aprs_is_active(), "mode off: SK1 + 1 did something");

    // The settings not valid: nothing at all
    beaconing(MODE_MANUAL, 0, 0);
    settings_ok = false;
    before = frames;
    aprs_send();
    tick();
    CHECK(frames == before && !aprs_is_active(), "settings not valid: beaconing ran");
    settings_ok = true;
    tick();
    CHECK(frames == before + 1, "the request waits for valid settings");
}

// No callsign in the radio name (an erased name reads as ""; the source is its first 6 characters): no frame, refused
// as the others; the satellite's beacon too
static void no_callsign(void)
{
    static const char *const names[] = {"", "      ", "-/.", "      AB"};
    codeplug_aprs_config_t c = new_config("HOME");
    codeplug_aprs_config_t iss = new_config("RS0ISS");
    char what[48];
    int before;

    setup();
    config_position(&c, LAT, LON);
    put_config(1, &c);
    put_config(4, &iss);
    settings.location_lat = location_fixed(LAT); // the satellite's beacon: the settings' location
    settings.location_lon = location_fixed(LON);
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        memset(radio_name, 0, sizeof(radio_name));
        strcpy(radio_name, names[i]);
        snprintf(what, sizeof(what), "the name \"%s\"", names[i]);
        REFUSED(what, TEXT_NOTICE_NOT_SENT);
        if (aprs_is_sending()) {
            finish(RADIO_SENT, RADIO_SENT); // sent all the same: done, for the next one
        }
    }
    before = frames;
    aprs_send_satellite("RS0ISS");
    tick();
    CHECK(frames == before, "no callsign: a satellite frame was sent");
    if (aprs_is_sending()) {
        finish(RADIO_SENT, RADIO_SENT);
    }
    memcpy(radio_name, "VA3XYZ\0\0", 9);
    CHECK(manual_beacon(RADIO_SENT), "a callsign again: beacon not sent");
}

// The beacon's own frequency (CPS "Frec TX", 10 Hz units): used from any channel, but not in PTT mode; 0xFFFFFFFF
// (codeplugs of other CPSs) is "not set"; 300 baud (flags bit 0)
static void frequency(void)
{
    codeplug_aprs_config_t c = new_config("FREQ");

    setup();
    config_position(&c, LAT, LON);
    config_frequency(&c, 14480000);
    c.flags |= 0x01;
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    tick();
    CHECK(manual_beacon(RADIO_SENT) && frame_frequency == 14480000 && frame_baud300,
          "FM channel: frequency %u, 300 baud %d", (unsigned)frame_frequency, frame_baud300);
    channel.mode = CODEPLUG_MODE_DMR;
    CHECK(manual_beacon(RADIO_SENT) && frame_frequency == 14480000, "DMR channel: frequency %u",
          (unsigned)frame_frequency);
    config_frequency(&c, 0xFFFFFFFFUL);
    put_config(2, &c);
    channel.aprs_config_index = 2;
    tick();
    CHECK(!manual_beacon(RADIO_SENT), "DMR channel, frequency 0xFFFFFFFF: a frame was sent");
    channel.mode = CODEPLUG_MODE_FM;
    CHECK(manual_beacon(RADIO_SENT) && frame_frequency == 0, "FM channel, 0xFFFFFFFF: frequency %u",
          (unsigned)frame_frequency);
}

// A call heard on a digital channel: the beacon waits (no retune to FM across it)
static void digital_call(void)
{
    codeplug_aprs_config_t c = new_config("DIG");

    setup();
    config_position(&c, LAT, LON);
    config_frequency(&c, 14439000);
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    tick();

    channel.mode = CODEPLUG_MODE_FM;
    receiving = true;
    CHECK(manual_beacon(RADIO_SENT), "FM channel receiving: no beacon (the radio task waits for the channel)");
    channel.mode = CODEPLUG_MODE_DMR;
    CHECK(!manual_beacon(RADIO_SENT), "DMR channel receiving: beacon sent");
    receiving = false;
    dmr_in_call = true;
    CHECK(!manual_beacon(RADIO_SENT), "DMR call shown: beacon sent");
    dmr_in_call = false;
    CHECK(manual_beacon(RADIO_SENT), "DMR channel idle: no beacon");
    channel.mode = CODEPLUG_MODE_P25;
    p25_present = p25_active = true;
    CHECK(!manual_beacon(RADIO_SENT), "P25 call: beacon sent");
    p25_active = false;
    CHECK(manual_beacon(RADIO_SENT), "P25 call over: no beacon");
    channel.flag3 = CODEPLUG_FLAG3_P25_TRUNK; // a P25 control channel never transmits (codeplug_channel_rx_only())
    CHECK(!manual_beacon(RADIO_SENT), "P25 control channel: beacon sent");
    channel.flag3 = 0;
    channel.mode = CODEPLUG_MODE_NXDN;
    nxdn_present = nxdn_active = true;
    CHECK(!manual_beacon(RADIO_SENT), "NXDN call: beacon sent");
    nxdn_present = false;
    CHECK(manual_beacon(RADIO_SENT), "NXDN no call: no beacon");
    channel.mode = CODEPLUG_MODE_YSF;
    CHECK(manual_beacon(RADIO_SENT), "YSF channel idle: no beacon");
    ysf_present = ysf_active = true; // #483: a YSF call holds the beacon too
    CHECK(!manual_beacon(RADIO_SENT), "YSF call: beacon sent");
    ysf_active = false;
    CHECK(manual_beacon(RADIO_SENT), "YSF call over: no beacon");
    ysf_present = false;
}

// APRS over DMR (Send via DMR / Both): the LRRP report through the radio task's data burst
static void dmr_report(void)
{
    codeplug_aprs_config_t c = new_config("DMR");
    uint32_t flags;
    int32_t lat_e7;
    int32_t lon_e7;

    setup();
    config_position(&c, LAT, LON);
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    via = APRS_VIA_DMR;
    own_dmr_id = 3021234;
    gateway = 310999;
    channel.mode = CODEPLUG_MODE_DMR;
    tick();
    aprs_send();
    tick();
    CHECK(frames == 0 && data_bursts == 1 && data_burst, "via DMR: %d frames, %d reports", frames, data_bursts);
    if (data_burst) {
        repeater_failed = true; // left by a voice call: cleared first
        CHECK(data_burst->start(), "report start refused");
        CHECK(dmr_cancels == 1, "report start: the failed engine not reset (%d cancels)", dmr_cancels);
        CHECK(lrrp.calls == 1 && lrrp.lat_e7 == 451234000 && lrrp.lon_e7 == -756789000,
              "report: %ld %ld", (long)lrrp.lat_e7, (long)lrrp.lon_e7);
        CHECK(lrrp.speed == APRS_DMR_SPEED_UNKNOWN, "report standing: speed %u", lrrp.speed);
        CHECK(lrrp.gateway == 310999 && lrrp.own_id == 3021234, "report: gateway %u, id %u", (unsigned)lrrp.gateway,
              (unsigned)lrrp.own_id);
        CHECK(data_burst->failed(), "report: repeater failed not seen");
        repeater_failed = false;
        dmr_failed = false;
        CHECK(!data_burst->failed(), "report: failed");
        dmr_failed = true;
        CHECK(data_burst->failed(), "report: engine failure not seen");
        dmr_busy = true;
        CHECK(data_burst->sending(), "report: not sending");
        data_burst->cancel();
        CHECK(dmr_cancels == 2, "report: cancel not passed on");
    }
    aprs_debug_status(&flags, &lat_e7, &lon_e7);
    CHECK(flags & 0x08, "report with the radio: debug flags 0x%X", (unsigned)flags);
    finish(RADIO_PENDING, RADIO_SENT);
    aprs_debug_status(&flags, &lat_e7, &lon_e7);
    CHECK(last_notice == TEXT_NOTICE_SENT && (flags & 0x10) && !(flags & 0x08), "report sent: notice %d, flags 0x%X",
          (int)last_notice, (unsigned)flags);

    // Both, with the beacon's frequency: the AFSK frame and the report; done when both are
    via = APRS_VIA_BOTH;
    config_frequency(&c, 14439000);
    put_config(2, &c);
    channel.aprs_config_index = 2;
    tick();
    aprs_send();
    tick();
    CHECK(frames == 1 && data_bursts == 2, "both: %d frames, %d reports", frames, data_bursts);
    results[afsk_request] = RADIO_SENT;
    tick();
    CHECK(aprs_is_sending() || last_notice != TEXT_NOTICE_SENT, "both: done before the report");
    finish(RADIO_SENT, RADIO_FAILED);
    CHECK(last_notice == TEXT_NOTICE_NOT_SENT && last_sound == SOUND_ERROR, "both, report failed: notice %d",
          (int)last_notice);

    // Both on an FM channel: the frame only; via DMR without a DMR ID: nothing
    channel.mode = CODEPLUG_MODE_FM;
    CHECK(manual_beacon(RADIO_SENT) && data_bursts == 2, "both on FM: %d reports", data_bursts);
    channel.mode = CODEPLUG_MODE_DMR;
    via = APRS_VIA_DMR;
    own_dmr_id = 0;
    CHECK(!manual_beacon(RADIO_SENT), "via DMR without an ID: sent");
    own_dmr_id = 3021234;
    refuse_data = true;
    CHECK(!manual_beacon(RADIO_SENT) && data_bursts == 2, "report refused by the radio: sent");
}

// #483 Send via YSF: the position burst handed to the YSF receiver's task (ysf_radio_send_gps_position()) on a YSF
// channel, in 1/100000 degree; the beacon done when the burst is no longer busy, sent as the burst's result says
static void ysf_burst(void)
{
    codeplug_aprs_config_t c = new_config("YSF");
    uint32_t flags;
    int32_t lat_e7;
    int32_t lon_e7;
    int before;

    setup();
    config_position(&c, LAT, LON);
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    via = APRS_VIA_YSF;
    channel.mode = CODEPLUG_MODE_YSF;
    tick();
    ysf_busy = true; // on the air until the receiver's task is done with it
    aprs_send();
    tick();
    CHECK(ysf_gps.calls == 1 && frames == 0 && data_bursts == 0, "via YSF: %d bursts, %d frames, %d reports",
          ysf_gps.calls, frames, data_bursts);
    CHECK(ysf_gps.lat_e5 == 4512340 && ysf_gps.lon_e5 == -7567890, "via YSF: burst at %ld %ld, expected 4512340 "
          "-7567890", (long)ysf_gps.lat_e5, (long)ysf_gps.lon_e5);
    CHECK(last_notice == TEXT_NOTICE_SENDING, "via YSF: notice %d, expected sending", (int)last_notice);
    aprs_debug_status(&flags, &lat_e7, &lon_e7);
    CHECK(aprs_is_sending() && (flags & 0x100) && !(flags & 0x200), "burst on the air: sending %d, flags 0x%X",
          aprs_is_sending(), (unsigned)flags);
    before = ysf_gps.calls;
    aprs_send();
    tick();
    CHECK(ysf_gps.calls == before && last_notice == TEXT_NOTICE_NOT_SENT, "a second beacon while the burst is on the "
          "air: %d bursts, notice %d", ysf_gps.calls - before, (int)last_notice);
    advance(5000);
    tick();
    CHECK(aprs_is_sending() && last_notice != TEXT_NOTICE_SENT, "burst still busy: done");
    ysf_busy = false;
    ysf_ok = true;
    tick();
    aprs_debug_status(&flags, &lat_e7, &lon_e7);
    CHECK(!aprs_is_sending() && last_notice == TEXT_NOTICE_SENT && (flags & 0x200) && !(flags & 0x100),
          "burst sent: sending %d, notice %d, flags 0x%X", aprs_is_sending(), (int)last_notice, (unsigned)flags);

    // the burst cut short (a PTT pressed while it went out): not sent, the error tone
    aprs_send();
    tick();
    ysf_ok = false;
    before = sounds;
    tick();
    CHECK(!aprs_is_sending() && last_notice == TEXT_NOTICE_NOT_SENT && sounds == before + 1 &&
          last_sound == SOUND_ERROR, "burst cut short: notice %d, %d sounds", (int)last_notice, sounds - before);
    ysf_ok = true;

    // the receiver's task refuses it (not running, a DTMF or GPS transmission pending, no callsign)
    ysf_send_ok = false;
    before = ysf_gps.calls;
    aprs_send();
    tick();
    CHECK(ysf_gps.calls == before + 1 && !aprs_is_sending() && last_notice == TEXT_NOTICE_NOT_SENT &&
          last_sound == SOUND_ERROR, "burst refused: sending %d, notice %d", aprs_is_sending(), (int)last_notice);
    ysf_send_ok = true;

    // a YSF call on the channel: the beacon waits, no burst over the call
    ysf_present = ysf_active = true;
    before = ysf_gps.calls;
    aprs_send();
    tick();
    CHECK(ysf_gps.calls == before && !aprs_is_sending(), "YSF call: a burst sent over it");
    ysf_present = ysf_active = false;

    // no position at all: no burst
    c = new_config("NOPOS");
    put_config(2, &c);
    channel.aprs_config_index = 2;
    tick();
    before = ysf_gps.calls;
    aprs_send();
    tick();
    CHECK(ysf_gps.calls == before && last_notice == TEXT_UI_NO_FIX, "no position: %d bursts, notice %d",
          ysf_gps.calls - before, (int)last_notice);

    // an auto beacon goes the same way
    channel.aprs_config_index = 1;
    beaconing(MODE_AUTO, 0, 1);
    tick();
    before = ysf_gps.calls;
    for (int i = 0; (i < 70) && (ysf_gps.calls == before); i++) {
        advance(1000);
        tick();
    }
    CHECK(ysf_gps.calls == before + 1 && frames == 0, "auto via YSF: %d bursts, %d frames", ysf_gps.calls - before,
          frames);
}

// #483 Send via (extra_options.h, the menu's order AFSK, DMR, Both, YSF, All): each path the via names, where the
// channel can take it. The AFSK frame on the configuration's frequency from any channel; the LRRP report on a DMR
// channel; the YSF burst on a YSF channel. All: the frame and the channel's own digital path, never DMR and YSF at once
static void ysf_via(void)
{
    static const struct {
        uint8_t via;
        const char *name;
        bool afsk, dmr, ysf;
    } VIA[] = {
        {APRS_VIA_AFSK, "AFSK", true, false, false}, {APRS_VIA_DMR, "DMR", false, true, false},
        {APRS_VIA_BOTH, "Both", true, true, false},  {APRS_VIA_YSF, "YSF", false, false, true},
        {APRS_VIA_ALL, "All", true, true, true},
    };
    static const struct {
        uint8_t mode;
        const char *name;
    } MODES[] = {{CODEPLUG_MODE_FM, "FM"}, {CODEPLUG_MODE_DMR, "DMR"}, {CODEPLUG_MODE_YSF, "YSF"},
                 {CODEPLUG_MODE_P25, "P25"}, {CODEPLUG_MODE_NXDN, "NXDN"}};
    codeplug_aprs_config_t c = new_config("VIA");

    CHECK(APRS_VIA_AFSK == 0 && APRS_VIA_DMR == 1 && APRS_VIA_BOTH == 2 && APRS_VIA_YSF == 3 && APRS_VIA_ALL == 4,
          "the via values: AFSK, DMR and Both kept as saved before, YSF and All after them");
    setup();
    config_position(&c, LAT, LON);
    config_frequency(&c, 14439000);
    put_config(1, &c);
    beaconing(MODE_MANUAL, 0, 0);
    own_dmr_id = 3021234;
    gateway = 310999;
    tick();
    for (size_t v = 0; v < sizeof(VIA) / sizeof(VIA[0]); v++) {
        for (size_t m = 0; m < sizeof(MODES) / sizeof(MODES[0]); m++) {
            bool afsk = VIA[v].afsk;
            bool dmr = VIA[v].dmr && (MODES[m].mode == CODEPLUG_MODE_DMR);
            bool ysf = VIA[v].ysf && (MODES[m].mode == CODEPLUG_MODE_YSF);
            int f = frames;
            int d = data_bursts;
            int y = ysf_gps.calls;

            via = VIA[v].via;
            channel.mode = MODES[m].mode;
            ysf_busy = true;
            aprs_send();
            tick();
            CHECK((frames - f == afsk) && (data_bursts - d == dmr) && (ysf_gps.calls - y == ysf),
                  "via %s on a %s channel: %d frames, %d reports, %d bursts, expected %d %d %d", VIA[v].name,
                  MODES[m].name, frames - f, data_bursts - d, ysf_gps.calls - y, afsk, dmr, ysf);
            if (afsk) {
                CHECK(frame_frequency == 14439000, "via %s on a %s channel: the frame on %u", VIA[v].name,
                      MODES[m].name, (unsigned)frame_frequency);
            }
            // done only when every path taken is
            if (afsk || dmr) {
                finish(RADIO_SENT, RADIO_SENT);
                CHECK(aprs_is_sending() == ysf, "via %s on a %s channel: sending %d with the burst busy %d",
                      VIA[v].name, MODES[m].name, aprs_is_sending(), ysf);
            }
            ysf_busy = false;
            tick();
            CHECK(!aprs_is_sending() && (last_notice == TEXT_NOTICE_SENT) == (afsk || dmr || ysf),
                  "via %s on a %s channel: sending %d, notice %d", VIA[v].name, MODES[m].name, aprs_is_sending(),
                  (int)last_notice);
            afsk_request = data_request = 0;
        }
    }
}

// Auto: a beacon each interval while the result is "sent"; standing still (decay) the interval doubles up to 32x
static void auto_decay(void)
{
    codeplug_aprs_config_t c = new_config("AUTO");
    uint32_t last = 0;
    int mult = 1;

    setup();
    put_config(1, &c);
    settings.gps = GPS_MODE_ON;
    settings.location_lat = location_fixed(LAT);
    settings.location_lon = location_fixed(LON);
    memset(&gps, 0, sizeof(gps));
    gps.fix = gps.has_position = gps.has_speed = true;
    gps.latitude = 451234;
    gps.longitude = -756789;
    beaconing(MODE_AUTO, ST_GPS | ST_DECAY, 0); // 12 s
    for (int beacon = 0; beacon < 9;) {
        int before = frames;

        tick();
        if (frames != before) {
            uint32_t gap = frame_time - last;

            if (beacon > 0) {
                CHECK(gap >= 12000U * mult && gap <= 12000U * mult + 1500, "auto beacon %d: %u ms after the last, "
                      "expected %u", beacon, (unsigned)gap, 12000U * mult);
                mult = (mult < 32) ? mult * 2 : 32;
            }
            last = frame_time;
            beacon++;
            advance(100);
            finish(RADIO_SENT, RADIO_SENT);
            CHECK(notices == beacon && last_notice == TEXT_NOTICE_SENT, "auto: %d notices for %d beacons", notices,
                  beacon);
        }
        advance(100);
        if (now_ms > 4000000) {
            fail("auto: only %d beacons", beacon);
            break;
        }
    }
    // Moving more than 15 m: back to the interval itself, after the beacon that saw the move
    gps.latitude += 10; // 111 m
    for (int beacon = 0; beacon < 3 && now_ms < 8000000;) {
        int before = frames;

        tick();
        if (frames != before) {
            uint32_t gap = frame_time - last;

            CHECK(beacon < 2 || (gap >= 12000 && gap <= 13500), "auto after a move: beacon %d %u ms after the last",
                  beacon, (unsigned)gap);
            last = frame_time;
            beacon++;
            advance(100);
            finish(RADIO_SENT, RADIO_SENT);
        }
        advance(100);
    }
    CHECK(sounds == 0, "auto: %d sounds", sounds);
}

// Auto without decay: a busy channel is tried again at the next check, silently; the radio refusing too
static void auto_retry(void)
{
    codeplug_aprs_config_t c = new_config("AUTO");

    setup();
    config_position(&c, LAT, LON);
    put_config(1, &c);
    beaconing(MODE_AUTO, 0, 1); // 30 s
    tick();
    CHECK(frames == 1, "auto: no first beacon");
    uint32_t first = frame_time;

    advance(100);
    finish(RADIO_BUSY, RADIO_SENT);
    CHECK(sounds == 0 && notices == 0, "auto busy: %d sounds, %d notices", sounds, notices);
    while ((frames == 1) && (now_ms < first + 5000)) {
        advance(100);
        tick();
    }
    CHECK(frames == 2 && frame_time - first <= 1200, "auto busy: tried again after %u ms", (unsigned)(frame_time - first));
    advance(100);
    finish(RADIO_SENT, RADIO_SENT);
    uint32_t sent_at = now_ms;

    refuse_afsk = true;
    while (now_ms < sent_at + 31500) {
        advance(100);
        tick();
    }
    CHECK(frames == 2, "auto refused: %d frames", frames);
    refuse_afsk = false;
    advance(1000);
    tick();
    CHECK(frames == 3, "auto: not sent once the radio takes it again");
    CHECK(sounds == 0, "auto: %d sounds", sounds);
    // A manual beacon in auto mode (SK1 + 3)
    advance(100);
    finish(RADIO_SENT, RADIO_SENT);
    CHECK(manual_beacon(RADIO_SENT) && frames == 4, "auto mode: SK1 + 3 not sent");
}

// PTT mode: a beacon after a transmission on the channel (never on the configuration's frequency), at most one each
// interval
static void ptt(void)
{
    codeplug_aprs_config_t c = new_config("PTT");

    setup();
    config_position(&c, LAT, LON);
    config_frequency(&c, 14480000);
    put_config(1, &c);
    beaconing(MODE_PTT, 0, 2); // 60 s
    tick();
    transmitting = true;
    aprs_after_ptt();
    tick();
    CHECK(frames == 0, "PTT held: beacon sent");
    transmitting = false;
    advance(100);
    tick();
    CHECK(frames == 1 && frame_frequency == 0, "after the PTT: %d frames, frequency %u", frames,
          (unsigned)frame_frequency);
    CHECK(last_notice == TEXT_NOTICE_SENDING, "after the PTT: notice %d", (int)last_notice);
    advance(100);
    finish(RADIO_SENT, RADIO_SENT);
    advance(10000);
    aprs_after_ptt();
    tick();
    CHECK(frames == 1 && sounds == 0, "PTT within the interval: %d frames, %d sounds", frames, sounds);
    advance(51000);
    aprs_after_ptt();
    tick();
    CHECK(frames == 2, "PTT after the interval: no beacon");
    advance(100);
    finish(RADIO_SENT, RADIO_SENT);
    // On a DMR channel: AFSK needs an FM channel in PTT mode
    channel.mode = CODEPLUG_MODE_DMR;
    advance(61000);
    aprs_after_ptt();
    tick();
    CHECK(frames == 2, "PTT on a DMR channel: beacon sent");
    // No position: the error tone
    channel.mode = CODEPLUG_MODE_FM;
    c = new_config("NOPOS");
    put_config(2, &c);
    channel.aprs_config_index = 2;
    tick();
    int before = sounds;

    aprs_after_ptt();
    tick();
    CHECK(frames == 2 && sounds == before + 1 && last_sound == SOUND_ERROR, "PTT without a position: %d sounds",
          sounds - before);
}

// Feeds the GPS a position moving at speed_kn toward course (degrees) for seconds, one check a second; the beacons
// sent meanwhile (each answered "sent")
static double sim_lat = 45.5;
static double sim_lon = -73.5;

static int drive(double speed_kn, double course, int seconds, uint32_t *first_beacon_ms)
{
    int sent = 0;

    gps.speed_ckn = (uint32_t)llround(speed_kn * 100);
    for (int s = 0; s < seconds * 10; s++) {
        int before = frames;

        advance(100);
        if ((s % 10) == 0) {
            double m = speed_kn * 0.514444;

            sim_lat += m * cos(course * M_PI / 180) / 111195.0;
            sim_lon += m * sin(course * M_PI / 180) / (111195.0 * cos(sim_lat * M_PI / 180));
            gps.latitude = (int32_t)llround(sim_lat * 1E4);
            gps.longitude = (int32_t)llround(sim_lon * 1E4);
        }
        tick();
        if (frames != before) {
            if ((sent == 0) && first_beacon_ms) {
                *first_beacon_ms = frame_time;
            }
            sent++;
            advance(100);
            finish(RADIO_SENT, RADIO_SENT);
        }
    }
    return sent;
}

// Drives until a beacon goes out (at most max_s seconds): its time, 0 for none
static uint32_t until_beacon(double speed_kn, double course, int max_s)
{
    uint32_t at = 0;

    for (int s = 0; (s < max_s) && (at == 0); s++) {
        drive(speed_kn, course, 1, &at);
    }
    return at;
}

// Smart beaconing (low 5 km/h, high 60 km/h, slow 10 min, fast 60 s, turn 20 degrees + 240 / mph, 10 s): fast and
// slow rates, a corner beaconing at once, a small turn not
static void smart(void)
{
    codeplug_aprs_config_t c = new_config("SMART");
    uint32_t at;
    uint32_t last;

    setup();
    put_config(1, &c);
    settings.gps = GPS_MODE_ON;
    beaconing(MODE_SMART, ST_GPS, 0);
    smart_settings(5, 60, 10, 60, 20, 24, 10);
    memset(&gps, 0, sizeof(gps));
    gps.fix = gps.has_position = gps.has_speed = true;
    gps.latitude = (int32_t)llround(sim_lat * 1E4);
    gps.longitude = (int32_t)llround(sim_lon * 1E4);
    tick();
    CHECK(frames == 1, "smart: no beacon at the first fix");
    finish(RADIO_SENT, RADIO_SENT);

    // 100 km/h (54 kn) north: the fast rate
    until_beacon(54, 0, 70);
    last = frame_time;
    at = until_beacon(54, 0, 70);
    CHECK(at - last >= 60000 && at - last <= 61500, "smart fast: beacon %u ms after the last, expected 60 s",
          (unsigned)(at - last));
    last = at;

    // A small turn (10 degrees) 15 s on: no beacon before the fast rate
    drive(54, 0, 15, NULL);
    CHECK(drive(54, 10, 30, NULL) == 0, "smart: a 10 degree turn beaconed");
    // Then a sharp one (90 degrees, east): at once
    at = until_beacon(54, 90, 5);
    CHECK(at && at - last < 50000, "smart: no beacon at a 90 degree turn");
    last = at;
    // Another sharp turn (south) 3 s later: waits for the turn time (10 s)
    at = until_beacon(54, 180, 30);
    CHECK(at - last >= 10000 && at - last <= 13000, "smart: corner beacon %u ms after the last, expected the turn "
          "time (10 s)", (unsigned)(at - last));
    last = at;

    // Stopped: one beacon at the fast rate (the last one was fast), then the slow rate (10 min)
    at = until_beacon(0, 0, 70);
    CHECK(at - last >= 60000 && at - last <= 61500, "smart stopping: beacon %u ms after the last", (unsigned)(at - last));
    last = at;
    at = until_beacon(0, 0, 700);
    CHECK(at - last >= 600000 && at - last <= 601500, "smart stopped: beacon %u ms after the last, expected 600 s",
          (unsigned)(at - last));
    last = at;

    // 30 km/h: between the fast and the slow rate
    at = until_beacon(16.2, 0, 700);
    last = at;
    at = until_beacon(16.2, 0, 700);
    CHECK(at - last > 61500 && at - last < 598000, "smart 30 km/h: beacon %u ms after the last", (unsigned)(at - last));

    // The fix lost: no beacons; the fix back: one at once (no previous position)
    gps.fix = false;
    CHECK(drive(0, 0, 30, NULL) == 0, "smart without a fix: beacon sent");
    gps.fix = true;
    CHECK(drive(0, 0, 3, NULL) == 1, "smart: no beacon when the fix came back");
    CHECK(sounds == 0, "smart: %d sounds", sounds);
}

/* Smart beaconing with values outside the APRS options' ranges (va3bpf/OpenDMR#497, fixed by #500): a new radio's
   settings are all 0, and with only the mode set to Smart the slow rate of 0 beaconed one transmission after another,
   kept over a power cycle. Since #500 aprs.c uses each value within the options' ranges, a value of 0 as the range's
   minimum. The ranges: the PR gives slow rate at least 1 min and fast rate at least 10 s; the others are the limits
   the options screen offered before #500 (no document gives them; now in aprs.h): slow rate 1 - 100 min, fast rate 10 - 180 s, low speed 2 - 30 km/h,
   high speed 2 - 90 km/h, turn angle 5 - 90 degrees, turn slope 1 - 255 (x 10 degrees / mph), turn time 5 - 180 s. */

// The PR's own test: Smart, every other field 0, the configuration's position: one beacon at once, the next at 60 s
// (#500: "one at 0 s, the next at 60 s"; 0.12.3 sent them back to back)
static void smart_zero(void)
{
    codeplug_aprs_config_t c = new_config("ZERO");
    uint32_t last;
    uint32_t first_gap = 0;
    uint32_t shortest = UINT32_MAX;
    int sent = 0;

    setup();
    config_position(&c, LAT, LON);
    put_config(1, &c);
    beaconing(MODE_SMART, 0x02, 0); // the position: the channel's configuration
    tick();
    CHECK(frames == 1, "smart all 0, at once: %d beacons, expected 1", frames);
    last = frame_time;
    finish(RADIO_SENT, RADIO_SENT);
    for (int t = 0; t < 1250; t++) { // 125 s
        int before = frames;

        advance(100);
        tick();
        if (frames != before) {
            uint32_t gap = frame_time - last;

            if (sent++ == 0) {
                first_gap = gap;
            }
            shortest = (gap < shortest) ? gap : shortest;
            last = frame_time;
            advance(100);
            finish(RADIO_SENT, RADIO_SENT);
        }
    }
    CHECK(first_gap >= 60000 && first_gap <= 61500, "smart all 0, the next beacon: %u ms after the first, expected "
          "60 s (the slow rate at its 1 min)", (unsigned)first_gap);
    CHECK(shortest >= 60000, "smart all 0, beacons apart: %u ms the shortest gap, expected at least 60 s",
          (unsigned)shortest);
    CHECK(sent == 2, "smart all 0, in 125 s: %d more beacons, expected 2 (60 s and 120 s)", sent);
}

// The GPS at (lat_u, lon_u) in 1E-4 degrees, moved (dlat, dlon) each every_s seconds (0: not moved) at kmh: one check
// a second, ticks of 100 ms, until a beacon (at most max_s seconds). The time since the last beacon; 0: none.
static int32_t lat_u = 455000;
static int32_t lon_u = -735000;
static uint32_t last_beacon;

static uint32_t walk(int dlat, int dlon, int every_s, double kmh, int max_s)
{
    gps.speed_ckn = (uint32_t)llround(kmh / 1.852 * 100);
    for (int s = 0; s < max_s; s++) {
        if (every_s && ((s % every_s) == 0)) {
            lat_u += dlat;
            lon_u += dlon;
        }
        gps.latitude = lat_u;
        gps.longitude = lon_u;
        for (int t = 0; t < 10; t++) {
            int before = frames;

            advance(100);
            tick();
            if (frames != before) {
                uint32_t gap = frame_time - last_beacon;

                last_beacon = frame_time;
                advance(100);
                finish(RADIO_SENT, RADIO_SENT);
                return gap;
            }
        }
    }
    return 0;
}

// Smart beaconing from the start (the mode off, then Smart): the GPS still at kmh, the first beacon at once
static void smart_begin(int low_kmh, int high_kmh, int slow_min, int fast_s, int angle, int slope, int turn_s,
                        double kmh)
{
    beaconing(MODE_OFF, ST_GPS, 0);
    tick();
    smart_settings(low_kmh, high_kmh, slow_min, fast_s, angle, slope, turn_s);
    beaconing(MODE_SMART, ST_GPS, 0);
    CHECK(walk(0, 0, 0, kmh, 3) != 0, "smart begin: no beacon at the first fix");
}

static void smart_gps(void)
{
    codeplug_aprs_config_t c = new_config("SMART");

    setup();
    put_config(1, &c);
    settings.gps = GPS_MODE_ON;
    memset(&gps, 0, sizeof(gps));
    gps.fix = gps.has_position = gps.has_speed = true;
}

static void expect_gap(const char *what, uint32_t gap, uint32_t from_ms, uint32_t to_ms)
{
    CHECK(gap >= from_ms && gap <= to_ms, "%s: beacon %u ms after the last, expected %u - %u ms", what, (unsigned)gap,
          (unsigned)from_ms, (unsigned)to_ms);
}

// The rates and speeds: the GPS still (no distance, no turn), its speed alone. The other fields within their ranges:
// low 5 km/h, high 60 km/h, slow 10 min, fast 60 s, turn 20 degrees + 240 / mph, 10 s.
// A high speed of 0 is left out: used as 2 km/h it is under every low speed (2 at least), as 0 was, the fast rate
// above the low speed either way. A turn slope cannot be past its maximum: 255 is the most its 8 bits hold.
static void smart_rates_clamped(void)
{
    smart_gps();

    smart_begin(5, 60, 0, 60, 20, 24, 10, 0);
    expect_gap("slow rate 0, stopped", walk(0, 0, 0, 0, 120), 60000, 61500); // 1 min

    smart_begin(5, 60, 127, 60, 20, 24, 10, 0);
    expect_gap("slow rate 127, stopped", walk(0, 0, 0, 0, 7700), 6000000, 6001500); // 100 min

    smart_begin(5, 60, 10, 0, 20, 24, 10, 100);
    expect_gap("fast rate 0, at 100 km/h", walk(0, 0, 0, 100, 120), 10000, 11500); // 10 s

    smart_begin(5, 60, 10, 255, 20, 24, 10, 100);
    expect_gap("fast rate 255, at 100 km/h", walk(0, 0, 0, 100, 400), 180000, 181500); // 180 s

    // Low speed 0 used as 2 km/h: 1.5 km/h is under it, the slow rate (as 0, anything above it was faster)
    smart_begin(0, 60, 10, 60, 20, 24, 10, 1.5);
    expect_gap("low speed 0, at 1.5 km/h", walk(0, 0, 0, 1.5, 700), 600000, 601500);

    // Low speed 31 used as 30 km/h: 30.8 km/h is above it and under the high speed (32): between the two rates
    smart_begin(31, 32, 10, 60, 20, 24, 10, 30.8);
    uint32_t gap = walk(0, 0, 0, 30.8, 700);
    CHECK(gap > 61500 && gap < 598000, "low speed 31, at 30.8 km/h: beacon %u ms after the last, expected between the "
          "fast (60 s) and the slow rate (600 s)", (unsigned)gap);

    // High speed 127 used as 90 km/h: 100 km/h is above it, the fast rate
    smart_begin(5, 127, 10, 60, 20, 24, 10, 100);
    expect_gap("high speed 127, at 100 km/h", walk(0, 0, 0, 100, 400), 60000, 61500);
}

// Heading north from a beacon: east until a beacon, then north until one (a 90 degree turn, or the rate)
static void head_north(double kmh, int every_s)
{
    CHECK(walk(0, 1, every_s, kmh, 800) != 0, "head north: no beacon heading east");
    CHECK(walk(1, 0, every_s, kmh, 800) != 0, "head north: no beacon heading north");
}

// The turns: moving, a beacon heading north, then the course turned. Steps of whole 1E-4 degrees, so the course is
// the same every check. The rates kept long (fast 180 s, slow 10 min) so that only a corner beacons within a minute.
static void smart_turns_clamped(void)
{
    smart_gps();

    // Turn angle 0 used as 5 degrees: a 4 degree turn (10 north, 1 east) at 40 km/h with slope 1 (0.4 degrees more)
    smart_begin(5, 60, 10, 180, 0, 1, 10, 40);
    head_north(40, 1);
    CHECK(walk(10, 1, 3, 40, 60) == 0, "turn angle 0, a 4 degree turn: beaconed within 60 s (threshold 5 degrees)");

    // Turn angle 127 used as 90 degrees: a 110 degree turn (1 south, 4 east) beacons after the turn time (10 s);
    // 127 would have been capped at 120 degrees, and no corner
    smart_begin(5, 60, 10, 180, 127, 1, 10, 40);
    head_north(40, 1);
    expect_gap("turn angle 127, a 110 degree turn", walk(-1, 4, 1, 40, 60), 10000, 13000);

    // Turn slope 0 used as 1: at 2 km/h (1.24 mph) 1 adds 8 degrees to the turn angle (5): an 8 degree turn (5 north,
    // 1 east) under it; 0 added nothing
    smart_begin(5, 60, 10, 180, 5, 0, 10, 2);
    head_north(2, 1);
    CHECK(walk(5, 1, 3, 2, 60) == 0, "turn slope 0, an 8 degree turn at 2 km/h: beaconed within 60 s (threshold 13 "
          "degrees)");

    // Turn time 0 used as 5 s: a 90 degree turn just after a beacon waits 5 s
    smart_begin(5, 60, 10, 180, 20, 24, 0, 28);
    head_north(28, 1);
    expect_gap("turn time 0, a 90 degree turn", walk(0, 1, 1, 28, 60), 5000, 6500);

    // Turn time 255 used as 180 s: a 90 degree turn at 14 km/h, under the low speed (30): the slow rate (10 min) apart
    smart_begin(30, 60, 10, 180, 20, 24, 255, 14);
    head_north(14, 2);
    expect_gap("turn time 255, a 90 degree turn", walk(0, 1, 2, 14, 400), 180000, 181500);
}

// The satellite screen: the configuration named as the satellite (case blind, trailing spaces), its path, on the
// channel's frequency; the channel's configuration back afterwards
static void satellite(void)
{
    codeplug_aprs_config_t chan = new_config("CHAN");
    codeplug_aprs_config_t iss = new_config("RS0ISS");
    codeplug_aprs_config_t full = new_config("ABCDEFGH");

    setup();
    config_position(&chan, LAT, LON);
    config_path(&chan, 0, "WIDE1", 1);
    config_path(&iss, 0, "ARISS", 0);
    config_frequency(&iss, 14582500);
    put_config(1, &chan);
    put_config(4, &iss);
    put_config(5, &full);
    settings.location_lat = location_fixed(10.5);
    settings.location_lon = location_fixed(-20.25);
    beaconing(MODE_MANUAL, 0, 0);
    tick();

    aprs_send_satellite("rs0iss  ");
    aprs_send_satellite("other"); // a second ask before the first is taken: ignored
    CHECK(aprs_is_sending(), "satellite asked: not sending");
    tick();
    if (decoded("satellite")) {
        CHECK(ax.addresses == 3, "satellite: %d addresses", ax.addresses);
        expect_address("satellite", 2, "ARISS", 0);
        CHECK(fabs(pos.lat - 10.5) < 1e-4 && fabs(pos.lon + 20.25) < 1e-4, "satellite: %.5f %.5f", pos.lat,
              pos.lon);
        CHECK(frame_frequency == 0, "satellite: frequency %u (the screen tuned the channel)",
              (unsigned)frame_frequency);
    }
    CHECK(last_notice == TEXT_NOTICE_SENDING && aprs_is_sending(), "satellite: notice %d", (int)last_notice);
    aprs_send_satellite("RS0ISS");
    tick();
    CHECK(frames == 1 && last_sound == SOUND_ERROR, "satellite while a frame is with the radio: %d frames", frames);
    finish(RADIO_SENT, RADIO_SENT);
    CHECK(manual_beacon(RADIO_SENT) && decoded("channel after satellite"), "channel beacon after the satellite");
    expect_address("channel after satellite", 2, "WIDE1", 1);
    CHECK(fabs(pos.lat - LAT) < 1e-4, "channel after satellite: latitude %.5f", pos.lat);

    int before = frames;

    aprs_send_satellite("SO50");
    tick();
    CHECK(frames == before && last_sound == SOUND_ERROR && last_notice == TEXT_NOTICE_NOT_SENT,
          "unknown satellite: %d frames", frames - before);
    aprs_send_satellite("RS0ISSXYZ"); // longer than a name: no match
    tick();
    CHECK(frames == before, "RS0ISSXYZ matched RS0ISS");
    aprs_send_satellite("abcdefgh");
    tick();
    CHECK(frames == before + 1, "full 8 character name not matched");
    finish(RADIO_SENT, RADIO_SENT);

    // From the GPS when the options say so: none without a fix
    settings.gps = GPS_MODE_ON;
    beaconing(MODE_MANUAL, ST_GPS, 0);
    tick();
    memset(&gps, 0, sizeof(gps));
    before = frames;
    aprs_send_satellite("RS0ISS");
    tick();
    CHECK(frames == before, "satellite without a GPS fix: sent");
    gps.fix = gps.has_position = true;
    gps.latitude = 123456;
    gps.longitude = -654321;
    aprs_send_satellite("RS0ISS");
    tick();
    if (decoded("satellite GPS")) {
        CHECK(fabs(pos.lat - 12.3456) < 1e-4 && fabs(pos.lon + 65.4321) < 1e-4, "satellite GPS: %.5f %.5f", pos.lat,
              pos.lon);
    }
    finish(RADIO_SENT, RADIO_SENT);
    refuse_afsk = true;
    aprs_send_satellite("RS0ISS");
    tick();
    CHECK(last_notice == TEXT_NOTICE_NOT_SENT, "satellite refused by the radio: notice %d", (int)last_notice);
    // No configuration found and none fixed: the settings' location with GPS off
    refuse_afsk = false;
    settings.gps = GPS_MODE_OFF;
    settings.location_lat = 0x7F000000UL;
    before = frames;
    aprs_send_satellite("RS0ISS");
    tick();
    CHECK(frames == before, "satellite without a position: sent");
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"crc_reference", crc_reference},
    {"frame_plain", frame_plain},
    {"frame_hemispheres", frame_hemispheres},
    {"frame_compressed", frame_compressed},
    {"minutes_round_up", minutes_round_up},
    {"ambiguity", ambiguity},
    {"qsy", qsy},
    {"paths", paths},
    {"gps_moving", gps_moving},
    {"first_course", first_course},
    {"beacon_after_channel_change", beacon_after_channel_change},
    {"settings_location", settings_location},
    {"manual_refused", manual_refused},
    {"no_callsign", no_callsign},
    {"frequency", frequency},
    {"digital_call", digital_call},
    {"dmr_report", dmr_report},
    {"ysf_burst", ysf_burst},
    {"ysf_via", ysf_via},
    {"auto_decay", auto_decay},
    {"auto_retry", auto_retry},
    {"ptt", ptt},
    {"smart", smart},
    {"smart_zero", smart_zero},
    {"smart_rates_clamped", smart_rates_clamped},
    {"smart_turns_clamped", smart_turns_clamped},
    {"satellite", satellite},
};

int main(int argc, char **argv)
{
    if (argc < 2) { // [--no-dump]: nothing else is printed anyway (testlib/known_fault.py)
        printf("usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            crc_reference();
            scenarios[i].run();
            printf("END %d\n", failures);
            return failures ? 1 : 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
