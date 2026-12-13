// What the settings screens (the Options lists, key settings, PIN and lock screens, the main menu, last heard) call
// beyond fakes.c: the display, the language, the FM transmit tones' sound and store, the GPS, the clock, the cable,
// our extra options block (in RAM; fakes.c has its APRS gateway), and the screens the main menu opens (each an empty
// screen here). The key map, the PINs and last heard are the firmware's own.
#include "harness.h"
#include "settings_fakes.h"
#include "datetime.h"

#include "dmr_ids.h"
#include "extra_options.h"
#include "list_screen.h"
#include "menus.h"
#include "sound.h"
#include "theme.h"

/* ---- the display ---- */

uint8_t fake_theme = THEME_ID_AUTO;
int fake_brightness_applied;
void display_apply_brightness(void) { fake_brightness_applied++; }
uint8_t display_theme_choice(void) { return fake_theme; }
void display_theme_choose(uint8_t choice) { fake_theme = choice; }
void display_theme_step(int direction)
{
    // the menu's themes 0 .. 2, then auto, as display.c steps them (the order only matters here)
    int next = (fake_theme == THEME_ID_AUTO) ? (direction > 0 ? 0 : 2) : fake_theme + direction;
    fake_theme = (next < 0 || next > 2) ? THEME_ID_AUTO : (uint8_t)next;
}

/* ---- the language: English and one more ---- */

uint8_t fake_language;
uint8_t language_count(void) { return 2; }
uint8_t language_get(void) { return fake_language; }
void language_set(uint8_t index) { fake_language = index; }
const char *language_name(uint8_t index) { return index ? "Deutsch" : "English"; }

/* ---- the FM transmit tones (sound.c): kept in RAM, the saves counted ---- */

sound_tx_tones_t sound_tx_tones = {.air_level = 3, .local_volume = 2};
int fake_tx_tones_changed;
int fake_tx_tones_saves;
int fake_tone_tries;
static const int16_t tone_melody[] = {440, 100, 0, 0};
const int16_t *sound_tx_tone(uint8_t pattern) { return pattern ? tone_melody : NULL; }
void sound_tx_tones_changed(void) { fake_tx_tones_changed++; }
void sound_tx_tones_save(void) { fake_tx_tones_saves++; }
void sound_play_volume(const int16_t *melody, uint8_t volume_divider)
{
    (void)volume_divider;
    fake_sound = melody;
    fake_tone_tries++;
}

/* ---- the GPS, the clock, the cable, APRS, the channel and VFO screens' power ---- */

int fake_gps_enables;
bool fake_gps_on;
void gps_set_enabled(bool on)
{
    fake_gps_on = on;
    fake_gps_enables++;
}
uint32_t fake_utc = 1767225600u;
uint32_t datetime_now(void) { return fake_utc; }
bool datetime_is_valid(void) { return datetime_now() >= DATETIME_VALID_MIN; } // datetime.c's
bool fake_cable_recent;
bool cable_link_used_within(uint32_t ms) { (void)ms; return fake_cable_recent; }
int fake_aprs_sends;
void aprs_send(void) { fake_aprs_sends++; }
int fake_target_forgets;
void tx_target_channel_forget(void) { fake_target_forgets++; }
int fake_vfo_power = -1;
void vfo_screen_set_power(uint8_t power) { fake_vfo_power = power; }
int fake_channel_power_forgets;
void channel_screen_forget_power(void) { fake_channel_power_forgets++; }
uint64_t flash_unique_id(void) { return 0x0123456789ABCDEFull; }

/* ---- our extra options (extra_options.c): the bits and the APRS "Send via", the saves counted ---- */

uint32_t fake_extra_bits;
uint8_t fake_aprs_via = APRS_VIA_AFSK;
int fake_extra_saves;
bool extra_option(uint32_t bit) { return (fake_extra_bits & bit) != 0; }
void extra_option_set(uint32_t bit, bool on)
{
    fake_extra_bits = on ? (fake_extra_bits | bit) : (fake_extra_bits & ~bit);
    fake_extra_saves++;
}
uint8_t extra_options_aprs_via(void) { return fake_aprs_via; }
// As extra_options.c: the block keeps degrees + 1, 0 (erased) or past the top read as the default (20)
uint8_t fake_sat_elevation = 20;
static bool sat_erased = true; // the block's byte still 0: shown as fake_sat_elevation's default
static uint8_t sat_stored(void) { return sat_erased ? 0 : (uint8_t)(fake_sat_elevation + 1); }
uint8_t extra_options_sat_elevation(void) { return fake_sat_elevation; }
void extra_options_set_sat_elevation(uint8_t degrees) // written only when the stored byte changes
{
    if ((degrees <= EXTRA_OPTIONS_SAT_ELEVATION_MAX) && ((degrees + 1) != sat_stored())) {
        fake_sat_elevation = degrees;
        sat_erased = false;
        fake_extra_saves++;
    }
}
// As extra_options.c: the P25 voice channel hang (#498) kept as its step + 1, 0 or past the last step read as step 0
uint8_t fake_p25_hang_stored;
static const uint16_t P25_HANG_MS[EXTRA_OPTIONS_P25_HANGS] = {400, 1000, 2000, 3000, 5000, 10000};
uint8_t extra_options_p25_hang(void)
{
    return ((fake_p25_hang_stored == 0) || (fake_p25_hang_stored > EXTRA_OPTIONS_P25_HANGS))
               ? 0
               : (uint8_t)(fake_p25_hang_stored - 1);
}
void extra_options_set_p25_hang(uint8_t step) // written only when the stored byte changes
{
    if ((step < EXTRA_OPTIONS_P25_HANGS) && ((step + 1) != fake_p25_hang_stored)) {
        fake_p25_hang_stored = (uint8_t)(step + 1);
        fake_extra_saves++;
    }
}
uint32_t extra_options_p25_hang_ms(void) { return P25_HANG_MS[extra_options_p25_hang()]; }
volatile uint8_t ssb_tx_enabled; // ssb_tx.c: the menu's SSB TX, off at every start

// dmr_ids.c's choice of which modes' callers are looked up, as the firmware has it (the P25 one is an extra option)
bool dmr_ids_lookup_for(uint8_t mode)
{
    return (mode == CODEPLUG_MODE_DMR) || ((mode == CODEPLUG_MODE_P25) && !extra_option(EXTRA_OPTION_NO_P25_ID_LOOKUP));
}
void extra_options_set_aprs_via(uint8_t via)
{
    fake_aprs_via = via;
    fake_extra_saves++;
}
void extra_options_get_block(extra_options_block_t *copy)
{
    memset(copy, 0, sizeof(*copy));
    copy->bits = fake_extra_bits;
    copy->aprs_via = fake_aprs_via;
    copy->sat_elevation = sat_stored();
    copy->p25_hang = fake_p25_hang_stored;
}
void extra_options_set_block(const extra_options_block_t *copy)
{
    if ((copy->bits != fake_extra_bits) || (copy->aprs_via != fake_aprs_via) ||
        (copy->sat_elevation != sat_stored()) || (copy->p25_hang != fake_p25_hang_stored)) {
        fake_p25_hang_stored = copy->p25_hang;
        fake_extra_bits = copy->bits;
        fake_aprs_via = copy->aprs_via;
        sat_erased = (copy->sat_elevation == 0) || (copy->sat_elevation > EXTRA_OPTIONS_SAT_ELEVATION_MAX + 1);
        fake_sat_elevation = sat_erased ? 20 : (uint8_t)(copy->sat_elevation - 1);
        fake_extra_saves++;
    }
}

/* ---- what the main menu opens: empty screens and lists ---- */

static bool none_handle(const ui_event_t *ev) { (void)ev; return false; }
static void none_draw(void) {}
#define EMPTY_SCREEN(name) const ui_screen_t name = {.handle = none_handle, .draw = none_draw}
EMPTY_SCREEN(calibration_screen);
EMPTY_SCREEN(freq_cal_screen); // the frequency correction's screen (freq_cal_screen.c)
EMPTY_SCREEN(firmware_info_screen);
EMPTY_SCREEN(aprs_station_screen); // an APRS station's details from the last heard list (#381)
#if !defined(FM_RADIO_ONLY) // its program has the real one
EMPTY_SCREEN(fm_radio_screen);
#endif
#if !defined(GPS_SCREEN_ONLY) // its program has the real one
EMPTY_SCREEN(gps_screen);
#endif
#if !defined(RADIO_INFO_ONLY) // its program has the real one
EMPTY_SCREEN(radio_info_screen);
#endif
#if !defined(SCREENS_ONLY) // its program has the real one
EMPTY_SCREEN(rssi_screen);
#endif
#if !defined(SATELLITE_SCREEN_ONLY) // its program has the real one
EMPTY_SCREEN(satellite_screen);
#endif

static int no_names(void) { return 0; }
const ui_pick_list_t lockouts_list = {.count = no_names};
#if !defined(SCREENS_ONLY) // its program has the real one (zone_list.c)
const ui_pick_list_t zone_list = {.count = no_names};
#endif
