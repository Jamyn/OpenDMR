// The text messages' store and sending (sms.h) under the real messages' screens (sms_screen.c): the boxes in RAM, the
// newest first as sms.c keeps them, what each sms_send() asked recorded, the channel the radio is on chosen by the test.
#include <stdio.h>
#include <string.h>

#include "harness.h"
#include "sms_fakes.h"

#include "dmr_ids.h"
#include "dmr_sms.h"
#include "radio.h"
#include "sms.h"
#include "tx_target.h"

static sms_t boxes[2][SMS_BOX];
static int counts[2];
static char presets[SMS_PRESETS][SMS_PRESET_SIZE];
static int preset_count;
static uint8_t dmr_format;
static uint32_t seq;
static bool going; // a message sent, not finished (sms.c out.active)

fake_sms_sent_t fake_sms_sent[8];
int fake_sms_sends;
int fake_sms_deletes;
bool fake_radio_has_channel = true;
codeplug_channel_t fake_radio_channel;
uint32_t fake_tx_target_id;
uint8_t fake_tx_target_timeslot;

void fake_sms_reset(void)
{
    memset(boxes, 0, sizeof(boxes));
    memset(counts, 0, sizeof(counts));
    memset(presets, 0, sizeof(presets));
    memset(fake_sms_sent, 0, sizeof(fake_sms_sent));
    preset_count = 0;
    dmr_format = 0;
    seq = 0;
    fake_sms_sends = 0;
    going = false;
    fake_sms_deletes = 0;
    fake_radio_has_channel = true;
    memset(&fake_radio_channel, 0, sizeof(fake_radio_channel));
    fake_tx_target_id = 0;
}

void fake_sms_add(int box, const sms_t *m)
{
    if (counts[box] == SMS_BOX) {
        counts[box]--;
    }
    memmove(&boxes[box][1], &boxes[box][0], (size_t)counts[box] * sizeof(sms_t));
    boxes[box][0] = *m;
    boxes[box][0].used = SMS_USED;
    boxes[box][0].seq = ++seq;
    counts[box]++;
}

void fake_sms_preset(const char *text)
{
    snprintf(presets[preset_count++], SMS_PRESET_SIZE, "%s", text);
}

const sms_t *fake_sms_box(int box, int index)
{
    return ((index >= 0) && (index < counts[box])) ? &boxes[box][index] : NULL;
}

void fake_radio_on(uint8_t mode)
{
    fake_radio_has_channel = true;
    memset(&fake_radio_channel, 0, sizeof(fake_radio_channel));
    fake_radio_channel.mode = mode;
}

/* ---- sms.h ---- */

int sms_count(int box) { return counts[box]; }

bool sms_get(int box, int index, sms_t *out)
{
    const sms_t *m = fake_sms_box(box, index);

    if (!m) {
        return false;
    }
    *out = *m;
    return true;
}

bool sms_delete(int box, int index)
{
    if ((index < 0) || (index >= counts[box])) {
        return false;
    }
    memmove(&boxes[box][index], &boxes[box][index + 1], (size_t)(counts[box] - index - 1) * sizeof(sms_t));
    counts[box]--;
    fake_sms_deletes++;
    return true;
}

void sms_mark_read(int index)
{
    if ((index >= 0) && (index < counts[SMS_INBOX])) {
        boxes[SMS_INBOX][index].unread = 0;
    }
}

int sms_unread(void)
{
    int n = 0;

    for (int i = 0; i < counts[SMS_INBOX]; i++) {
        n += (boxes[SMS_INBOX][i].unread == SMS_UNREAD);
    }
    return n;
}

// sms.c sms_send(): refused while the last one is still going, empty, past 140 characters, off a DMR / M17 channel,
// or (DMR) to ID 0 or past 24 bits; else stored at the top of the outbox as Sending, going until fake_sms_finish()
bool sms_send(uint32_t dst, bool group, const char *m17_dst, const char *text)
{
    const char *to = m17_dst ? m17_dst : "";
    fake_sms_sent_t *s = (fake_sms_sends < 8) ? &fake_sms_sent[fake_sms_sends] : NULL;

    if (s) {
        s->dst = dst;
        s->group = group;
        snprintf(s->m17_dst, sizeof(s->m17_dst), "%s", to);
        snprintf(s->text, sizeof(s->text), "%s", text);
        s->mode = fake_radio_channel.mode;
        s->accepted = false;
    }
    fake_sms_sends++;
    int units = dmr_sms_units(text);
    if (going || (units == 0) || (units > SMS_CHARS) || !fake_radio_has_channel) {
        return false;
    }
    sms_t m = {.status = SMS_SENDING};
    snprintf(m.text, sizeof(m.text), "%s", text);
    if (fake_radio_channel.mode == CODEPLUG_MODE_DMR) {
        if ((dst == 0) || (dst > 0xFFFFFF)) {
            return false;
        }
        m.mode = SMS_MODE_DMR;
        m.src = 1234;
        m.dst = dst;
        m.group = group;
    } else if (fake_radio_channel.mode == CODEPLUG_MODE_M17) {
        m.mode = SMS_MODE_M17;
        m.group = (to[0] == 0);
        snprintf(m.peer, sizeof(m.peer), "%s", to);
    } else {
        return false;
    }
    fake_sms_add(SMS_OUTBOX, &m);
    boxes[SMS_OUTBOX][0].unread = 0;
    going = true;
    if (s) {
        s->accepted = true;
    }
    return true;
}

void fake_sms_finish(uint8_t status)
{
    if (going && (counts[SMS_OUTBOX] > 0)) {
        boxes[SMS_OUTBOX][0].status = status;
    }
    going = false;
}

void fake_sms_busy(void)
{
    going = true;
}

uint8_t sms_dmr_format(void) { return dmr_format; }
void sms_set_dmr_format(uint8_t format) { dmr_format = format; }
int sms_presets(void) { return preset_count; }

bool sms_preset(int index, char *out, int size)
{
    if ((index < 0) || (index >= preset_count)) {
        return false;
    }
    snprintf(out, (size_t)size, "%s", presets[index]);
    return true;
}

/* ---- the radio and the DMR side the screens ask ---- */

bool radio_get_channel(codeplug_channel_t *out)
{
    if (fake_radio_has_channel) {
        *out = fake_radio_channel;
    }
    return fake_radio_has_channel;
}

void tx_target_get(const codeplug_channel_t *channel, tx_target_t *out)
{
    (void)channel;
    memset(out, 0, sizeof(*out));
    out->id = fake_tx_target_id;
    out->timeslot = fake_tx_target_timeslot;
}

// dmr_ids.c: a name for a few IDs, "" for the rest
void dmr_ids_caller_text(uint32_t id, char *out, size_t size)
{
    snprintf(out, size, "%s", (id == 3021234) ? "VA3XYZ Jo" : "");
}

// The DMR text's length in UTF-16 units (ETSI TS 102 361-4, the formats' UTF-16): two for a character past U+FFFF
int dmr_sms_units(const char *text)
{
    int units = 0;

    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if ((*p & 0xC0) != 0x80) {
            units += ((*p & 0xF8) == 0xF0) ? 2 : 1;
        }
    }
    return units;
}
