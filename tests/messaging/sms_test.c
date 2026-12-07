// src/services/sms.c: the boxes in the flash, sending and receiving, the presets. The radio, the UI and the DMR
// engine are fakes below; dmr_sms.c / dmr_data.c are the real ones. argv[1]: the scenario.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "flash.h"
#include "datetime.h"
#include "codeplug.h"
#include "radio.h"
#include "dmr_compat.h"
#include "dmr.h"
#include "dmr_sms.h"
#include "dmr_l2.h"
#include "extra_options.h"
#include "m17_radio.h"
#include "sms.h"
#include "ui.h"
#include "sound.h"
#include "dmr_ids.h"
#include "flash_window.h"
#include "scenario.h"

#define CHECK(c)                                                                                                    \
    do {                                                                                                            \
        if (!(c)) {                                                                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                     \
            exit(1);                                                                                                \
        }                                                                                                           \
    } while (0)

extern volatile uint32_t sms_stats[6];

/* ---- fakes ---- */

uint32_t trxDMRID = 2345678;
static int channel_mode = CODEPLUG_MODE_DMR;
static bool channel_present = true;
static uint8_t sms_format = DMR_SMS_MOTOROLA;
static uint32_t clock_s = 1700000000;
static uint32_t now_ms = 1000000;
static bool tg_filter_result = true;
static bool dmr_send_ok = true, dmr_is_busy, dmr_has_failed;
static int dmr_sends;
static dmr_data_tx_t last_tx;
static bool m17_send_ok = true, m17_is_busy, m17_has_failed;
static char m17_to[32], m17_text[600];
static int m17_sends;
static int lock_depth, lock_max;
static char notice_who[64];
static int notices, notice_kind, posts, sounds;
static text_id_t notice_line2;

BaseType_t xQueueSemaphoreTake(QueueHandle_t q, TickType_t t) { (void)q; (void)t; lock_depth++; if (lock_depth > lock_max) lock_max = lock_depth; return pdTRUE; }
BaseType_t xQueueGenericSend(QueueHandle_t q, const void *i, TickType_t t, BaseType_t p) { (void)q; (void)i; (void)t; (void)p; lock_depth--; return pdTRUE; }
QueueHandle_t xQueueCreateMutexStatic(const uint8_t type, StaticQueue_t *b) { (void)type; return (QueueHandle_t)b; }
TickType_t xTaskGetTickCount(void) { return pdMS_TO_TICKS(now_ms); }

bool radio_get_channel(codeplug_channel_t *c)
{
    memset(c, 0, sizeof(*c));
    c->mode = (uint8_t)channel_mode;
    return channel_present;
}
static radio_tx_check_t tx_result = RADIO_TX_OK;
radio_tx_check_t radio_tx_check(void) { return tx_result; }
uint8_t extra_options_sms_format(void) { return sms_format; }
void extra_options_set_sms_format(uint8_t f) { sms_format = f; }
uint32_t datetime_now(void) { return clock_s; }
bool dmr_tg_filter(uint32_t a, uint32_t b) { (void)a; (void)b; return tg_filter_result; }
// The engine (hr_c7000.c): a repeater wake given up stays set; a burst armed over it is never started (busy for ever)
// until dmr_data_cancel() resets it. It refuses a burst while a voice transmission is on.
static bool wake_failed, voice_on, sent_over_failed_wake;
static int cancels;
bool dmr_repeater_failed(void) { return wake_failed; }
bool dmr_is_transmitting(void) { return voice_on; }
void dmr_data_cancel(void) { cancels++; wake_failed = false; dmr_is_busy = false; }
bool dmr_data_send(const dmr_data_tx_t *tx)
{
    if (voice_on) {
        return false;
    }
    dmr_sends++;
    last_tx = *tx;
    if (dmr_send_ok && wake_failed) {
        sent_over_failed_wake = true;
        dmr_is_busy = true;
    }
    return dmr_send_ok;
}
bool dmr_data_busy(void) { return dmr_is_busy; }
bool dmr_data_failed(void) { return dmr_has_failed; }
bool m17_radio_send_sms(const char *dst, const char *text)
{
    m17_sends++;
    snprintf(m17_to, sizeof(m17_to), "%s", dst);
    snprintf(m17_text, sizeof(m17_text), "%s", text);
    return m17_send_ok;
}
bool m17_radio_sms_busy(void) { return m17_is_busy; }
bool m17_radio_sms_failed(void) { return m17_has_failed; }
bool ui_notify(text_id_t l1, text_id_t l2, ui_notice_kind_t kind, uint32_t ms)
{
    (void)l1; (void)ms;
    notices++;
    notice_line2 = l2;
    notice_kind = kind;
    return true;
}
bool ui_notify_text(text_id_t l1, const char *l2, ui_notice_kind_t kind, uint32_t ms)
{
    (void)l1; (void)kind; (void)ms;
    notices++;
    snprintf(notice_who, sizeof(notice_who), "%s", l2);
    return true;
}
bool ui_post(const ui_event_t *ev) { (void)ev; posts++; return true; }
const int16_t SOUND_SMS[] = {0};
void sound_play(const int16_t *m) { (void)m; sounds++; }
void dmr_ids_caller_text(uint32_t id, char *text, size_t size)
{
    snprintf(text, size, "%s", (id == 3100001) ? "N1ABC Ann" : "");
}

/* ---- helpers ---- */

static void fresh(void)
{
    fw_erase();
    channel_mode = CODEPLUG_MODE_M17;
    sms_init();
}

static void reload(void) { sms_init(); }

static void advance(uint32_t ms) { now_ms += ms; }

static void m17_in(const char *text)
{
    sms_m17_text("N0CALL", "DL1XYZ", text);
    sms_tick();
}

static void get(int box, int index, sms_t *m)
{
    memset(m, 0xEE, sizeof(*m));
    CHECK(sms_get(box, index, m));
}

static void texts_are(int box, const char *const *want, int n)
{
    CHECK(sms_count(box) == n);
    for (int i = 0; i < n; i++) {
        sms_t m;
        get(box, i, &m);
        CHECK(!strcmp(m.text, want[i]));
    }
}

// the packet the receiver hands over for built bursts: the blocks' octets less pad and CRC-32, header checked
static void packet_of(const dmr_data_tx_t *tx, uint8_t *data, dmr_data_rx_t *p)
{
    uint8_t head[12];
    int h = -1, n = 0;

    for (int i = 0; i < tx->count; i++) {
        if (tx->burst[i].type == DMR_DATA_HEADER) {
            h = i;
        }
    }
    CHECK(h >= 0);
    dmr_crc_ccitt_make(tx->burst[h].payload, 0xCCCC, head);
    for (int i = h + 1; i < tx->count; i++) {
        memcpy(&data[n], tx->burst[i].payload, 12);
        n += 12;
    }
    int pad = ((head[0] & 0x0F) == DMR_DPF_DEFINED) ? head[9] / 8 : (((head[0] & 0x10) ? 16 : 0) | (head[1] & 0x0F));
    *p = (dmr_data_rx_t){.dpf = head[0] & 0x0F, .sap = head[1] >> 4, .data = data, .length = n - 4 - pad};
    memcpy(p->head, head, 12);
}

static void dmr_in(int format, uint32_t src, uint32_t dst, bool group, const char *text, uint8_t seq, bool ack)
{
    static dmr_data_tx_t tx;
    static uint8_t data[512];
    dmr_data_rx_t p;

    CHECK(dmr_sms_build(&tx, format, src, dst, group, text, seq, ack));
    packet_of(&tx, data, &p);
    p.group = group;
    p.src = src;
    p.dst = dst;
    sms_dmr_packet(1, &p);
}

static void dmr_ack_in(uint32_t from, uint32_t to, uint8_t seq)
{
    static dmr_data_tx_t tx;
    static uint8_t data[64];
    dmr_data_rx_t p;

    CHECK(dmr_sms_build_ack(&tx, from, to, seq));
    packet_of(&tx, data, &p);
    p.src = from;
    p.dst = to;
    sms_dmr_packet(1, &p);
}

static void utf8_of(char *out, const char *unit, int count)
{
    out[0] = 0;
    for (int i = 0; i < count; i++) {
        strcat(out, unit);
    }
}

/* ---- scenarios ---- */

static void empty_flash(void)
{
    fresh();
    CHECK(sms_count(SMS_INBOX) == 0 && sms_count(SMS_OUTBOX) == 0);
    CHECK(sms_unread() == 0);
    sms_t m;
    CHECK(!sms_get(SMS_INBOX, 0, &m));
    CHECK(!sms_get(SMS_INBOX, -1, &m));
    CHECK(!sms_delete(SMS_INBOX, 0));
    sms_mark_read(0); // nothing: no write
    CHECK(fw_writes == 0);
    CHECK(sms_sending_state() == SMS_SENT);
    CHECK(lock_depth == 0);
}

static void reload_keeps(void)
{
    fresh();
    m17_in("first");
    advance(1000);
    m17_in("second");
    advance(1000);
    sms_m17_text("N0CALL", "ALL", "third to all");
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 3 && sms_unread() == 3);
    sms_mark_read(1); // "second"
    CHECK(sms_unread() == 2);
    reload();
    const char *want[] = {"third to all", "second", "first"};
    texts_are(SMS_INBOX, want, 3);
    CHECK(sms_unread() == 2);
    sms_t m;
    get(SMS_INBOX, 0, &m);
    CHECK(m.used == SMS_USED && m.unread == SMS_UNREAD && m.mode == SMS_MODE_M17 && m.group);
    CHECK(!strcmp(m.peer, "N0CALL") && m.time == clock_s);
    get(SMS_INBOX, 1, &m);
    CHECK(m.unread == 0 && !m.group);
    // a message after the reload is newer than all
    advance(1000);
    m17_in("fourth");
    get(SMS_INBOX, 0, &m);
    CHECK(!strcmp(m.text, "fourth"));
    CHECK(lock_depth == 0 && lock_max == 1);
}

static void full_box(void)
{
    fresh();
    char t[32];
    for (int i = 1; i <= SMS_BOX; i++) {
        snprintf(t, sizeof(t), "msg %d", i);
        m17_in(t);
    }
    CHECK(sms_count(SMS_INBOX) == SMS_BOX);
    sms_t m;
    get(SMS_INBOX, SMS_BOX - 1, &m);
    CHECK(!strcmp(m.text, "msg 1"));
    // the 33rd goes over the oldest only
    m17_in("msg 33");
    m17_in("msg 34");
    CHECK(sms_count(SMS_INBOX) == SMS_BOX);
    get(SMS_INBOX, 0, &m);
    CHECK(!strcmp(m.text, "msg 34"));
    get(SMS_INBOX, SMS_BOX - 1, &m);
    CHECK(!strcmp(m.text, "msg 3"));
    for (int i = 0; i < SMS_BOX; i++) {
        get(SMS_INBOX, i, &m);
        snprintf(t, sizeof(t), "msg %d", 34 - i);
        CHECK(!strcmp(m.text, t));
    }
    reload();
    CHECK(sms_count(SMS_INBOX) == SMS_BOX);
    for (int i = 0; i < SMS_BOX; i++) {
        get(SMS_INBOX, i, &m);
        snprintf(t, sizeof(t), "msg %d", 34 - i);
        CHECK(!strcmp(m.text, t));
    }
    CHECK(sms_unread() == SMS_BOX);
}

static void delete_middle(void)
{
    fresh();
    m17_in("a");
    m17_in("b");
    m17_in("c");
    m17_in("d");
    // newest first: d c b a
    CHECK(!sms_delete(SMS_INBOX, 4));
    CHECK(!sms_delete(SMS_INBOX, -1));
    CHECK(sms_delete(SMS_INBOX, 1)); // c
    const char *w1[] = {"d", "b", "a"};
    texts_are(SMS_INBOX, w1, 3);
    CHECK(sms_unread() == 3);
    CHECK(fw_at(SMS_INBOX_AT + 2 * SMS_RECORD)[0] == 0); // the deleted record's slot (c was the third message)
    reload();
    texts_are(SMS_INBOX, w1, 3);
    // the freed record is used again, the neighbours kept
    m17_in("e");
    const char *w2[] = {"e", "d", "b", "a"};
    texts_are(SMS_INBOX, w2, 4);
    CHECK(sms_delete(SMS_INBOX, 0)); // the newest
    CHECK(sms_delete(SMS_INBOX, 2)); // a, now the last
    const char *w3[] = {"d", "b"};
    texts_are(SMS_INBOX, w3, 2);
    reload();
    texts_are(SMS_INBOX, w3, 2);
    // the outbox is a box of its own
    CHECK(sms_count(SMS_OUTBOX) == 0);
}

static void read_marks(void)
{
    fresh();
    m17_in("a");
    m17_in("b");
    CHECK(sms_unread() == 2);
    sms_mark_read(0);
    CHECK(sms_unread() == 1);
    int w = fw_writes;
    sms_mark_read(0); // already read: no write
    sms_mark_read(7); // none
    CHECK(fw_writes == w && sms_unread() == 1);
    reload();
    CHECK(sms_unread() == 1);
    sms_t m;
    get(SMS_INBOX, 0, &m);
    CHECK(m.unread == 0 && !strcmp(m.text, "b"));
    get(SMS_INBOX, 1, &m);
    CHECK(m.unread == SMS_UNREAD && !strcmp(m.text, "a"));
    // deleting an unread message takes it from the count
    CHECK(sms_delete(SMS_INBOX, 1));
    CHECK(sms_unread() == 0);
}

static void utf8_limits(void)
{
    fresh();
    static char text[1200];
    // 140 characters of 3 octets (one UTF-16 unit each): the most a message is, 420 octets, kept whole
    utf8_of(text, "\xE2\x82\xAC", 140);
    CHECK(sms_send(0, false, "", text));
    sms_t m;
    get(SMS_OUTBOX, 0, &m);
    CHECK(!strcmp(m.text, text) && strlen(m.text) == 420);
    CHECK(!strcmp(m17_text, text));
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENT);
    // 141 characters: refused, nothing stored
    utf8_of(text, "\xE2\x82\xAC", 141);
    CHECK(!sms_send(0, false, "", text));
    CHECK(sms_count(SMS_OUTBOX) == 1);
    // astral characters count 2 units: 70 of them are 140
    utf8_of(text, "\xF0\x9F\x98\x80", 70);
    CHECK(sms_send(0, false, "", text));
    get(SMS_OUTBOX, 0, &m);
    CHECK(!strcmp(m.text, text) && strlen(m.text) == 280);
    sms_tick();
    utf8_of(text, "\xF0\x9F\x98\x80", 71);
    CHECK(!sms_send(0, false, "", text));
    // 140 ASCII characters, and one more
    utf8_of(text, "x", 140);
    CHECK(sms_send(0, false, "", text));
    sms_tick();
    utf8_of(text, "x", 141);
    CHECK(!sms_send(0, false, "", text));
    // a received text longer than a record keeps SMS_TEXT_MAX octets, terminated
    utf8_of(text, "y", 540);
    m17_in(text);
    get(SMS_INBOX, 0, &m);
    CHECK(strlen(m.text) == SMS_TEXT_MAX && !strncmp(m.text, text, SMS_TEXT_MAX));
    // the text of a record read back is terminated even when the flash has none
    memset(fw_at(SMS_INBOX_AT) + 48, 'z', SMS_TEXT_MAX + 1);
    memset(fw_at(SMS_INBOX_AT) + 32, 'p', 24);
    reload();
    sms_t k;
    for (int i = 0; i < sms_count(SMS_INBOX); i++) {
        get(SMS_INBOX, i, &k);
        CHECK(strlen(k.text) <= SMS_TEXT_MAX && strlen(k.peer) <= 23);
    }
}

static void send_refused(void)
{
    fresh();
    CHECK(!sms_send(0, false, "", ""));
    channel_present = false;
    CHECK(!sms_send(0, false, "", "hi"));
    channel_present = true;
    channel_mode = CODEPLUG_MODE_FM;
    CHECK(!sms_send(5, false, "", "hi"));
    CHECK(m17_sends == 0 && dmr_sends == 0 && sms_count(SMS_OUTBOX) == 0);
    channel_mode = CODEPLUG_MODE_M17;
    m17_send_ok = false;
    CHECK(!sms_send(0, false, "N0CALL", "hi"));
    CHECK(sms_count(SMS_OUTBOX) == 0);
    m17_send_ok = true;
    CHECK(sms_sending_state() == SMS_SENT);
    // DMR: bad destination, a transmitter that refuses
    channel_mode = CODEPLUG_MODE_DMR;
    CHECK(!sms_send(0, false, "", "hi"));
    CHECK(!sms_send(0x1000000, false, "", "hi"));
    dmr_send_ok = false;
    CHECK(!sms_send(1234, false, "", "hi"));
    dmr_send_ok = true;
    CHECK(sms_count(SMS_OUTBOX) == 0);
    // a message refused does not use a sequence number
    CHECK(sms_send(1234, false, "", "hi"));
    sms_t m;
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.tms_seq == 0);
}

static void send_m17(void)
{
    fresh();
    CHECK(sms_send(0, false, "N0CALL", "hello"));
    CHECK(!strcmp(m17_to, "N0CALL") && !strcmp(m17_text, "hello") && m17_sends == 1);
    CHECK(sms_sending_state() == SMS_SENDING);
    CHECK(!sms_send(0, false, "N0CALL", "again")); // the last still going
    CHECK(m17_sends == 1);
    sms_t m;
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.mode == SMS_MODE_M17 && !m.group && m.status == SMS_SENDING && !strcmp(m.peer, "N0CALL") &&
          m.unread == 0 && m.time == clock_s);
    m17_is_busy = true;
    sms_tick(); // still on the air
    CHECK(sms_sending_state() == SMS_SENDING);
    m17_is_busy = false;
    int posted = posts;
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENT && posts == posted + 1 && notice_kind == UI_NOTICE_OK);
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.status == SMS_SENT);
    // to all: no callsign; a long callsign is cut
    CHECK(sms_send(0, false, NULL, "to all"));
    sms_tick();
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.group && m.peer[0] == 0);
    CHECK(sms_send(0, false, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "long"));
    m17_has_failed = true;
    sms_tick();
    CHECK(sms_sending_state() == SMS_FAILED && notice_kind == UI_NOTICE_ERROR);
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.status == SMS_FAILED && strlen(m.peer) == 23);
    get(SMS_OUTBOX, 1, &m);
    CHECK(m.status == SMS_SENT && m.group);
    get(SMS_OUTBOX, 2, &m);
    CHECK(m.status == SMS_SENT && !strcmp(m.peer, "N0CALL"));
    m17_has_failed = false;
    reload();
    CHECK(sms_count(SMS_OUTBOX) == 3);
}

static void send_dmr(void)
{
    fresh();
    channel_mode = CODEPLUG_MODE_DMR;
    sms_format = DMR_SMS_HYTERA; // no acknowledgement asked
    CHECK(sms_dmr_format() == DMR_SMS_HYTERA);
    CHECK(sms_send(3100001, false, NULL, "hi there"));
    CHECK(dmr_sends == 1 && last_tx.count > 0);
    sms_t m;
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.mode == SMS_MODE_DMR && m.src == trxDMRID && m.dst == 3100001 && !m.group &&
          m.format == DMR_SMS_HYTERA && m.status == SMS_SENDING);
    dmr_is_busy = true;
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENDING);
    dmr_is_busy = false;
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENT);
    // a group message in TMS wants no acknowledgement either
    sms_set_dmr_format(DMR_SMS_MOTOROLA);
    CHECK(sms_dmr_format() == DMR_SMS_MOTOROLA);
    CHECK(sms_send(91, true, NULL, "to a group"));
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENT);
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.group && m.dst == 91 && m.tms_seq == 1 && m.status == SMS_SENT);
    // the transmission failing
    CHECK(sms_send(3100001, false, NULL, "no repeater"));
    dmr_has_failed = true;
    sms_tick();
    CHECK(sms_sending_state() == SMS_FAILED);
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.status == SMS_FAILED && m.tms_seq == 2);
    dmr_has_failed = false;
}

static void ack_delivered(void)
{
    fresh();
    channel_mode = CODEPLUG_MODE_DMR;
    sms_format = DMR_SMS_MOTOROLA;
    CHECK(sms_send(3100001, false, NULL, "ack me"));
    sms_tick(); // on the air, waiting
    CHECK(sms_sending_state() == SMS_SENDING);
    // an acknowledgement of another number, or from another radio, changes nothing
    dmr_ack_in(3100001, trxDMRID, 9);
    sms_tick();
    dmr_ack_in(3100002, trxDMRID, 0);
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENDING && sms_stats[4] == 2);
    dmr_ack_in(3100001, trxDMRID, 0);
    sms_tick();
    CHECK(sms_sending_state() == SMS_DELIVERED);
    sms_t m;
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.status == SMS_DELIVERED && m.format == DMR_SMS_MOTOROLA);
    CHECK(sms_count(SMS_INBOX) == 0);
    // no acknowledgement: sent after the wait
    CHECK(sms_send(3100001, false, NULL, "no ack"));
    sms_tick();
    advance(9000);
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENDING);
    advance(1100);
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENT);
    get(SMS_OUTBOX, 0, &m);
    CHECK(m.status == SMS_SENT && m.tms_seq == 1);
}

static void receive_dmr(void)
{
    fresh();
    tg_filter_result = true;
    dmr_in(DMR_SMS_MOTOROLA, 3100001, trxDMRID, false, "private hello", 4, false);
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 1 && sms_unread() == 1);
    sms_t m;
    get(SMS_INBOX, 0, &m);
    CHECK(m.mode == SMS_MODE_DMR && m.src == 3100001 && m.dst == trxDMRID && !m.group &&
          m.format == DMR_SMS_MOTOROLA && m.tms_seq == 4 && m.unread == SMS_UNREAD && !strcmp(m.text, "private hello"));
    CHECK(!strcmp(notice_who, "N1ABC Ann") && sounds == 1 && sms_stats[0] == 1);
    CHECK(dmr_sends == 0);
    // a sender the database does not know: its number
    dmr_in(DMR_SMS_DMR, 3100002, trxDMRID, false, "second", 0, false);
    sms_tick();
    CHECK(!strcmp(notice_who, "3100002"));
    // to another radio: not ours
    dmr_in(DMR_SMS_MOTOROLA, 3100001, trxDMRID + 1, false, "not for us", 0, false);
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 2);
    // a talk group: taken when the filters take it, not otherwise
    dmr_in(DMR_SMS_MOTOROLA, 3100001, 91, true, "group news", 0, true);
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 3);
    get(SMS_INBOX, 0, &m);
    CHECK(m.group && m.dst == 91);
    tg_filter_result = false;
    dmr_in(DMR_SMS_MOTOROLA, 3100001, 92, true, "filtered", 0, false);
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 3);
    tg_filter_result = true;
    // the Hytera format and the queue
    dmr_in(DMR_SMS_HYTERA, 3100003, trxDMRID, false, "hytera", 0, false);
    sms_tick();
    get(SMS_INBOX, 0, &m);
    CHECK(m.format == DMR_SMS_HYTERA && !strcmp(m.text, "hytera"));
    // queue of 2: the third waiting is dropped
    dmr_in(DMR_SMS_DMR, 3100003, trxDMRID, false, "q1", 0, false);
    dmr_in(DMR_SMS_DMR, 3100003, trxDMRID, false, "q2", 0, false);
    uint32_t dropped = sms_stats[1];
    dmr_in(DMR_SMS_DMR, 3100003, trxDMRID, false, "q3", 0, false);
    sms_m17_text("A", "B", "q4");
    CHECK(sms_stats[1] == dropped + 2);
    sms_tick();
    const char *want[] = {"q2", "q1", "hytera"};
    CHECK(sms_count(SMS_INBOX) == 6);
    for (int i = 0; i < 3; i++) {
        get(SMS_INBOX, i, &m);
        CHECK(!strcmp(m.text, want[i]));
    }
}

static void tms_ack_sent(void)
{
    fresh();
    channel_mode = CODEPLUG_MODE_DMR;
    dmr_in(DMR_SMS_MOTOROLA, 3100001, trxDMRID, false, "please ack", 33, true);
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 1 && dmr_sends == 0); // not at once: the sender's repeater is still keyed
    advance(900);
    sms_tick();
    CHECK(dmr_sends == 0);
    advance(200);
    dmr_is_busy = true; // our channel busy: waits
    sms_tick();
    CHECK(dmr_sends == 0);
    dmr_is_busy = false;
    sms_tick();
    CHECK(dmr_sends == 1 && sms_stats[3] == 1);
    // the ack is of seq 33
    static uint8_t data[64];
    dmr_data_rx_t p;
    dmr_sms_rx_t r;
    packet_of(&last_tx, data, &p);
    p.src = trxDMRID;
    p.dst = 3100001;
    CHECK(dmr_sms_decode(&p, &r) && r.ack && r.seq == 33);
    advance(1000);
    sms_tick();
    CHECK(dmr_sends == 1); // only once
    // a repeat of the message (our ack was lost): acknowledged again, stored once
    advance(10000);
    dmr_in(DMR_SMS_MOTOROLA, 3100001, trxDMRID, false, "please ack", 33, true);
    sms_tick();
    advance(1100);
    sms_tick();
    CHECK(dmr_sends == 2 && sms_count(SMS_INBOX) == 1 && sms_stats[2] == 1);
    // ... but not for ever: the acknowledgement is given up after the channel was busy
    dmr_is_busy = true;
    advance(1000);
    dmr_in(DMR_SMS_MOTOROLA, 3100005, trxDMRID, false, "late", 1, true);
    sms_tick();
    advance(7000);
    sms_tick();
    dmr_is_busy = false;
    sms_tick();
    CHECK(dmr_sends == 2);
    // the transmitter refusing the acknowledgement: tried again on the next tick
    dmr_send_ok = false;
    advance(100);
    dmr_in(DMR_SMS_MOTOROLA, 3100006, trxDMRID, false, "again", 2, true);
    sms_tick();
    advance(1100);
    sms_tick();
    CHECK(dmr_sends == 3 && sms_stats[3] == 2);
    dmr_send_ok = true;
    sms_tick();
    CHECK(dmr_sends == 4 && sms_stats[3] == 3);
    // a message to a group is not acknowledged
    advance(100);
    dmr_in(DMR_SMS_MOTOROLA, 3100006, 91, true, "group", 3, true);
    sms_tick();
    advance(1100);
    sms_tick();
    CHECK(dmr_sends == 4);
}

static void repeats(void)
{
    fresh();
    m17_in("same");
    CHECK(sms_count(SMS_INBOX) == 1);
    advance(60000);
    m17_in("same"); // a resend of it
    CHECK(sms_count(SMS_INBOX) == 1 && sms_stats[2] == 1);
    advance(61000);
    m17_in("same"); // a new one after 2 minutes
    CHECK(sms_count(SMS_INBOX) == 2);
    m17_in("other");
    m17_in("same");
    CHECK(sms_count(SMS_INBOX) == 4); // only the last one is compared
    // our own message heard back from a repeater: not stored
    channel_mode = CODEPLUG_MODE_DMR;
    sms_format = DMR_SMS_DMR;
    CHECK(sms_send(3100001, false, NULL, "my words"));
    sms_tick();
    advance(5000);
    dmr_in(DMR_SMS_DMR, trxDMRID, trxDMRID, false, "my words", 0, false);
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 4 && sms_stats[2] == 2);
    advance(30000);
    dmr_in(DMR_SMS_DMR, trxDMRID, trxDMRID, false, "my words", 0, false);
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 5);
}

// M17 messages carry a callsign, no DMR ID: the same text from another station within the 2 minutes is its own
// message, not a repeat; the same station's resend still is (audit C-22)
static void m17_two_stations(void)
{
    fresh();
    sms_m17_text("N0CALL", "ALL", "73");
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == 1);
    advance(10000);
    sms_m17_text("DL1XYZ", "ALL", "73");
    sms_tick();
    check("another station's same text within 2 minutes: stored", sms_count(SMS_INBOX) == 2);
    advance(10000);
    int stored = sms_count(SMS_INBOX);
    uint32_t repeats = sms_stats[2];
    sms_m17_text("DL1XYZ", "ALL", "73"); // its resend
    sms_tick();
    CHECK(sms_count(SMS_INBOX) == stored && sms_stats[2] == repeats + 1);
    sms_t m;
    get(SMS_INBOX, 0, &m);
    check("... the newest from the second station", !strcmp(m.peer, "DL1XYZ") && !strcmp(m.text, "73"));
}

static void flash_fails(void)
{
    fresh();
    m17_in("kept");
    fw_fails = true;
    sms_t m;
    CHECK(!sms_get(SMS_INBOX, 0, &m));
    CHECK(!sms_delete(SMS_INBOX, 0));
    CHECK(sms_count(SMS_INBOX) == 1);
    advance(1000);
    unsigned n = sms_stats[0];
    m17_in("lost"); // not stored: no notice, no count
    CHECK(sms_count(SMS_INBOX) == 1 && sms_stats[0] == n);
    CHECK(sms_send(0, false, "X", "out")); // sent, though not recorded
    CHECK(sms_count(SMS_OUTBOX) == 0);
    sms_tick();
    CHECK(sms_sending_state() == SMS_SENT);
    sms_mark_read(0); // not written: the flash still has it unread
    char p[16];
    CHECK(sms_presets() == 0 && !sms_preset(0, p, sizeof(p)));
    fw_fails = false;
    reload();
    CHECK(sms_count(SMS_INBOX) == 1 && sms_unread() == 1);
    // a failed mark does leave the message unread
    CHECK(lock_depth == 0);
}

static void junk_records(void)
{
    fresh();
    m17_in("good");
    // records that are not ours: a half written one, a deleted one, a wrong flag
    uint8_t rec[SMS_RECORD];
    memset(rec, 0xFF, sizeof(rec));
    rec[0] = 0x5A;
    fw_put(SMS_INBOX_AT + 5 * SMS_RECORD, rec, sizeof(rec));
    rec[0] = 0;
    fw_put(SMS_INBOX_AT + 6 * SMS_RECORD, rec, sizeof(rec));
    reload();
    CHECK(sms_count(SMS_INBOX) == 1);
    // an outbox record in the inbox area's index does not appear there
    m17_in("next");
    CHECK(sms_count(SMS_INBOX) == 2 && sms_count(SMS_OUTBOX) == 0);
    // a box number is its low bit
    CHECK(sms_count(2) == 2 && sms_count(3) == 0);
}

// A channel the PTT may not transmit on (Rx Only, out of the band): no text message or acknowledgement sent there
static void send_rx_only_dmr(void)
{
    fresh();
    tx_result = RADIO_TX_RX_ONLY;
    channel_mode = CODEPLUG_MODE_DMR;
    bool taken = sms_send(1234, false, "", "hi");
    check("DMR, a channel that may not transmit: refused, nothing sent",
          !taken && (dmr_sends == 0) && (sms_count(SMS_OUTBOX) == 0));
}

static void send_rx_only_m17(void)
{
    fresh();
    tx_result = RADIO_TX_OUT_OF_BAND;
    bool taken = sms_send(0, false, "N0CALL", "hi");
    check("M17, a channel that may not transmit: refused, nothing sent",
          !taken && (m17_sends == 0) && (sms_count(SMS_OUTBOX) == 0));
}

static void ack_rx_only(void)
{
    fresh();
    channel_mode = CODEPLUG_MODE_DMR;
    tx_result = RADIO_TX_RX_ONLY;
    dmr_in(DMR_SMS_MOTOROLA, 3100001, trxDMRID, false, "please ack", 33, true);
    sms_tick();
    advance(1100);
    sms_tick();
    check("acknowledgement: not sent on a channel that may not transmit", dmr_sends == 0);
    advance(6000);
    sms_tick();
    tx_result = RADIO_TX_OK; // then a channel that may transmit
    sms_tick();
    check("acknowledgement: given up when its time is up", dmr_sends == 0);
    check("... the message itself kept", sms_count(SMS_INBOX) == 1);
}

// A failed repeater wake (the last message's, the repeater off) left set in the engine: the next message or
// acknowledgement resets it first, as the APRS report does (aprs.c dmr_report_start()), else it never ends
static void send_after_failed_wake(void)
{
    fresh();
    channel_mode = CODEPLUG_MODE_DMR;
    sms_format = DMR_SMS_HYTERA; // no acknowledgement asked
    CHECK(sms_send(3100001, false, NULL, "first"));
    wake_failed = true; // no repeater: the engine ends the burst failed, its failed wake left set
    dmr_has_failed = true;
    sms_tick();
    CHECK(sms_sending_state() == SMS_FAILED);
    dmr_has_failed = false;
    CHECK(sms_send(3100001, false, NULL, "again"));
    check("a message after a failed repeater wake: the wake reset before the send", !sent_over_failed_wake);
    advance(60000);
    sms_tick();
    check("... the message ends, not sending for ever", sms_sending_state() == SMS_SENT);
}

static void ack_after_failed_wake(void)
{
    fresh();
    channel_mode = CODEPLUG_MODE_DMR;
    wake_failed = true;
    dmr_in(DMR_SMS_MOTOROLA, 3100001, trxDMRID, false, "please ack", 33, true);
    sms_tick();
    advance(1100);
    sms_tick();
    CHECK(dmr_sends == 1 && sms_stats[3] == 1);
    check("an acknowledgement after a failed repeater wake: the wake reset before the send", !sent_over_failed_wake);
    check("... the channel free again", !dmr_data_busy());
}

// A voice transmission on: its failed wake is the TX screen's to end (it ends the transmission), not reset under it
static void failed_wake_during_voice(void)
{
    fresh();
    channel_mode = CODEPLUG_MODE_DMR;
    sms_format = DMR_SMS_HYTERA;
    wake_failed = true;
    voice_on = true;
    bool taken = sms_send(3100001, false, NULL, "hi");
    dmr_in(DMR_SMS_MOTOROLA, 3100001, trxDMRID, false, "please ack", 33, true);
    sms_tick();
    advance(1100);
    sms_tick();
    check("a voice transmission's failed wake: left set by a message and an acknowledgement",
          !taken && (cancels == 0) && wake_failed);
}

static void presets(void)
{
    fresh();
    char p[80];
    CHECK(sms_presets() == 0 && !sms_preset(0, p, sizeof(p)));
    uint32_t magic = SMS_MAGIC;
    fw_put(SMS_FLASH_BASE, &magic, 4);
    CHECK(sms_presets() == 0 && !sms_preset(0, p, sizeof(p)));
    char one[SMS_PRESET_SIZE];
    memset(one, 0xFF, sizeof(one));
    memcpy(one, "On my way", 10); // NUL, then erased
    fw_put(SMS_PRESETS_AT, one, sizeof(one));
    memset(one, 'q', sizeof(one)); // no NUL at all
    fw_put(SMS_PRESETS_AT + 3 * SMS_PRESET_SIZE, one, sizeof(one));
    CHECK(sms_presets() == 4);
    CHECK(sms_preset(0, p, sizeof(p)) && !strcmp(p, "On my way"));
    CHECK(!sms_preset(1, p, sizeof(p)) && !sms_preset(2, p, sizeof(p)));
    CHECK(sms_preset(3, p, sizeof(p)) && strlen(p) == SMS_PRESET_SIZE - 1);
    CHECK(sms_preset(0, p, 5) && !strcmp(p, "On m"));
    CHECK(!sms_preset(0, p, 0) && !sms_preset(-1, p, sizeof(p)) && !sms_preset(SMS_PRESETS, p, sizeof(p)));
    // a preset that starts with NUL is none
    memset(one, 0xFF, sizeof(one));
    one[0] = 0;
    fw_put(SMS_PRESETS_AT + 5 * SMS_PRESET_SIZE, one, sizeof(one));
    CHECK(!sms_preset(5, p, sizeof(p)) && sms_presets() == 4);
    // the last one
    memset(one, 'z', 3);
    one[3] = 0;
    fw_put(SMS_PRESETS_AT + 15 * SMS_PRESET_SIZE, one, sizeof(one));
    CHECK(sms_presets() == 16 && sms_preset(15, p, sizeof(p)) && !strcmp(p, "zzz"));
}

static const struct { const char *name; void (*run)(void); } scenarios[] = {
    {"empty_flash", empty_flash}, {"reload_keeps", reload_keeps}, {"full_box", full_box},
    {"delete_middle", delete_middle}, {"read_marks", read_marks}, {"utf8_limits", utf8_limits},
    {"send_refused", send_refused}, {"send_m17", send_m17}, {"send_dmr", send_dmr},
    {"ack_delivered", ack_delivered}, {"receive_dmr", receive_dmr}, {"tms_ack_sent", tms_ack_sent},
    {"repeats", repeats}, {"flash_fails", flash_fails}, {"junk_records", junk_records}, {"presets", presets},
    {"send_rx_only_dmr", send_rx_only_dmr}, {"send_rx_only_m17", send_rx_only_m17}, {"ack_rx_only", ack_rx_only},
    {"send_after_failed_wake", send_after_failed_wake}, {"ack_after_failed_wake", ack_after_failed_wake},
    {"failed_wake_during_voice", failed_wake_during_voice}, {"m17_two_stations", m17_two_stations},
};

int main(int argc, char **argv)
{
    if ((argc != 2) && ((argc != 3) || strcmp(argv[2], "--no-dump"))) {
        printf("usage: sms_test <scenario> [--no-dump]\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (!strcmp(argv[1], scenarios[i].name)) {
            scenarios[i].run();
            CHECK(lock_depth == 0);
            if (failures) { // check(): FAIL lines, then END (testlib/known_fault.py)
                printf("END %d\n", failures);
                return 1;
            }
            printf("ok %s\n", argv[1]);
            return 0;
        }
    }
    printf("no scenario %s\n", argv[1]);
    return 2;
}
