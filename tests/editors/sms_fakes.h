// The text messages' fakes (sms_fakes.c): the boxes, the sends, the channel the radio is on
#ifndef SMS_FAKES_H
#define SMS_FAKES_H

#include <stdbool.h>
#include <stdint.h>

#include "codeplug.h"
#include "sms.h"

typedef struct {
    uint32_t dst;
    bool group;
    char m17_dst[24];
    char text[SMS_TEXT_MAX + 1];
    uint8_t mode; // the channel's mode when it was sent
    bool accepted; // taken by the store (sms.c would send it)
} fake_sms_sent_t;

extern fake_sms_sent_t fake_sms_sent[8];
extern int fake_sms_sends;
extern int fake_sms_deletes;
extern bool fake_radio_has_channel;
extern codeplug_channel_t fake_radio_channel;
extern uint32_t fake_tx_target_id;
extern uint8_t fake_tx_target_timeslot;

void fake_sms_reset(void);
void fake_sms_add(int box, const sms_t *m); // the newest from now on (index 0)
void fake_sms_preset(const char *text);
const sms_t *fake_sms_box(int box, int index);
void fake_radio_on(uint8_t mode); // a channel of that mode (CODEPLUG_MODE_xxx)
void fake_sms_finish(uint8_t status); // the one going: sent, delivered or failed (sms.c finish())
void fake_sms_busy(void);             // one going: the next refused

#endif
