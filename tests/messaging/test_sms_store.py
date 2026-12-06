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
             'junk_records', 'presets')
_NO_TX = 'sms.c sends without the checks the PTT makes (radio_tx_check()): '
FAULTS = (
    fault('send_rx_only_dmr', _NO_TX + 'sms_send() on DMR',
          'DMR, a channel that may not transmit: refused, nothing sent'),
    fault('send_rx_only_m17', _NO_TX + 'sms_send() on M17',
          'M17, a channel that may not transmit: refused, nothing sent'),
    fault('ack_rx_only', _NO_TX + 'the acknowledgement in sms_tick()',
          'acknowledgement: not sent on a channel that may not transmit',
          'acknowledgement: given up when its time is up'),
)


@pytest.mark.parametrize('scenario, checks', plain(SCENARIOS) + list(FAULTS))
def test_sms_store(check_messaging, scenario, checks):
    check_messaging('sms', sources=SOURCES, args=(scenario,), checks=checks)
