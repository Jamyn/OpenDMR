"""Scan lockouts (docs/manual: scan) with two radios: radio2 transmits FM on 144.100 MHz into a dummy load at low
power, the radio scans its VFO A up from 144.000. Set up first: radio2 on 144.100 simplex FM, low power, its antenna
socket on the dummy load; the radio's VFO A on FM. Each step is checked with the state of the test interface
(tools/debug/radio.py), no screenshots.

The radio is put back on its own VFO A frequency and home screen after. Lockouts are removed one at a time, never with
"Unlock all": that also clears the channels flagged to be skipped, which belong to the radio's codeplug.
"""
import time

import pytest

F = '14410000'  # 144.100 MHz in the state's 10 Hz units
pytestmark = [pytest.mark.two_radios,
              pytest.mark.transmits(144_100_000, power='low', load='dummy', licence='amateur', seconds=240)]


def scan_up_from_144(rx):
    rx.tune(144.0)
    rx.key('up', mod='sk1')
    rx.wait(lambda s: s['scan'] != 'off')


def stopped_on_signal(rx, timeout=60):
    """the scan standing on 144.100 (paused on its signal)"""
    return rx.wait(lambda s: s['rx'] == F and s['scan'] == 'paused', timeout, every=0.03)


def stands_on_144_1(rx, seconds=20):
    """off 144.100 within a second, then how often it stood on it again in that time (it may hold on noise elsewhere)"""
    rx.wait(lambda s: s['rx'] != F, 1.0, every=0.02)
    end, paused, where = time.time() + seconds, 0, set()
    while time.time() < end:
        s = rx.state()
        where.add(s['rx'])
        paused += s['rx'] == F and s['scan'] == 'paused'
        time.sleep(0.03)
    print('(%d frequencies seen in %d s, stood on 144.100 %d times)' % (len(where), seconds, paused))
    return paused


def stop_scan(rx):
    rx.key('down')  # any other key stops it
    rx.wait(lambda s: s['scan'] == 'off')


def lockout_off(rx):
    """the quick menu's Scan lockout on 144.100 set to Off"""
    rx.tune(144.1)
    s = rx.quick_menu('Scan lockout')
    for _ in range(2):
        if s['value'] == 'Off':
            break
        rx.key('left')
        s = rx.state()
    rx.home()
    return s['value']


@pytest.fixture
def scanner(radio):
    """the radio on its VFO A, put back on that frequency and its home screen after, with no lockout on 144.100"""
    s = radio.home()
    started_on = s['home']
    if s['screen'] == 'channel':
        radio.key('red')
        s = radio.wait(lambda s: s['screen'] == 'vfo')
    if s.get('vfo') != 'A' or s['mode'] != 'FM':
        pytest.fail('the radio is on VFO %s, %s: set VFO A to FM first' % (s.get('vfo'), s['mode']), pytrace=False)
    if s['lockouts'] != '0,0,0':
        pytest.fail('the radio has lockouts already (%s): remove them first' % s['lockouts'], pytrace=False)
    was = int(s['rx'])
    yield radio
    try:
        if radio.state()['scan'] != 'off':
            stop_scan(radio)
        assert lockout_off(radio) == 'Off', 'the lockout on 144.100 could not be removed'
    finally:
        radio.tune(was / 100000)
        if started_on == 'channel':
            radio.key('red')
        radio.home()


def test_scan_lockouts(scanner, radio2, ptt):
    rx, tx = scanner, radio2
    s = tx.state()
    assert (s['rx'], s['tx'], s['mode']) == (F, F, 'FM'), 'radio2: set it to 144.100 simplex FM'

    with ptt(tx):
        # 1. short * : until power off; the entry removed from the list
        scan_up_from_144(rx)
        began = time.time()
        stopped_on_signal(rx)
        print('1. the scan stopped on radio2 in %.1f s' % (time.time() - began))
        rx.key('star', settle=0.3)
        s = rx.state()
        assert (s['lockouts'], s['scan'] != 'off') == ('0,1,0', True), '1. short *: a temporary lockout, scan on'
        assert stands_on_144_1(rx) == 0, '1. the scan stood on 144.100 again'
        stop_scan(rx)
        rx.main_menu('Scan lockouts')
        assert rx.row('144.10000').get('value') == 'Temp', '1. the list: 144.10000 Temp'
        rx.key('green', settle=0.3)
        assert rx.state()['lockouts'] == '0,0,0', '1. the entry removed'

        # 2. long * : for good
        scan_up_from_144(rx)
        stopped_on_signal(rx)
        rx.key('star', long=True, settle=0.4)
        s = rx.state()
        assert (s['lockouts'], s['scan'] != 'off') == ('0,0,1', True), '2. long *: saved, scan on'
        assert stands_on_144_1(rx) == 0, '2. the scan stood on 144.100 again'
        stop_scan(rx)

    # 3. the quick menu on the current frequency: off / temporary / permanent (no signal needed)
    rx.tune(144.1)
    assert rx.quick_menu('Scan lockout')['value'] == 'Permanent', '3. quick menu on 144.100'
    for key, value, lockouts in (('left', 'Temp', '0,1,0'), ('left', 'Off', '0,0,0'), ('right', 'Temp', '0,1,0'),
                                 ('right', 'Permanent', '0,0,1'), ('left', 'Temp', '0,1,0'), ('left', 'Off', '0,0,0')):
        rx.key(key)
        s = rx.state()
        assert (s['value'], s['lockouts']) == (value, lockouts), '3. %s: %s' % (key, value)
    rx.home()

    with ptt(tx):
        # 4. the scan stops on it again once unlocked
        scan_up_from_144(rx)
        stopped_on_signal(rx)
        stop_scan(rx)
