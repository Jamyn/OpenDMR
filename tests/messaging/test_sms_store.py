"""The text message service (src/services/sms.c): the inbox and outbox in the flash and what survives a reload, the
oldest message replaced in a full box, delete, read marks, sending on DMR and M17, acknowledgements, the presets.
The C test is tests/messaging/sms_test.c"""
import pytest

SOURCES = ('src/services/sms.c', 'src/services/dmr_sms.c', 'src/services/dmr_data.c', 'src/services/dmr_l2.c',
           'src/services/crc.c')

SCENARIOS = ('empty_flash', 'reload_keeps', 'full_box', 'delete_middle', 'read_marks', 'utf8_limits', 'send_refused',
             'send_m17', 'send_dmr', 'ack_delivered', 'receive_dmr', 'tms_ack_sent', 'repeats', 'flash_fails',
             'junk_records', 'presets')


@pytest.mark.parametrize('scenario', SCENARIOS)
def test_sms_store(check_messaging, scenario):
    check_messaging('sms', sources=SOURCES, args=(scenario,))
