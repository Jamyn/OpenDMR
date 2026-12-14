"""Checks a test run's JUnit report (pytest --junitxml) for every required test module: at least one of its tests
passed. CI runs it after pytest, so a module renamed, moved out of tests/, or skipped as a whole does not leave the
suite quietly smaller. A new test module goes in REQUIRED, by its path, with what it protects.

Only modules under tests/ may be required: they all run in CI. A test that needs a radio, an SDR or a person lives
outside tests/ and can never be required (an entry for it, or for a file that does not exist, stops this check).

  python tests/lib/testlib/required_modules.py results.xml

Not required.py: that name, once imported, would hide testlib.required(), which need() calls.
"""
from pathlib import Path, PurePosixPath
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[3]

# the test module (its path from the repository root): what it protects
REQUIRED = {
    'tests/codeplug/test_bands.py': 'where the radio tunes and may transmit (#36)',
    'tests/behavior/test_host_behavior.py':
        'position, clock, VOX, YSF keypad gesture, caller history and caller/codeplug text',
    'tests/codeplug/test_channel_inventory.py':
        'blank codeplug, first saved channel, full banks and zone position on save (#208, #211)',
    'tests/codeplug/test_custom_data.py':
        'key settings kept in the custom data over saves and power cuts (#124 #194 #210 #223)',
    'tests/debug_log/test_debug_log.py': 'the debug log: its formatter, the ring of sectors and the owner\'s reader',
    'tests/fm/test_fm.py': 'the FM broadcast receiver: power up, tuning, seeking, RDS',
    'tests/language/test_language.py': 'the interface language slots and the English fallback',
    'tests/calibration/test_factory_cal.py':
        'factory calibration selection, read-only stock table, and fallback after flash timeout',
    'tests/calibration/test_freq_cal.py':
        "the frequency correction's block kept over CPS writes, its limits, and the carrier found in a recording",
    'tests/codeplug/test_dcs_codes.py': 'the DCS code list and D345 read as D346 (#206)',
    'tests/codeplug/test_dtmf_timing.py': 'DTMF timing from the codeplug (#177)',
    'tests/display/test_s_meter.py': 'the S meter scale and bars (#42)',
    'tests/display/test_backlight.py': 'the backlight modes and timeout, day and night by the sun, the auto theme',
    'tests/audio/test_audio.py': 'beeps and voice mixed, the speaker switched in order (#107), melodies, DMR call audio',
    'tests/dmr/test_channel_id.py': "a channel's own DMR ID when transmitting (#194)",
    'tests/dmr/test_lc.py': 'DMR Voice LC header and terminator bursts against ETSI TS 102 361-1 Annex B',
    'tests/messaging/test_dmr_sms.py': 'DMR text messages against captured radios',
    'tests/messaging/test_lrrp.py': 'LRRP positions from other radios (#397), the decoder under fault injection',
    'tests/m17/test_m17_sms.py': 'M17 packet text messages',
    'tests/nxdn/test_nxdn_tx.py': 'NXDN transmit against the reference model and TS 1-A',
    'tests/radio/test_radio_fsm.py': "the radio task's state machine",
    'tests/radio/test_tx_eligibility.py': 'transmit refusal reasons and hardware and configured band limits',
    'tests/radio/test_aprs_radio.py': 'the APRS beacon refused or taken, its own frequency and back, its AFSK timing',
    'tests/modules/test_p25.py': "the p25 submodule's own tests",
    'tests/nxdn/test_coding.py': 'NXDN SACCH and FACCH1 coding',
    'tests/nxdn/test_loopback.py': 'an NXDN call transmitted and received',
    'tests/nxdn/test_evidence.py': 'NXDN: a call begun on two frames in step, never on noise',
    'tests/nxdn/test_lich.py': 'NXDN FSW, LICH parity and PN9 against MMDVMHost and TS 1-A',
    'tests/ysf/test_ysf_dtmf.py': 'YSF room command: the DTMF frames the firmware builds, read by the gateway',
    'tests/ysf/test_ysf_header.py': 'YSF header vector, FICH error correction and receiver recovery',
    'tests/dstar/test_dstar.py':
        'D-STAR header coding, receiver and GMSK demodulator against the standard, the X.25 CRC and 802.11 PN',
    'tests/codec2/test_codec2.py': 'Codec 2 3200 encoder and decoder against libcodec2',
    'tests/cable/test_cable_link.py': 'cable requests cut short refused, whole ones answered (#323)',
    'tests/cable/test_cli.py': "the cable command line: each command's words, limits, reply and effect (docs/cli.md)",
    'tests/dual_watch/test_scan.py': 'the dual watch back after a scan started from it (#198)',
    'tests/scan/test_scan_state.py': 'scan timing, keypad lockouts and saved VFO lockouts across restarts',
    'tests/selftest/test_cc.py': 'the runner: compiler, warnings, time limit',
    'tests/selftest/test_need.py': 'the runner: prerequisites skip or fail',
    'tests/selftest/test_submodule.py': 'the runner: submodule checks',
    'tests/selftest/test_guards.py': 'an expected failure must name the failure it expects',
    'tests/selftest/test_prebuild.py': 'which C programs are built ahead, and how many at once',
    'tests/selftest/test_required_modules.py': 'this check',
    'tests/tools/test_elf.py': 'the debug tools read firmware symbols without a toolchain, on every platform',
    'tests/tools/test_snapshot.py': 'the bench snapshot: its settings layout and addresses against the firmware',
    'tests/selftest/test_devices.py': 'the bench gate: devices named or skipped, nothing in tests/ needs a device',
    'tests/selftest/test_markers.py': 'the runner: a marker pytest.ini does not declare stops the run',
    'tests/settings/test_aprs_via.py': 'APRS Send via apart from the recent callers (#261)',
    'tests/settings/test_options_restart.py': 'options kept over a power cycle (#176)',
    'tests/settings/test_save_flash.py': 'settings save retry after a flash timeout and no erase on identical writes',
    'tests/settings/test_pin.py': 'the power-on and lock PINs: kept, refused, failed writes, another radio, CPS writes',
    'tests/tools/test_release.py': 'the release package',
    'tests/messaging/test_sms_store.py':
        'text messages kept in flash over reloads, full box, delete, send and acknowledgement',
    'tests/messaging/test_dmr_ids.py':
        'DMR ID database lookups: OpenGD77 formats, both flash areas, empty database, id_db.py format',
    'tests/dual_watch/test_dual_watch.py':
        'dual watch scheduling, hold on a signal, PTT on the right path only, on/off, keys, panels',
    'tests/lockouts/test_lockouts.py':
        'scan lockouts: off/temp/permanent, the lockout list, saved VFO lockouts across a restart',
    'tests/dmr_call/test_dmr_call.py':
        'DMR channel set-up (colour code, timeslot, own ID #194), RX group and call filters, beeps, ISR routing',
    'tests/dmrsoft/test_dmr_soft.py':
        'DMR in software: 4FSK demodulation and sync, calls and data received and transmitted, timeouts',
    'tests/hotspot/test_hotspot.py':
        'the MMDVM hotspot protocol: replies, NAKs, band checks, CW ID, network and received DMR calls, timeout',
    'tests/input/test_input.py':
        'the keys: press, long press, repeats and release; a release the full UI queue refused posted again (C-25)',
    'tests/tx_core/test_tx_core.py':
        'PTT key-up/key-down order, back to RX in every mode, refused TX never starts, power, FM tones, VOX',
    'tests/tx_core/test_codeplug_more.py':
        'codeplug writes stay inside their own record; blank and corrupt records stay bounded',
    'tests/tx_core/test_dmr_l2_more.py':
        'DMR EMB, slot type and TACT error limits, burst layout, embedded LC, CRC masks, BPTC/RS limits',
    'tests/tx_core/test_mdc1200.py': 'the MDC1200 PTT ID packet a receiver can decode: sync, interleave, code, CRC',
    'tests/trx/test_trx_fd68xx.py':
        'the FD68xx drivers: the AFC off in FM, AM and SSB, on at 550 Hz in the digital modes (#491)',
    'tests/radio_rx/test_radio_rx.py':
        "the radio task's receive side: squelch and hysteresis, CTCSS/DCS, channel set up per mode, "
        "PTT through the task",
    'tests/m17/test_m17_rx.py':
        'M17 stream receiver: late entry, damaged LSF, cut-off calls, noise, false syncs, erasures',
    'tests/editors/test_editors.py':
        'channel details, the editing screen (channel grid), number entry and contacts: what they show and what each save writes; the Options '
        'lists, the PIN and lock screens, key settings and last heard; the CPS, hotspot, RSSI and boot screens',
    'tests/home_screens/test_home_screens.py':
        'the channel and VFO screens: keys, zones, typing, steps, scan and tone scan, calls, what is drawn; the zone '
        'list',
    'tests/position/test_aprs_rx.py':
        'APRS received (#381): the packet parser on APRS 1.0.1 frames and under fault injection, the AFSK '
        'demodulator in noise',
    'tests/position/test_position.py':
        'APRS beacons and frames, GPS NMEA parsing and clock, satellite pass prediction, the automatic timezone',
    'tests/p25/test_p25_phy.py':
        'the HR_C7000 physical layer: P25 receive set up and blocks, the transmit FIFO and send RAM halves (a call '
        'decoded whole), the FM recording for the software receivers read back sample for sample',
    'tests/p25/test_imbe_errors.py':
        "the p25 submodule's IMBE decoder on speech with bit errors: the error-free frames decoded exactly",
    'tests/language/test_font_cjk.py':
        'the font files in the flash: glyphs at the right size drawn level for level, GB2312 names, damaged files',
    'tests/radio_glue/test_radio_glue.py':
        'the NXDN, M17, YSF, D-STAR and P25 receivers and transmitters: calls shown and ended, voice decoded in order, '
        'what goes on the air read back by each core, the PTT, M17 texts, YSF room commands, P25 trunk following',
}


def module(classname):
    """the module's path from a JUnit classname: tests.codeplug.test_bands -> tests/codeplug/test_bands.py;
    tests.tools.test_release.ReleasePackTests -> tests/tools/test_release.py"""
    parts = classname.split('.')
    end = next((i for i, part in enumerate(parts) if part.startswith('test_')), len(parts) - 1)
    return '/'.join(parts[:end + 1]) + '.py'


def bad_entries(required=REQUIRED, root=ROOT):
    """entries that are not a test module under tests/ that exists"""
    bad = []
    for name in required:
        path = PurePosixPath(name)
        if path.parts[:1] != ('tests',) or '..' in path.parts or not path.name.startswith('test_'):
            bad.append((name, 'not a test module under tests/: only tests that run in CI can be required'))
        elif not (root / name).is_file():
            bad.append((name, 'no such file'))
    return bad


def passed_modules(report):
    done = set()
    for case in ET.parse(report).getroot().iter('testcase'):
        if not any(case.find(tag) is not None for tag in ('failure', 'error', 'skipped')):
            done.add(module(case.get('classname', '')))
    return done


def missing(report, required=REQUIRED):
    done = passed_modules(report)
    return [(name, what) for name, what in required.items() if name not in done]


def main(argv):
    if len(argv) != 2:
        sys.exit(__doc__)
    bad = bad_entries()
    for name, why in bad:
        print('FAIL REQUIRED entry %s: %s' % (name, why))
    for name in sorted(passed_modules(argv[1]) - set(REQUIRED)):
        print('note: %s ran but is not in REQUIRED (tests/lib/testlib/required_modules.py): add it so it stays' % name)
    gone = missing(argv[1])
    for name, what in gone:
        print('FAIL required test module %s (%s): no test of it passed in this run' % (name, what))
    if bad or gone:
        sys.exit(1)
    print('all %d required test modules ran' % len(REQUIRED))


if __name__ == '__main__':
    main(sys.argv)
