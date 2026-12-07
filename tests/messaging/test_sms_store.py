"""The text message service (src/services/sms.c): the inbox and outbox in the flash and what survives a reload, the
oldest message replaced in a full box, delete, read marks, sending on DMR and M17, acknowledgements, the presets, no
sending where the PTT may not transmit.
The C test is tests/messaging/sms_test.c"""
import pytest

from testlib.known_fault import fault, plain

SOURCES = ('src/services/sms.c', 'src/services/dmr_sms.c', 'src/services/dmr_data.c', 'src/services/dmr_l2.c',
           'src/services/crc.c', 'tests/lib/c/scenario.c')

SCENARIOS = ('empty_flash', 'reload_keeps', 'full_box', 'delete_middle', 'read_marks', 'utf8_limits', 'send_refused',
             'send_m17', 'send_dmr', 'ack_delivered', 'receive_dmr', 'tms_ack_sent', 'repeats', 'flash_fails',
             'junk_records', 'presets', 'send_rx_only_dmr', 'send_rx_only_m17', 'ack_rx_only', 'failed_wake_during_voice')
FAULTS = (
    fault('send_after_failed_wake', "sms.c sms_send(): a failed repeater wake left set in the engine (the last message's) "
                                    "is not reset before dmr_data_send(), so the engine never starts the burst: the "
                                    "message stays sending and the next PTT sends it (audit C-06)",
          "a message after a failed repeater wake: the wake reset before the send",
          "... the message ends, not sending for ever"),
    fault('ack_after_failed_wake', "sms.c sms_tick(): the acknowledgement is sent over a failed repeater wake left set "
                                   "in the engine, which never starts it: the channel stays busy (audit C-06)",
          "an acknowledgement after a failed repeater wake: the wake reset before the send",
          "... the channel free again"),
    fault('m17_two_stations', "sms.c received(): the repeat test compares the text and q->src, which sms_m17_text() "
                              "leaves 0: a second M17 station's same text within 2 minutes is dropped (audit C-22)",
          "another station's same text within 2 minutes: stored",
          "... the newest from the second station"),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_sms_store(check_messaging, scenario, checks):
    check_messaging('sms', sources=SOURCES, args=(scenario,), checks=checks)
