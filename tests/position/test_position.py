"""Position services: APRS beacons (src/services/aprs.c) decoded back from the AX.25 frame, the GPS module's NMEA
parsing (gps.c), the satellite predictions (satellite.c) against an independent orbit model, and the automatic
timezone (timezone_db.c) from the embedded database against IANA tzdb. The C tests are
tests/position/*_test.c; the radio, codeplug, flash, UI and RTOS are fakes there."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import KnownFault, fault, plain, run, sanitized

INCLUDES = ('tests/dmr', 'src/services', 'src/drivers', 'src/dmr', 'src/hal', 'src/config', 'src/ui',
            'src/graphics', 'src/ui/text', 'src/freertos/include', 'src/freertos/portable/CK803')
FLAGS = ('-Wno-asm-operand-widths',)  # clang: the CK803 port's inline asm, never run here

# -Wno-format-truncation: gcc sees that aprs.c build_frame()'s rounded hundredths can reach 100 (minutes_round_up
# below) and, at -O2 on some builds (MinGW), refuses to build the program over it
APRS = CProgram('position_aprs', sources=('tests/position/aprs_test.c', 'src/services/aprs.c', 'src/services/crc.c'),
                includes=INCLUDES, flags=FLAGS + ('-Wno-format-truncation',))

APRS_SCENARIOS = (
    'frame_plain', 'frame_hemispheres', 'frame_compressed',
    'ambiguity', 'qsy', 'paths', 'gps_moving', 'settings_location', 'manual_refused', 'frequency', 'digital_call',
    'dmr_report', 'auto_decay', 'auto_retry', 'ptt', 'smart', 'satellite',
    'first_course',
)
APRS_FAULTS = (
    fault('minutes_round_up', "aprs.c build_frame(): the hundredths of a minute are rounded on their own, so 45 00.996' "
                              "is sent as '4500.100N', 9 characters: not an APRS position",
          'minutes round up: uncompressed position not DDMM.hhN/DDDMM.hhW: "4500.100N/07500.100W" '
          '(info "!4500.100N/07500.100W>")'),
    fault('beacon_after_channel_change', "aprs.c: a manual beacon in the tick that reset() the beaconing (channel or "
                                         "mode change) goes out before check() set the position: sent at 0 N 0 E when "
                                         "the location is the settings'",
          'after a channel change: beacon at 0.0000 0.0000, expected 45.1234 -75.6789'),
    fault('no_callsign', "audit C-17: aprs.c build_frame() takes any radio name as the source, so an erased or blank "
                         "one (or one whose first 6 characters are blank) goes out as the beacon's sender",
          'the name ""', 'the name "      "', 'the name "-/."', 'the name "      AB"',
          'no callsign: a satellite frame was sent'),
)


@pytest.mark.parametrize('scenario, checks', plain(APRS_SCENARIOS) + list(APRS_FAULTS))
def test_aprs(check_c, scenario, checks):
    run(check_c, APRS, scenario, checks)


GPS = CProgram('position_gps', sources=('tests/position/gps_test.c', 'src/services/gps.c'), includes=INCLUDES,
               flags=FLAGS)

GPS_SCENARIOS = ('published', 'satellites', 'rejected', 'fix_lost', 'clock', 'clock_2040', 'location', 'nmea_out',
                 'switched')


@pytest.mark.parametrize('scenario', GPS_SCENARIOS)
def test_gps(check_c, compiler, request, scenario):
    if scenario == 'clock_2040' and compiler.sanitize:  # without the sanitizer the overflow usually wraps unseen
        request.applymarker(pytest.mark.xfail(
            strict=True, raises=KnownFault, reason="gps.c nmea_time(): days * 86400 in int32_t overflows for dates "
            "from 2038-01-19 (undefined behaviour, caught by UBSan)"))
        sanitized(check_c, GPS, (scenario,), r'gps\.c:\d+:\d+: runtime error: signed integer overflow: \d+ \* 86400 ')
        return
    check_c(GPS, args=(scenario,))


SATELLITE = CProgram('position_satellite', sources=('tests/position/satellite_test.c', 'src/services/satellite.c'),
                     includes=INCLUDES, flags=FLAGS)

SATELLITE_SCENARIOS = ('reference_sanity', 'load_records', 'observer', 'look_reference', 'passes_reference',
                       'boundaries', 'kept', 'search_edges')


@pytest.mark.parametrize('scenario', SATELLITE_SCENARIOS)
def test_satellite(check_c, scenario):
    check_c(SATELLITE, args=(scenario,))


TIMEZONE = CProgram('position_timezone', sources=('tests/position/timezone_test.c', 'src/services/timezone_db.c',
                                                  'src/services/crc.c'), includes=('src/services',))

TIMEZONE_SCENARIOS = ('offsets', 'window', 'coordinates', 'cache', 'refused', 'damaged')


@pytest.mark.parametrize('scenario', TIMEZONE_SCENARIOS)
def test_timezone(check_c, scenario):
    check_c(TIMEZONE, args=(scenario,))
