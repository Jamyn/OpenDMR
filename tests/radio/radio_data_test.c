// A data burst of the radio task (radio_data.c: an APRS-over-DMR report) against a DMR engine that sends one burst at
// a time. An SMS or its acknowledgement goes to the engine without the radio task (sms.c), so the report can find the
// engine busy: it fails, and must leave the other burst alone. The machine's calls (radio.c fsm_pass()) by hand.
#include <string.h>

#include "hotspot.h"
#include "radio_internal.h"
#include "scenario.h"

radio_shared_t rs;

bool hotspot_active(void) { return false; }
void radio_wake(void) {}

bool radio_get_channel(codeplug_channel_t *c)
{
    memset(c, 0, sizeof(*c));
    c->mode = CODEPLUG_MODE_DMR;
    return true;
}

radio_tx_check_t tx_check(const codeplug_channel_t *c, bool valid)
{
    (void)c;
    return valid ? RADIO_TX_OK : RADIO_TX_NO_CHANNEL;
}

/* The engine: one burst at a time; a cancel drops whatever it holds (dmr_data_cancel()) */

static bool sms_on_air;    // an SMS taken by the engine outside the radio task
static bool report_on_air; // the report taken
static bool report_gave_up;
static int cancels;

static bool report_start(void)
{
    if (sms_on_air || report_on_air) {
        return false; // dmr_data_send(): the last burst still going
    }
    report_on_air = true;
    return true;
}

static bool report_sending(void) { return report_on_air; }
static bool report_failed(void) { return report_gave_up; }

static void report_cancel(void)
{
    cancels++;
    sms_on_air = false;
    report_on_air = false;
}

static const radio_data_t REPORT = {report_start, report_sending, report_failed, report_cancel};

static void setup(void)
{
    memset(&rs, 0, sizeof(rs));
    sms_on_air = report_on_air = report_gave_up = false;
    cancels = 0;
}

// radio_data_send() and the machine up to DATA_SEND (radio.c: the request taken, the channel free, data_start())
static uint16_t report_asked(void)
{
    uint16_t id = 0;
    check("the report asked: taken", radio_data_send(&REPORT) != 0);
    check("the report: a request for the machine", data_take_request(&id));
    return id;
}

// DATA_SEND's fault (radio_fsm.c RFSM_FAULT): the data cleared, the result given
static void fault(uint16_t id)
{
    data_cancel();
    data_finished(id, RADIO_FAILED);
    check("the report: failed", data_result(id) == RADIO_FAILED);
}

// The report falls due while an SMS is on air: the engine refuses it, and the SMS goes on
static void sms_then_report(void)
{
    sms_on_air = true;
    uint16_t id = report_asked();
    data_start();
    check("the report refused by the engine: a fault", data_failed());
    fault(id);
    check("the report refused by the engine: the SMS on air not cancelled", sms_on_air && (cancels == 0));
}

// The report taken first and waiting for a free channel (up to 2 s) when the user sends an SMS: the same at its start
static void report_then_sms(void)
{
    uint16_t id = report_asked();
    sms_on_air = true;
    data_start();
    check("the report refused by the engine: a fault", data_failed());
    fault(id);
    check("the report refused by the engine: the SMS on air not cancelled", sms_on_air && (cancels == 0));
}

// The report taken by the engine, then 5 s without its end (RFSM_DATA_MS): cancelled
static void report_times_out(void)
{
    uint16_t id = report_asked();
    data_start();
    check("the report started: no fault yet", !data_failed() && !data_ended());
    fault(id);
    check("the report timed out: cancelled", !report_on_air && (cancels == 1));
}

// The report taken, then the engine gave up (a repeater that didn't wake): cancelled
static void report_gives_up(void)
{
    uint16_t id = report_asked();
    data_start();
    report_gave_up = true;
    check("the engine gave up: a fault", data_failed());
    fault(id);
    check("the engine gave up: cancelled", !report_on_air && (cancels == 1));
}

// The report sent to its end
static void report_sent(void)
{
    uint16_t id = report_asked();
    data_start();
    report_on_air = false;
    check("the report sent: its end", data_ended() && !data_failed());
    data_finished(id, RADIO_SENT);
    check("the report sent: no cancel", cancels == 0);
}

static const scenario_t SCENARIOS[] = {
    {"sms_then_report", sms_then_report}, {"report_then_sms", report_then_sms}, {"report_times_out", report_times_out},
    {"report_gives_up", report_gives_up}, {"report_sent", report_sent},       {NULL, NULL},
};

int main(int argc, char **argv)
{
    return check_main(argc, argv, SCENARIOS, setup);
}
