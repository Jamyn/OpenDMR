// The FM radio screen's fakes (fm_fakes.c)
#ifndef FM_FAKES_H
#define FM_FAKES_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool present; // fm_broadcast_start() finds the chip
    bool on;
    bool paused;
    bool muted;
    bool seeking;
    bool seek_up;
    uint16_t frequency;
    uint8_t rssi;
    bool station;
    bool stereo;
    bool rds_changed; // the next fm_broadcast_poll_rds()
    char name[9];
    char text[65];
    int starts;
    int stops;
    int tunes;
} fake_fm_t;

extern fake_fm_t fake_fm;
extern bool fake_channel_busy;
extern bool fake_channel_quiet;
void fake_fm_reset(void);

#endif
