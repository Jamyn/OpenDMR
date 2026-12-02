"""The bench gate (testlib/devices.py through bench/conftest.py), with fake device names: a bench test runs only when
its devices are named, is refused without a device marker, and its fixtures refuse a test without the marker. And
tests/ itself never reaches for a device: every test there must run in CI."""
import os
import re
import sys

import pytest

from testlib import HINTS, ROOT

# a radio in memory: open_radio and read_snapshot replaced, as the bench conftest's own imports see them
FAKE = """from testlib import devices


class FakeRadio:
    def __init__(self, port):
        self.port, self.image, self.homed = port, bytearray(b'\\xff' * 0x10000), 0
        self.tx, self.keyed, self.keys = 14410000, False, []

    def home(self):
        self.homed += 1

    def state(self):
        return {'tx': str(self.tx), 'transmitting': '1' if self.keyed else '0'}

    def ptt(self, on):
        self.keyed = on
        self.keys.append(on)

    def wait(self, condition, timeout=3.0):
        assert condition(self.state()), self.state()

    def close(self):
        pass


devices.open_radio = FakeRadio
devices.read_snapshot = lambda radio: devices.tool('snapshot').snapshot(image=bytes(radio.image), span=(0, 0x10000))
"""
INI = ('[pytest]\naddopts = -p no:cacheprovider\nmarkers =\n    radio: r\n    two_radios: t\n    sdr: s\n'
       '    manual: m\n    transmits: x\n')


@pytest.fixture
def bench(pytester, monkeypatch):
    """run(tests, *args): the real bench/conftest.py over bench/test_it.py in a scratch tree"""
    lib = str(ROOT / 'tests' / 'lib')
    for name in ('PYTEST_ADDOPTS', 'PYTEST_PLUGINS', 'OPENDMR_REQUIRE'):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv('PYTHONPATH', os.pathsep.join(p for p in (lib, os.environ.get('PYTHONPATH')) if p))
    pytester.makefile('.ini', pytest=INI)
    pytester.makeconftest(FAKE)
    folder = pytester.mkdir('bench')
    (folder / 'conftest.py').write_text((ROOT / 'bench' / 'conftest.py').read_text())

    def run(source, *args, answers=None):
        """answers: typed on a pseudo-terminal that is the run's stdin, as a person at the bench would"""
        (folder / 'test_it.py').write_text('import pytest\n\n' + source)
        if answers is None:
            return pytester.runpytest_subprocess('bench', '-rs', *args, timeout=120)
        typed, terminal = os.openpty()
        try:
            os.write(typed, answers.encode())
            return pytester.run(sys.executable, '-m', 'pytest', 'bench', '-rs', *args, stdin=terminal, timeout=120)
        finally:
            os.close(typed)
            os.close(terminal)
    return run


TESTS = '''@pytest.mark.radio
def test_one(radio_port):
    assert radio_port == 'COM6'

@pytest.mark.two_radios
def test_two(radio_port, radio2_port):
    assert (radio_port, radio2_port) == ('COM6', 'COM7')

@pytest.mark.radio
@pytest.mark.sdr
def test_radio_and_sdr(radio_port, sdr_device):
    assert sdr_device == '00001234'
'''


def test_nothing_named_skips_every_test_saying_what_to_give(bench):
    result = bench(TESTS)
    result.assert_outcomes(skipped=3)
    out = result.stdout.str()
    assert 'needs radio: give --radio PORT' in out
    assert 'needs two_radios: give --radio PORT --radio2 PORT' in out
    assert 'needs radio, sdr: give --radio PORT --sdr SERIAL' in out


def test_a_test_runs_once_all_its_devices_are_named(bench):
    bench(TESTS, '--radio', 'COM6').assert_outcomes(passed=1, skipped=2)
    bench(TESTS, '--radio', 'COM6', '--radio2', 'COM7', '--sdr', '00001234').assert_outcomes(passed=3)


def test_a_bench_test_without_a_device_marker_is_refused(bench):
    result = bench('def test_plain():\n    pass\n')
    assert result.ret != 0
    assert 'bench tests without a device marker' in result.stderr.str()


def test_a_misspelt_marker_is_refused(bench):
    result = bench('@pytest.mark.radios\ndef test_typo():\n    pass\n', '--radio', 'COM6')
    assert result.ret != 0
    assert 'markers not declared in pytest.ini: radios' in result.stderr.str()


def test_a_fixture_without_its_marker_fails(bench):
    result = bench('@pytest.mark.sdr\ndef test_wrong(sdr_device, radio_port):\n    pass\n',
                   '--sdr', '1', '--radio', 'X')
    result.assert_outcomes(errors=1)  # the fixture refuses: the test never runs
    assert 'uses radio_port without a radio or two_radios marker' in result.stdout.str()


@pytest.mark.parametrize('args, message', [
    (('--radio', 'COM6', '--radio2', 'COM6'), 'name the same port COM6'),
    (('--radio', ' '), '--radio is empty'),
])
def test_a_wrong_device_name_stops_the_run(bench, args, message):
    result = bench(TESTS, *args)
    assert result.ret != 0
    assert message in result.stderr.str()


SESSION = """seen = []

@pytest.mark.radio
def test_first(radio, tmp_path_factory):
    seen.append(radio)
    assert radio.port == 'COM6' and radio.homed == 1
    assert (tmp_path_factory.getbasetemp().parent / 'bench-radio.json').exists()

@pytest.mark.radio
def test_second(radio):
    assert radio is seen[0] and radio.homed == 2
"""


def test_a_radio_is_opened_once_a_session_and_its_snapshot_kept_while_it_runs(bench, pytester):
    bench(SESSION, '--radio', 'COM6').assert_outcomes(passed=2)
    assert list(pytester.path.rglob('bench-*')) == []


def test_a_session_that_leaves_the_stored_data_changed_fails_and_the_next_one_refuses(bench, pytester):
    result = bench('@pytest.mark.radio\ndef test_writes(radio):\n    radio.image[0x6000 + 0x4B + 36 + 1] ^= 0x04\n',
                   '--radio', 'COM6')
    result.assert_outcomes(passed=1, errors=1)
    out = result.stdout.str()
    assert 'left the stored data changed' in out and 'dual_watch_on: True -> False' in out
    assert 'sector 0x006000 changed' in out
    assert len(list(pytester.path.rglob('bench-radio.json'))) == 1
    again = bench(SESSION, '--radio', 'COM6')
    again.assert_outcomes(errors=2)
    assert 'is left from a bench run that stopped' in again.stdout.str()


TX = """import time

@pytest.mark.radio
@pytest.mark.transmits(144_100_000, seconds=0.5)
def test_keys(radio, ptt):
    with ptt(radio):
        assert radio.keyed
    assert radio.keys == [True, False]

@pytest.mark.radio
@pytest.mark.transmits(144_100_000, seconds=0.5)
def test_fails_while_keyed(radio, ptt):
    with ptt(radio):
        raise RuntimeError('a test that stops half way')

@pytest.mark.radio
@pytest.mark.transmits(144_100_000, seconds=0.1)
def test_holds_too_long(radio, ptt):
    with ptt(radio):
        time.sleep(0.3)

@pytest.mark.radio
@pytest.mark.transmits(146_520_000)
def test_wrong_frequency(radio, ptt):
    radio.keys.clear()
    try:
        with ptt(radio):
            pass
    finally:
        assert radio.keys == []

@pytest.mark.radio
def test_released(radio):
    assert not radio.keyed
"""
RF = ('--radio', 'COM6', '--rf-load', 'dummy', '--licence', 'amateur')


def test_a_transmitting_test_skips_until_the_bench_states_its_load_and_licence(bench):
    result = bench(TX, '--radio', 'COM6')
    result.assert_outcomes(passed=1, skipped=4)
    assert 'transmits 144.1000 MHz, low power, dummy load, at most 0.5 s: give --rf-load dummy --licence amateur' in \
        result.stdout.str()
    bench(TX, '--radio', 'COM6', '--rf-load', 'antenna', '--licence', 'amateur').assert_outcomes(passed=1, skipped=4)
    assert 'this bench has --rf-load antenna' in bench(TX, '--radio', 'COM6', '--rf-load', 'antenna', '--licence',
                                                       'amateur').stdout.str()


def test_ptt_keys_releases_however_the_test_ends_and_checks_frequency_and_time(bench):
    result = bench(TX, *RF)
    result.assert_outcomes(passed=2, failed=3)
    out = result.stdout.str()
    assert 'transmits: bench/test_it.py::test_keys: 144.1000 MHz, low power, dummy load, at most 0.5 s' in out
    assert 'a test that stops half way' in out
    assert 'the key was held 0.3 s; the test declares at most 0.1 s' in out
    assert 'the radio would transmit on 144.1000 MHz; the test declares 146.5200 MHz' in out


@pytest.mark.parametrize('source, message', [
    ('@pytest.mark.sdr\n@pytest.mark.transmits(144_100_000)\ndef test_x(sdr_device):\n    pass\n',
     'transmits without a radio or two_radios marker'),
    ('@pytest.mark.radio\n@pytest.mark.transmits(144.1)\ndef test_x(radio):\n    pass\n', 'freq_hz 144.1'),
    ('@pytest.mark.radio\n@pytest.mark.transmits(144_100_000, load="air")\ndef test_x(radio):\n    pass\n',
     "load 'dummy' or 'antenna'"),
])
def test_a_wrong_transmits_marker_stops_the_run(bench, source, message):
    result = bench(source, *RF, '--sdr', '1')
    assert result.ret != 0
    assert message in result.stderr.str()


def test_ptt_without_the_transmits_marker_fails(bench):
    result = bench('@pytest.mark.radio\ndef test_x(radio, ptt):\n    pass\n', *RF)
    result.assert_outcomes(errors=1)
    assert 'uses ptt without a transmits marker' in result.stdout.str()


ASKS = """@pytest.mark.manual
def test_green(ask):
    assert ask('Is the LED green?')

@pytest.mark.manual
def test_red(ask):
    assert not ask('Is the LED red?')
"""


def test_manual_tests_skip_without_a_terminal(bench):
    result = bench(ASKS, '--manual')
    result.assert_outcomes(skipped=2)
    assert 'no terminal to ask the person at the bench' in result.stdout.str()


@pytest.mark.skipif(not hasattr(os, 'openpty'), reason='no pseudo-terminals here (Windows): checked on Linux and macOS')
def test_ask_reads_the_answers_from_a_terminal_without_s(bench):
    """pytest captures stdin unless -s: ask() must reach the terminal anyway"""
    result = bench(ASKS, '--manual', answers='maybe\ny\nn\n')
    result.assert_outcomes(passed=2)
    assert 'Is the LED green? [y/n]' in result.stdout.str()


def test_ask_without_the_manual_marker_fails(bench):
    result = bench('@pytest.mark.radio\ndef test_wrong(radio_port, ask):\n    pass\n', '--radio', 'X', '--manual')
    result.assert_outcomes(errors=1)
    assert 'uses ask without a manual marker' in result.stdout.str()


DEVICE = re.compile(r'mark\.(radio|two_radios|sdr|manual|transmits)\b|'
                    r'\b(radio_port|radio2_port|sdr_device|bench_session)\b|def \w+\([^)]*\b(ask|ptt|radio|radio2)\b|'
                    r'^\s*(import serial|from serial|import radio\b|from radio import|import rtlsdr|from rtlsdr)', re.M)
# the gate itself, and self-tests that write device markers into the sources of their own small sessions
GATE = {ROOT / 'tests' / 'lib' / 'testlib' / 'devices.py', ROOT / 'tests' / 'selftest' / 'test_devices.py',
        ROOT / 'tests' / 'selftest' / 'test_markers.py'}


def test_nothing_in_tests_reaches_for_a_device():
    """a device marker, fixture or library in tests/ would put a test that needs hardware where CI runs it"""
    found = ['%s: %s' % (path.relative_to(ROOT).as_posix(), m.group(0).strip())
             for path in sorted((ROOT / 'tests').rglob('*.py')) if path not in GATE
             for m in DEVICE.finditer(path.read_text(encoding='utf-8'))]
    assert found == []


def test_require_all_never_asks_for_a_device():
    assert not set(HINTS) & {'radio', 'radio2', 'two_radios', 'sdr', 'manual', 'serial', 'pyserial'}
