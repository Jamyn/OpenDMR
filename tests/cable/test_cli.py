"""The cable command line (src/app/cli.c, cli_ui.c, cli_radio.c, cli_debug.c; docs/cli.md): each 'D' 't' line as the
cable link hands it over, its whole reply, and what it did: the UI events posted, the VFO or channel set (in the UI
task's turn, never later), the radio's requests, the options saved, memory, the chips' registers, the flash. The
codeplug, its text and the English texts are the firmware's own; the rest is faked in tests/cable/cli_fakes.c. The C
test is tests/cable/cli_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

CLI = CProgram(
    'cli',
    sources=('tests/cable/cli_test.c', 'tests/cable/cli_fakes.c', 'tests/cable/cli_low_memory.c',
             'src/app/cli.c', 'src/app/cli_ui.c', 'src/app/cli_radio.c', 'src/app/cli_debug.c',
             'src/services/codeplug.c', 'src/ui/codeplug_text.c', 'src/ui/text/text.c', 'src/ui/text/text_en.c',
             'src/services/extra_options.c', 'src/services/dmr_sms.c', 'src/services/dmr_data.c', 'src/services/crc.c',
             'src/services/radio_tx_check.c', 'src/services/tones.c',
             'tests/lib/c/flash_window.c', 'tests/lib/c/critical_none.c'),
    includes=('tests/cable', 'tests/lib/c', 'src/app', 'src/services', 'src/ui', 'src/ui/text', 'src/ui/widgets',
              'src/graphics', 'src/drivers', 'src/dmr', 'src/hal', 'src/config', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    # cli_long32.h: strtol() / strtoul() as the radio's 32-bit long gives them, on every host;
    # cli_debug.c: a 32-bit address cast to a pointer (the radio's); clang: the CK803 port's inline asm, never run here
    # cli_radio.c run_ssb_tone() / run_ssb_env(): ssb_tx_test_t's later fields left 0 by a short initializer
    flags=('-include', 'cli_long32.h', '-Wno-int-to-pointer-cast', '-Wno-asm-operand-widths',
           '-Wno-missing-field-initializers'),
)

SCENARIOS = (
    # the line, its words and numbers, help, version, the state groups
    'framing', 'numbers', 'help', 'version', 'state_groups', 'state_ui', 'state_channel_vfo', 'state_channel_memory',
    'state_dual', 'state_radio', 'state_aprs_sms', 'state_ysf',
    # keys, the knob, the PTT, a redraw, a notice; set and dual through the UI task
    'key_names', 'key_kinds', 'key_busy', 'ptt', 'redraw', 'notice', 'set_vfo', 'set_refusals', 'set_channel',
    'set_not_home', 'set_vfo_named', 'dual',
    # the radio's: APRS, text messages, a data burst; the debug ones
    'aprs', 'sms', 'data', 'mem', 'call', 'fd_read', 'fm', 'flash_write',
    # the SSB transmit tests (#481): each command's words and limits, the test handed to the radio, refused, off
    'ssb_tone', 'ssb_env', 'ssb_wave', 'ssb_fm', 'ssb_off',
    # numbers past 31 bits refused whatever the host; strtol() / strtoul() as the radio's 32-bit long has them
    'number_range', 'long32',
)


# Firmware faults these scenarios show, each a strict xfail met only by its own checks failing
FAULTS = [
    fault('decimal_leading_zero',
          'cli.c cli_number(): strtol() base 0 reads a word with a leading 0 as octal, where docs/cli.md and cli.h '
          'say decimal or 0x hex: knob 010 turns 8 steps, set sql=09 is error: 09',
          'knob_decimal', 'sql_decimal'),
    fault('set_nac_word',
          'cli_ui.c parse_set(): the NAC word is copied after "0x" into a 12 octet buffer, so only its first 9 '
          'characters are read: set mode=P25 nac=000000001zz replies ok and sets NAC 001',
          'nac_long_word'),
    fault('sms_utf8',
          'cli_radio.c run_sms_send(): the text is joined into a 200 octet buffer, so a message of 70 three-octet '
          'characters (sms.h SMS_CHARS: up to 140) reaches sms_send() cut to 199 octets, in the middle of a '
          'character',
          'utf8_text'),
    fault('fd_read_all',
          'cli.c vput(): a reply longer than the cable buffer is cut without an error: fd read 0 256 (FIRST 0, '
          'COUNT up to 0x100 accepted by cli_debug.c run_fd_read()) ends after 191 lines with a partial "bf="',
          'fd_read_all'),
    fault('unsigned_range',
          'cli.c cli_unsigned(): strtoul() saturates with a 32-bit long (the radio, Windows) and ERANGE is not '
          'checked: mem set ADDR 4 4294967296 writes 0xffffffff and replies value=0xffffffff',
          'unsigned_range'),
    fault('aprs_gateway_all_ones',
          'cli_radio.c run_aprs_gateway() takes 16777215, which extra_options.c extra_options_aprs_dmr_gateway() '
          'reads back as the default (222999): the reply is ok and the gateway is not 16777215',
          'gateway_all_ones'),
]

SKIPPED = 'SKIP no memory below 4 GB'  # cli_test.c: the system gave no mapping the 32-bit addresses reach


@pytest.mark.parametrize('scenario,checks', plain(SCENARIOS) + FAULTS)
def test_cli(check_c, scenario, checks):
    try:
        run_known(check_c, CLI, scenario, checks)
    except pytest.fail.Exception as e:
        if ' exit 3\n' + SKIPPED in str(e):
            pytest.skip(SKIPPED)
        raise
