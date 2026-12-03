// Amateur satellite predictions (src/services/satellite.c, Plan 13 in float), PC test. The keps are written as the
// CPS does (tools/satellite/write_keps.py: the TLE fields, 4 bits a character). The expected positions, passes and
// Doppler shifts come from a reference model written here in double from the TLE text: two-body Kepler with the J2
// secular drift of the node and perigee, the TLE's first derivative of the mean motion, the IAU 1982 GMST and a WGS-84
// observer. pytest -k position, or: ./position_satellite <scenario>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "custom_data.h"
#include "flash.h"
#include "satellite.h"
#include "settings.h"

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

/* Fakes: the custom data block in a flash array */

#define BLOCK_ADDRESS 0x20100
#define RECORD        100

settings_t settings;
static bool settings_ok = true;
static uint8_t block[SATELLITE_MAX * RECORD + 20];
static bool block_present = true;
static uint32_t flash_limit = sizeof(block); // reads beyond fail

bool settings_valid(void) { return settings_ok; }

uint32_t custom_data_find(uint32_t type, uint32_t *length)
{
    if (length) {
        *length = sizeof(block);
    }
    return ((type == CUSTOM_DATA_TYPE_SATELLITE_TLE) && block_present) ? BLOCK_ADDRESS : 0;
}

bool flash_read(uint32_t address, uint8_t *data, uint32_t length)
{
    if ((address < BLOCK_ADDRESS) || (address - BLOCK_ADDRESS + length > flash_limit)) {
        return false;
    }
    memcpy(data, &block[address - BLOCK_ADDRESS], length);
    return true;
}

/* The keps as the CPS writes them */

typedef struct {
    const char *name;
    const char *line1;
    const char *line2;
} tle_t;

static void compress(const char *text, int length, uint8_t *out)
{
    static const char chars[] = "0123456789. +-*";

    for (int i = 0; i < length; i++) {
        const char *a = strchr(chars, text[2 * i]);
        const char *b = strchr(chars, text[2 * i + 1]);

        out[i] = (uint8_t)(((a ? a - chars : 11) << 4) | (b ? b - chars : 11));
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

// write_keps.py record(): name (8), line 1 columns 19-32 and 34-43 (24 characters), line 2 columns 9-16, 18-25,
// 27-33, 35-42, 44-51, 53-68 (56), then Rx1, Tx1, CTCSS, arm CTCSS, Rx2, Tx2, Rx3, Tx3 (Hz, tenths of Hz)
static void put_record(int n, const tle_t *t, uint32_t rx1, uint32_t tx1, uint16_t ctcss, uint32_t rx2, uint32_t tx2)
{
    uint8_t *r = &block[n * RECORD];
    char l1[25];
    char l2[58];

    memset(r, 0, RECORD);
    memset(r, ' ', 8);
    memcpy(r, t->name, strlen(t->name) < 8 ? strlen(t->name) : 8);
    snprintf(l1, sizeof(l1), "%.14s%.10s", t->line1 + 18, t->line1 + 33);
    snprintf(l2, sizeof(l2), "%.8s%.8s%.7s%.8s%.8s%.16s ", t->line2 + 8, t->line2 + 17, t->line2 + 26, t->line2 + 34,
             t->line2 + 43, t->line2 + 52);
    compress(l1, 12, &r[8]);
    compress(l2, 28, &r[20]);
    put32(&r[48], rx1);
    put32(&r[52], tx1);
    r[56] = (uint8_t)ctcss;
    r[57] = (uint8_t)(ctcss >> 8);
    r[58] = 0x34;
    r[59] = 0x12;
    put32(&r[60], rx2);
    put32(&r[64], tx2);
    put32(&r[68], 435000000);
    put32(&r[72], 0);
}

static void end_records(int n)
{
    if (n < SATELLITE_MAX) {
        memset(&block[n * RECORD], 0xFF, RECORD);
    }
}

// The settings' fixed point location: sign bit 31, degrees in bits 30..23, 1/100000 below
static uint32_t location_fixed(double degrees)
{
    uint32_t e5 = (uint32_t)llround(fabs(degrees) * 1E5);

    return ((e5 / 100000) << 23) | (e5 % 100000) | ((degrees < 0) ? 0x80000000UL : 0);
}

static void observer_at(double lat, double lon)
{
    settings.location_lat = location_fixed(lat);
    settings.location_lon = location_fixed(lon);
    CHECK(satellite_set_observer_from_settings(), "observer %.4f %.4f refused", lat, lon);
}

/* The reference model (double, from the TLE text) */

typedef struct {
    double epoch_jd;
    double n0;     // rad / s
    double ndot2;  // rad / s^2 (the TLE's n-dot / 2)
    double e, i, raan, argp, m0;
    double a0;
    double raan_dot, argp_dot; // rad / s
} orbit_t;

static double field(const char *line, int from, int to) // columns, 1 based, inclusive
{
    char buf[32];
    int n = to - from + 1;

    memcpy(buf, line + from - 1, (size_t)n);
    buf[n] = 0;
    return atof(buf);
}

static double julian_day(int y, int m, int d) // 0h UT
{
    int a = (14 - m) / 12;
    int yy = y + 4800 - a;
    int mm = m + 12 * a - 3;
    long jdn = d + (153 * mm + 2) / 5 + 365L * yy + yy / 4 - yy / 100 + yy / 400 - 32045;

    return (double)jdn - 0.5;
}

#define MU    398600.4418
#define RE    6378.137
#define J2    1.08262668e-3
#define WGS_F (1 / 298.257223563)
#define C_KMS 299792.458
#define DEG   (M_PI / 180)

static orbit_t orbit_from(const tle_t *t)
{
    orbit_t o;
    int yy = (int)field(t->line1, 19, 20);
    double day = field(t->line1, 21, 32);
    char nd[16];

    snprintf(nd, sizeof(nd), "%.10s", t->line1 + 33);
    o.epoch_jd = julian_day((yy < 57) ? 2000 + yy : 1900 + yy, 1, 1) + day - 1;
    o.n0 = field(t->line2, 53, 63) * 2 * M_PI / 86400;
    o.ndot2 = atof(nd) * 2 * M_PI / (86400.0 * 86400.0);
    char ecc[16] = "0.";

    strncat(ecc, t->line2 + 26, 7);
    o.e = atof(ecc);
    o.i = field(t->line2, 9, 16) * DEG;
    o.raan = field(t->line2, 18, 25) * DEG;
    o.argp = field(t->line2, 35, 42) * DEG;
    o.m0 = field(t->line2, 44, 51) * DEG;
    o.a0 = cbrt(MU / (o.n0 * o.n0));

    double p = o.a0 * (1 - o.e * o.e);
    double k = o.n0 * J2 * (RE / p) * (RE / p);

    o.raan_dot = -1.5 * k * cos(o.i);
    o.argp_dot = 0.75 * k * (5 * cos(o.i) * cos(o.i) - 1);
    return o;
}

static double gmst_rad(double jd) // IAU 1982
{
    double t = (jd - 2451545.0) / 36525;
    double s = 67310.54841 + (876600.0 * 3600 + 8640184.812866) * t + 0.093104 * t * t - 6.2e-6 * t * t * t;

    s = fmod(s, 86400.0);
    s = (s < 0) ? s + 86400 : s;
    return s / 240 * DEG;
}

static void ecef(const orbit_t *o, double utc, double r[3])
{
    double jd = 2440587.5 + utc / 86400;
    double dt = (jd - o->epoch_jd) * 86400;
    double n = o->n0 + 2 * o->ndot2 * dt;
    double a = o->a0 * pow(o->n0 / n, 2.0 / 3);
    double m = fmod(o->m0 + o->n0 * dt + o->ndot2 * dt * dt, 2 * M_PI);
    double ea = m;

    for (int k = 0; k < 50; k++) {
        ea -= (ea - o->e * sin(ea) - m) / (1 - o->e * cos(ea));
    }
    double xp = a * (cos(ea) - o->e);
    double yp = a * sqrt(1 - o->e * o->e) * sin(ea);
    double w = o->argp + o->argp_dot * dt;
    double om = o->raan + o->raan_dot * dt;
    double x1 = xp * cos(w) - yp * sin(w); // R3(-w)
    double y1 = xp * sin(w) + yp * cos(w);
    double x2 = x1;                         // R1(-i)
    double y2 = y1 * cos(o->i);
    double z2 = y1 * sin(o->i);
    double xi = x2 * cos(om) - y2 * sin(om); // R3(-RAAN)
    double yi = x2 * sin(om) + y2 * cos(om);
    double th = gmst_rad(jd);

    r[0] = xi * cos(th) + yi * sin(th);
    r[1] = -xi * sin(th) + yi * cos(th);
    r[2] = z2;
}

typedef struct {
    double el, az, range, range_rate;
} topo_t;

static double obs_lat, obs_lon;

static double range_at(const orbit_t *o, double utc, double *el, double *az)
{
    double phi = obs_lat * DEG;
    double lam = obs_lon * DEG;
    double e2 = WGS_F * (2 - WGS_F);
    double nn = RE / sqrt(1 - e2 * sin(phi) * sin(phi));
    double obs[3] = {nn * cos(phi) * cos(lam), nn * cos(phi) * sin(lam), nn * (1 - e2) * sin(phi)};
    double r[3];

    ecef(o, utc, r);
    double d[3] = {r[0] - obs[0], r[1] - obs[1], r[2] - obs[2]};
    double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    double up = (d[0] * cos(phi) * cos(lam) + d[1] * cos(phi) * sin(lam) + d[2] * sin(phi)) / len;
    double east = (-d[0] * sin(lam) + d[1] * cos(lam)) / len;
    double north = (-d[0] * sin(phi) * cos(lam) - d[1] * sin(phi) * sin(lam) + d[2] * cos(phi)) / len;

    if (el) {
        *el = asin(up) / DEG;
    }
    if (az) {
        *az = fmod(atan2(east, north) / DEG + 360, 360);
    }
    return len;
}

static topo_t reference(const orbit_t *o, double utc)
{
    topo_t t;

    t.range = range_at(o, utc, &t.el, &t.az);
    t.range_rate = range_at(o, utc + 0.5, NULL, NULL) - range_at(o, utc - 0.5, NULL, NULL);
    return t;
}

typedef struct {
    double aos, los, max_el;
} ref_pass_t;

// The reference's passes from t0 for hours: 10 s scan, crossings to 0.1 s
static int reference_passes(const orbit_t *o, double t0, double hours, ref_pass_t *out, int max)
{
    int n = 0;
    bool up = reference(o, t0).el >= 0;
    double aos = -1;

    for (double t = t0 + 10; (t <= t0 + hours * 3600) && (n < max); t += 10) {
        bool now_up = reference(o, t).el >= 0;

        if (now_up == up) {
            continue;
        }
        double lo = t - 10;
        double hi = t;

        while (hi - lo > 0.1) {
            double mid = (lo + hi) / 2;

            if ((reference(o, mid).el >= 0) == up) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        if (now_up) {
            aos = hi;
        } else if (aos >= 0) {
            out[n].aos = aos;
            out[n].los = lo;
            out[n].max_el = -90;
            for (double m = aos; m <= lo; m += 1) {
                out[n].max_el = fmax(out[n].max_el, reference(o, m).el);
            }
            n++;
        }
        up = now_up;
    }
    return n;
}

static double unix_of_jd(double jd)
{
    return (jd - 2440587.5) * 86400;
}

/* TLEs */

// The ISS's published example TLE (epoch 2008 day 264.5) moved to 2026 day 100.5: Plan 13's GHA of Aries starts
// in 2010, and keps are always current
static const tle_t ISS_EXAMPLE = {
    "ISS",
    "1 25544U 98067A   26100.51782528 -.00002182  00000-0 -11606-4 0  2927",
    "2 25544  51.6416 247.4627 0006703 130.5360 325.0288 15.72125391563537",
};

// An ISS-like orbit with its epoch 2.4 hours before 2026 (day 365.9 of 2025)
static const tle_t ISS_NEW_YEAR = {
    "ISS2026",
    "1 25544U 98067A   25365.90000000  .00016717  00000-0  10270-3 0  9005",
    "2 25544  51.6400 120.5000 0004000  80.0000 280.0000 15.50000000 10000",
};

// A leap year's last day: SO-50-like, epoch 2024 day 366.25
static const tle_t SO50_LEAP = {
    "SO50",
    "1 27607U 02058C   24366.25000000  .00000500  00000-0  80000-4 0  9990",
    "2 27607  64.5500 200.0000 0050000 150.0000 210.0000 14.80000000 10000",
};

// An equatorial orbit: never above the horizon at 70 degrees north
static const tle_t EQUATORIAL = {
    "EQ",
    "1 99999U 26001A   26100.00000000  .00000000  00000-0  00000-0 0  9990",
    "2 99999   0.1000  10.0000 0001000  10.0000  10.0000 15.00000000 10000",
};

static const double OTTAWA_LAT = 45.4215;
static const double OTTAWA_LON = -75.6972;

static uint32_t epoch_utc(const tle_t *t)
{
    return (uint32_t)llround(unix_of_jd(orbit_from(t).epoch_jd));
}

static void load(const tle_t *const *tles, int n)
{
    for (int i = 0; i < n; i++) {
        put_record(i, tles[i], 145800000, 145990000, 670, 145825000, 145825000);
    }
    end_records(n);
    CHECK(satellite_load() == n, "satellite_load(): %d satellites, expected %d", satellite_count(), n);
}

static double angle_diff(double a, double b)
{
    double d = fmod(fabs(a - b), 360);

    return (d > 180) ? 360 - d : d;
}

// satellite_look() against the reference: elevation and azimuth (where it is up) and the Doppler of 145.8 / 145.99
// MHz (5 % + 40 Hz) as the reference's within 3 s of t (the two orbit models drift a few seconds apart in a day,
// which near the zenith or the closest approach is degrees and kHz)
static void compare_look(const char *name, const orbit_t *o, uint32_t t, double el_tol, double az_tol)
{
    static const double f[2] = {145800000.0, 145990000.0};
    satellite_look_t look;
    double el_err = 999;
    double az_err = 999;
    double hz_err[2] = {1e9, 1e9};
    double hz_tol[2] = {0, 0};
    topo_t at_t = reference(o, t);

    satellite_look(0, t, &look);
    double got[2] = {f[0] - look.rx_hz[SATELLITE_FREQ_VOICE], look.tx_hz[SATELLITE_FREQ_VOICE] - f[1]};

    for (int dt = -3; dt <= 3; dt++) {
        topo_t r = reference(o, t + dt);

        el_err = fmin(el_err, fabs(look.elevation - r.el));
        az_err = fmin(az_err, angle_diff(look.azimuth, r.az));
        for (int k = 0; k < 2; k++) { // receive lower when moving away (range rate > 0), transmit higher
            double expected = f[k] * r.range_rate / C_KMS;

            if (fabs(got[k] - expected) < hz_err[k]) {
                hz_err[k] = fabs(got[k] - expected);
                hz_tol[k] = 0.05 * fabs(expected) + 40;
            }
        }
    }
    CHECK(el_err <= el_tol + 0.5, "%s at %u: elevation %d, reference %.2f", name, (unsigned)t, look.elevation,
          at_t.el);
    CHECK(look.azimuth >= 0 && look.azimuth < 360, "%s at %u: azimuth %d", name, (unsigned)t, look.azimuth);
    if (at_t.el > -10) {
        CHECK(az_err <= az_tol + 0.5, "%s at %u: azimuth %d, reference %.2f", name, (unsigned)t, look.azimuth,
              at_t.az);
        for (int k = 0; k < 2; k++) {
            CHECK(hz_err[k] <= hz_tol[k], "%s at %u: %s shifted %+.0f Hz, reference %+.0f", name, (unsigned)t,
                  k ? "transmit" : "receive", k ? got[k] : -got[k],
                  (k ? 1 : -1) * f[k] * at_t.range_rate / C_KMS);
        }
    }
}

// satellite_look() every 15 s through the reference's passes in hours from t0
static void compare_through_passes(const char *name, const orbit_t *o, double t0, double hours)
{
    ref_pass_t ref[24];
    int n = reference_passes(o, t0, hours, ref, 24);

    CHECK(n > 0, "%s: no reference pass", name);
    for (int p = 0; p < n; p++) {
        for (double t = ref[p].aos; t <= ref[p].los; t += 15) {
            compare_look(name, o, (uint32_t)t, 1.0, 2.0);
        }
    }
}

static int predict_all(uint32_t now, int budget, int max_steps)
{
    int steps = 0;

    satellite_predict_start(now);
    while (!satellite_predict_step(now, budget)) {
        if (++steps > max_steps) {
            fail("predictions not done after %d steps of %d", max_steps, budget);
            break;
        }
    }
    return steps;
}

// The predicted passes of satellite 0 against the reference's, from now (all 4 kept within 24 h)
static void compare_passes(const char *name, const orbit_t *o, uint32_t now)
{
    ref_pass_t ref[16];
    int n = reference_passes(o, now - 1800.0, 26, ref, 16);
    int count = satellite_pass_count(0);
    int r = 0;

    CHECK(count == SATELLITE_PASSES, "%s: %d passes, expected %d", name, count, SATELLITE_PASSES);
    for (int p = 0; p < count; p++) {
        const satellite_pass_t *pass = satellite_pass(0, p);

        // the reference's next pass that ends after now (the predictions start with one visible now)
        while ((r < n) && (ref[r].los < now)) {
            r++;
        }
        if (r == n) {
            fail("%s: pass %d (%u - %u) not in the reference", name, p, (unsigned)pass->aos, (unsigned)pass->los);
            break;
        }
        CHECK(pass->aos < pass->los, "%s pass %d: AOS %u after LOS %u", name, p, (unsigned)pass->aos,
              (unsigned)pass->los);
        CHECK(fabs(pass->aos - ref[r].aos) <= 20 && fabs(pass->los - ref[r].los) <= 20,
              "%s pass %d: %u - %u, reference %.0f - %.0f (max %.1f)", name, p, (unsigned)pass->aos,
              (unsigned)pass->los, ref[r].aos, ref[r].los, ref[r].max_el);
        CHECK(pass->los - pass->aos <= 15 * 60, "%s pass %d: %u s long", name, p, (unsigned)(pass->los - pass->aos));
        CHECK(pass->los <= now + 24 * 3600 + 15 * 60, "%s pass %d: beyond 24 h", name, p);
        if (p > 0) {
            CHECK(pass->aos > satellite_pass(0, p - 1)->los, "%s pass %d: before the last one ended", name, p);
        }
        int max = satellite_max_elevation(0, p);

        CHECK(fabs(max - ref[r].max_el) <= 1.0, "%s pass %d: max elevation %d, reference %.2f", name, p, max,
              ref[r].max_el);
        CHECK(satellite_max_elevation(0, p) == max && pass->max_elevation == max, "%s pass %d: max elevation not kept",
              name, p);
        r++;
    }
}

/* Scenarios */

static void reference_sanity(void)
{
    orbit_t o = orbit_from(&ISS_EXAMPLE);
    double r[3];
    double t0 = unix_of_jd(o.epoch_jd);

    // 2026 day 100.51782528 = 2026-04-10 12:25:40.1 UTC
    CHECK(fabs(t0 - 1775823940.1) < 0.5, "reference epoch %.1f", t0);
    // 15.72 revolutions a day: 91.6 min, 6725 km from the centre
    CHECK(fabs(2 * M_PI / o.n0 / 60 - 91.6) < 0.1, "reference period %.2f min", 2 * M_PI / o.n0 / 60);
    for (int k = 0; k < 10; k++) {
        ecef(&o, t0 + k * 600, r);
        double radius = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);

        CHECK(fabs(radius - 6725) < 15, "reference radius %.1f km", radius);
        CHECK(fabs(asin(r[2] / radius) / DEG) <= 51.7, "reference latitude beyond the inclination");
    }
    // GMST at J2000.0 (2000-01-01 12:00 UT1): 280.46061837 degrees
    CHECK(fabs(gmst_rad(2451545.0) / DEG - 280.46061837) < 1e-6, "GMST at J2000 %.6f", gmst_rad(2451545.0) / DEG);
}

// The records as the CPS writes them: names, frequencies, the end of the list
static void load_records(void)
{
    const tle_t *three[3] = {&ISS_EXAMPLE, &SO50_LEAP, &ISS_NEW_YEAR};
    tle_t long_name = ISS_EXAMPLE;
    const satellite_freq_t *f;

    block_present = false;
    CHECK(satellite_load() == 0 && satellite_count() == 0, "no custom data: %d satellites", satellite_count());
    CHECK(strcmp(satellite_name(0), "") == 0, "no satellites: name \"%s\"", satellite_name(0));
    block_present = true;

    long_name.name = "ABCDEFGHIJ"; // 8 characters kept, no terminator in the record
    three[1] = &long_name;
    load(three, 3);
    CHECK(strcmp(satellite_name(0), "ISS     ") == 0 && strcmp(satellite_name(1), "ABCDEFGH") == 0,
          "names \"%s\" \"%s\"", satellite_name(0), satellite_name(1));
    CHECK(strcmp(satellite_name(3), "") == 0 && strcmp(satellite_name(-1), "") == 0, "names out of range");
    f = satellite_freq(2, SATELLITE_FREQ_VOICE);
    CHECK(f->rx_hz == 145800000 && f->tx_hz == 145990000 && f->tx_ctcss == 670 && f->arm_ctcss == 0x1234,
          "voice: %u %u %u %u", (unsigned)f->rx_hz, (unsigned)f->tx_hz, f->tx_ctcss, f->arm_ctcss);
    f = satellite_freq(2, SATELLITE_FREQ_APRS);
    CHECK(f->rx_hz == 145825000 && f->tx_hz == 145825000, "APRS: %u %u", (unsigned)f->rx_hz, (unsigned)f->tx_hz);
    f = satellite_freq(2, SATELLITE_FREQ_OTHER);
    CHECK(f->rx_hz == 435000000 && f->tx_hz == 0, "other: %u %u", (unsigned)f->rx_hz, (unsigned)f->tx_hz);

    // The list ends at a name starting with 0 too, and at the end of what can be read
    block[RECORD] = 0;
    CHECK(satellite_load() == 1, "name 0: %d satellites", satellite_count());
    for (int i = 0; i < SATELLITE_MAX; i++) {
        put_record(i, &ISS_EXAMPLE, 1, 2, 0, 3, 4);
    }
    CHECK(satellite_load() == SATELLITE_MAX, "a full block: %d satellites", satellite_count());
    flash_limit = 7 * RECORD + 50;
    CHECK(satellite_load() == 7, "flash read failing after 7: %d satellites", satellite_count());
    flash_limit = sizeof(block);
}

// The observer from the settings: none until the location is set
static void observer(void)
{
    settings.location_lat = 0x7F000000UL;
    CHECK(!satellite_set_observer_from_settings(), "location never set: observer taken");
    settings.location_lat = location_fixed(OTTAWA_LAT);
    settings_ok = false;
    CHECK(!satellite_set_observer_from_settings(), "settings not valid: observer taken");
    settings_ok = true;
    observer_at(OTTAWA_LAT, OTTAWA_LON);
}

// Positions and Doppler against the reference, over a day from the epoch: at a 7 minute step and through each pass
static void look_reference(void)
{
    const tle_t *tles[2] = {&ISS_EXAMPLE, &EQUATORIAL};
    orbit_t o = orbit_from(&ISS_EXAMPLE);
    uint32_t t0 = epoch_utc(&ISS_EXAMPLE);
    ref_pass_t ref[16];
    int n;

    load(tles, 2);
    obs_lat = OTTAWA_LAT;
    obs_lon = OTTAWA_LON;
    observer_at(obs_lat, obs_lon);
    for (uint32_t t = t0; t < t0 + 86400; t += 421) {
        compare_look("ISS", &o, t, 1.0, 2.0);
    }
    n = reference_passes(&o, t0, 24, ref, 16);
    CHECK(n >= 4, "reference: only %d passes in a day", n);
    for (int p = 0; p < n; p++) {
        double tca = ref[p].aos;
        double best = -90;
        satellite_look_t before;
        satellite_look_t after;

        for (double t = ref[p].aos; t <= ref[p].los; t += 15) {
            compare_look("ISS pass", &o, (uint32_t)t, 1.0, 2.0);
        }
        for (double t = ref[p].aos; t <= ref[p].los; t += 1) {
            double el = reference(&o, t).el;

            if (el > best) {
                best = el;
                tca = t;
            }
        }
        // Approaching: received higher and sent lower; moving away: the other way round
        satellite_look(0, (uint32_t)(tca - 120), &before);
        satellite_look(0, (uint32_t)(tca + 120), &after);
        CHECK(before.rx_hz[0] > 145800000 && before.tx_hz[0] < 145990000 && after.rx_hz[0] < 145800000 &&
                  after.tx_hz[0] > 145990000,
              "pass %d: Doppler before %u / %u, after %u / %u", p, (unsigned)before.rx_hz[0],
              (unsigned)before.tx_hz[0], (unsigned)after.rx_hz[0], (unsigned)after.tx_hz[0]);
        CHECK(abs((int)before.rx_hz[0] - 145800000) < 3700 && abs((int)after.rx_hz[0] - 145800000) < 3700,
              "pass %d: Doppler beyond 3.7 kHz at 145.8 MHz", p);
    }

    // A frequency of 0 (none) stays 0
    satellite_look_t look;

    block[48] = block[49] = block[50] = block[51] = 0;
    satellite_load();
    satellite_look(0, t0, &look);
    CHECK(look.rx_hz[SATELLITE_FREQ_VOICE] == 0 && look.tx_hz[SATELLITE_FREQ_OTHER] == 0, "no frequency: %u %u",
          (unsigned)look.rx_hz[0], (unsigned)look.tx_hz[2]);
}

// Passes against the reference, from the epoch and 20 hours later
static void passes_reference(void)
{
    const tle_t *tles[1] = {&ISS_EXAMPLE};
    orbit_t o = orbit_from(&ISS_EXAMPLE);
    uint32_t t0 = epoch_utc(&ISS_EXAMPLE);

    load(tles, 1);
    obs_lat = OTTAWA_LAT;
    obs_lon = OTTAWA_LON;
    observer_at(obs_lat, obs_lon);
    predict_all(t0, 100, 1000);
    CHECK(satellite_predicted_count() == 1, "predicted count %d", satellite_predicted_count());
    compare_passes("ISS from the epoch", &o, t0);

    // Another place: south and east
    obs_lat = -33.8688;
    obs_lon = 151.2093;
    observer_at(obs_lat, obs_lon);
    predict_all(t0 + 20 * 3600, 37, 1000);
    compare_passes("ISS from Sydney", &o, t0 + 20 * 3600);
}

// Across the new year and midnights: positions without a jump, as the reference
static void boundaries(void)
{
    const tle_t *tles[1] = {&ISS_NEW_YEAR};
    orbit_t o = orbit_from(&ISS_NEW_YEAR);
    static const uint32_t edges[] = {1767225600UL, 1767312000UL, 1767398400UL}; // 2026-01-01, 02, 03 00:00 UTC

    load(tles, 1);
    obs_lat = 52.0;
    obs_lon = 4.5;
    observer_at(obs_lat, obs_lon);
    for (size_t e = 0; e < sizeof(edges) / sizeof(edges[0]); e++) {
        for (uint32_t t = edges[e] - 3; t <= edges[e] + 3; t++) {
            compare_look("new year", &o, t, 1.0, 2.0);
        }
        // the satellite moves at most 0.07 degrees a second seen from the centre: 1 degree of elevation from here
        for (uint32_t t = edges[e] - 60; t <= edges[e] + 60; t++) {
            satellite_look_t a;
            satellite_look_t b;

            satellite_look(0, t, &a);
            satellite_look(0, t + 1, &b);
            CHECK(abs(a.elevation - b.elevation) <= 2, "at %u: elevation %d then %d", (unsigned)t, a.elevation,
                  b.elevation);
        }
    }
    compare_through_passes("new year pass", &o, epoch_utc(&ISS_NEW_YEAR), 24);
    predict_all(epoch_utc(&ISS_NEW_YEAR), 50, 2000);
    compare_passes("over the new year", &o, epoch_utc(&ISS_NEW_YEAR));

    // A leap year's last day
    const tle_t *leap[1] = {&SO50_LEAP};
    orbit_t so = orbit_from(&SO50_LEAP);
    uint32_t t0 = epoch_utc(&SO50_LEAP);

    CHECK(t0 == 1735624800UL, "leap epoch %u, expected 2024-12-31 06:00 UTC", (unsigned)t0);
    load(leap, 1);
    for (uint32_t t = t0; t < t0 + 2 * 86400; t += 613) {
        compare_look("SO-50 leap day", &so, t, 1.0, 2.0);
    }
    compare_through_passes("SO-50 leap day pass", &so, t0, 24);
    predict_all(t0 + 3600, 50, 2000);
    compare_passes("SO-50 over the leap day", &so, t0 + 3600);
}

// The passes are kept from one start to the next (#104): dropped once over and predicted further; predicted again
// after the clock went back, another place, or other keps
static void kept(void)
{
    const tle_t *tles[1] = {&ISS_NEW_YEAR};
    orbit_t o = orbit_from(&ISS_NEW_YEAR);
    uint32_t t0 = epoch_utc(&ISS_NEW_YEAR) + 3600;
    satellite_pass_t first[SATELLITE_PASSES];
    uint32_t later;

    load(tles, 1);
    obs_lat = 52.0;
    obs_lon = 4.5;
    observer_at(obs_lat, obs_lon);
    predict_all(t0, 50, 2000);
    memcpy(first, satellite_pass(0, 0), sizeof(first));

    // Back to the screen 10 min later: the same passes at once
    satellite_predict_start(t0 + 600);
    CHECK(satellite_predict_step(t0 + 600, 1), "a second start: not done at once");
    CHECK(memcmp(first, satellite_pass(0, 0), sizeof(first)) == 0, "a second start: passes changed");

    // After the first pass: it is dropped, the others move up and one more is predicted
    later = first[0].los + 60;
    satellite_predict_start(later);
    for (int i = 0; (i < 2000) && !satellite_predict_step(later, 5); i++) {
    }
    CHECK(satellite_pass_count(0) == SATELLITE_PASSES, "after a pass: %d passes", satellite_pass_count(0));
    CHECK(satellite_pass(0, 0)->aos == first[1].aos && satellite_pass(0, 2)->aos == first[3].aos,
          "after a pass: the passes did not move up");
    CHECK(satellite_pass(0, 3)->aos > first[3].los, "after a pass: no new last pass");
    compare_passes("after a pass", &o, later);

    // The same keps and place again: still kept
    CHECK(satellite_load() == 1, "reload");
    CHECK(satellite_set_observer_from_settings(), "observer again");
    satellite_predict_start(later + 60);
    CHECK(satellite_predict_step(later + 60, 1) && satellite_pass(0, 0)->aos == first[1].aos,
          "same keps and place: predicted again");

    // The clock set back before the last start: predicted again from then
    satellite_predict_start(t0 - 60);
    CHECK(satellite_pass_count(0) == 0 && satellite_predicted_count() == 0, "clock back: passes kept");
    predict_all(t0 - 60, 50, 2000);
    compare_passes("clock back", &o, t0 - 60);

    // Another place
    obs_lat = 40.0;
    observer_at(obs_lat, obs_lon);
    satellite_predict_start(t0 + 60);
    CHECK(satellite_pass_count(0) == 0, "another place: passes kept");
    predict_all(t0 + 60, 50, 2000);
    compare_passes("another place", &o, t0 + 60);

    // Other keps (a later epoch)
    tle_t newer = ISS_NEW_YEAR;
    char line1[80];

    strcpy(line1, newer.line1);
    memcpy(line1 + 20, "366.10000000", 12);
    newer.line1 = line1;
    put_record(0, &newer, 145800000, 145990000, 670, 145825000, 145825000);
    CHECK(satellite_load() == 1, "reload other keps");
    satellite_predict_start(t0 + 120);
    CHECK(satellite_pass_count(0) == 0, "other keps: passes kept");
}

// Satellites never up here, one up now, several predicted a step at a time
static void search_edges(void)
{
    const tle_t *tles[3] = {&EQUATORIAL, &ISS_EXAMPLE, &SO50_LEAP};
    orbit_t iss = orbit_from(&ISS_EXAMPLE);
    uint32_t t0 = epoch_utc(&ISS_EXAMPLE);
    ref_pass_t ref[16];
    int steps;
    int progress = 0;

    load(tles, 3);
    obs_lat = 70.0;
    obs_lon = 20.0;
    observer_at(obs_lat, obs_lon);

    // ISS visible now: the first pass is the one in progress
    int n = reference_passes(&iss, t0, 24, ref, 16);
    uint32_t now = (uint32_t)((ref[0].aos + ref[0].los) / 2);

    CHECK(n > 0, "reference: no ISS pass at 70 N");
    satellite_predict_start(now);
    steps = 0;
    while (!satellite_predict_step(now, 1) && (steps < 100000)) {
        int done = satellite_predicted_count();

        CHECK(done >= progress && done <= 3, "progress %d after %d", done, progress);
        progress = done;
        steps++;
    }
    CHECK(satellite_predicted_count() == 3, "predicted %d of 3", satellite_predicted_count());
    CHECK(satellite_pass_count(0) == 0, "equatorial satellite at 70 N: %d passes", satellite_pass_count(0));
    CHECK(satellite_pass_count(1) >= 1 && satellite_pass(1, 0)->aos <= now && satellite_pass(1, 0)->los > now,
          "ISS up now: first pass %u - %u, now %u", (unsigned)satellite_pass(1, 0)->aos,
          (unsigned)satellite_pass(1, 0)->los, (unsigned)now);
    CHECK(fabs(satellite_pass(1, 0)->aos - ref[0].aos) <= 20, "ISS up now: AOS %u, reference %.0f",
          (unsigned)satellite_pass(1, 0)->aos, ref[0].aos);
    CHECK(satellite_pass_count(2) >= 1, "SO-50 at 70 N: no pass");
    CHECK(satellite_max_elevation(1, 0) >= 0, "max elevation");
    CHECK(steps < 20000, "%d steps of 1 position", steps);
}

static const struct {
    const char *name;
    void (*run)(void);
} scenarios[] = {
    {"reference_sanity", reference_sanity}, {"load_records", load_records},         {"observer", observer},
    {"look_reference", look_reference},     {"passes_reference", passes_reference}, {"boundaries", boundaries},
    {"kept", kept},                         {"search_edges", search_edges},
};

int main(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            memset(&settings, 0, sizeof(settings));
            settings.location_lat = 0x7F000000UL;
            reference_sanity();
            scenarios[i].run();
            if (failures) {
                printf("%s: %d checks failed\n", argv[1], failures);
                return 1;
            }
            printf("%s: passed\n", argv[1]);
            return 0;
        }
    }
    printf("unknown scenario %s\n", argv[1]);
    return 2;
}
