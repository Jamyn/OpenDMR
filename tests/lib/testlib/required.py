"""Checks a test run's JUnit report (pytest --junitxml) for every required test module: at least one of its tests
passed. CI runs it after pytest, so a module renamed, moved out of tests/, or skipped as a whole does not leave the
suite quietly smaller. A new test module goes in REQUIRED with what it protects.

  python tests/lib/testlib/required.py results.xml
"""
import sys
import xml.etree.ElementTree as ET

# the test module (file name without .py, wherever it is under tests/): what it protects
REQUIRED = {
    'test_bands': 'where the radio tunes and may transmit (#36)',
    'test_host_behavior': 'position, clock, VOX, YSF keypad gesture, caller history and caller/codeplug text',
    'test_channel_inventory': 'blank codeplug, first saved channel, full banks and zone position on save (#208, #211)',
    'test_custom_data': 'key settings kept in the custom data over saves and power cuts (#124 #194 #210 #223)',
    'test_factory_cal': 'factory calibration selection, read-only stock table, and fallback after flash timeout',
    'test_dcs_codes': 'the DCS code list and D345 read as D346 (#206)',
    'test_dtmf_timing': 'DTMF timing from the codeplug (#177)',
    'test_s_meter': 'the S meter scale and bars (#42)',
    'test_channel_id': "a channel's own DMR ID when transmitting (#194)",
    'test_lc': 'DMR Voice LC header and terminator bursts against ETSI TS 102 361-1 Annex B',
    'test_dmr_sms': 'DMR text messages against captured radios',
    'test_m17_sms': 'M17 packet text messages',
    'test_nxdn_tx': 'NXDN transmit against the reference model and TS 1-A',
    'test_radio_fsm': "the radio task's state machine",
    'test_tx_eligibility': 'transmit refusal reasons and hardware and configured band limits',
    'test_p25': "the p25 submodule's own tests",
    'test_coding': 'NXDN SACCH and FACCH1 coding',
    'test_loopback': 'an NXDN call transmitted and received',
    'test_lich': 'NXDN FSW, LICH parity and PN9 against MMDVMHost and TS 1-A',
    'test_ysf_header': 'YSF header vector, FICH error correction and receiver recovery',
    'test_scan': 'the dual watch back after a scan started from it (#198)',
    'test_scan_state': 'scan timing, keypad lockouts and saved VFO lockouts across restarts',
    'test_cc': 'the runner: compiler, warnings, time limit',
    'test_need': 'the runner: prerequisites skip or fail',
    'test_submodule': 'the runner: submodule checks',
    'test_required': 'this check',
    'test_markers': 'the runner: a marker pytest.ini does not declare stops the run',
    'test_aprs_via': 'APRS Send via apart from the recent callers (#261)',
    'test_options_restart': 'options kept over a power cycle (#176)',
    'test_save_flash': 'settings save retry after a flash timeout and no erase on identical writes',
    'test_release': 'the release package',
    'test_sms_store': 'text messages kept in flash over reloads, full box, delete, send and acknowledgement',
    'test_dmr_ids': 'DMR ID database lookups: OpenGD77 formats, both flash areas, empty database, id_db.py format',
    'test_dual_watch': 'dual watch scheduling, hold on a signal, PTT on the right path only, on/off, keys, panels',
    'test_lockouts': 'scan lockouts: off/temp/permanent, the lockout list, saved VFO lockouts across a restart',
    'test_dmr_call': 'DMR channel set-up (colour code, timeslot, own ID #194), RX group and call filters, beeps, ISR routing',
    'test_dmr_soft': 'DMR in software: 4FSK demodulation and sync, calls and data received and transmitted, timeouts',
    'test_hotspot': 'the MMDVM hotspot protocol: replies, NAKs, band checks, CW ID, network and received DMR calls, timeout',
    'test_tx_core': 'PTT key-up/key-down order, back to RX in every mode, refused TX never starts, power, FM tones, VOX',
    'test_codeplug_more': 'codeplug writes stay inside their own record; blank and corrupt records stay bounded',
    'test_dmr_l2_more': 'DMR EMB, slot type and TACT error limits, burst layout, embedded LC, CRC masks, BPTC/RS limits',
    'test_radio_rx': "the radio task's receive side: squelch and hysteresis, CTCSS/DCS, channel set up per mode, PTT through the task",
    'test_m17_rx': 'M17 stream receiver: late entry, damaged LSF, cut-off calls, noise, false syncs, erasures',
}


def module(classname):
    """tests.codeplug.test_bands -> test_bands; tests.tools.test_release.ReleasePackTests -> test_release"""
    return next((part for part in classname.split('.') if part.startswith('test_')), classname)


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
    for name in sorted(passed_modules(argv[1]) - set(REQUIRED)):
        print('note: %s ran but is not in REQUIRED (tests/lib/testlib/required.py): add it so it stays' % name)
    gone = missing(argv[1])
    for name, what in gone:
        print('FAIL required test module %s (%s): no test of it passed in this run' % (name, what))
    if gone:
        sys.exit(1)
    print('all %d required test modules ran' % len(REQUIRED))


if __name__ == '__main__':
    main(sys.argv)
