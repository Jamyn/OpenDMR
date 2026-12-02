"""The bench gate (testlib/devices.py through bench/conftest.py), with fake device names: a bench test runs only when
its devices are named, is refused without a device marker, and its fixtures refuse a test without the marker. And
tests/ itself never reaches for a device: every test there must run in CI."""
import os
import re

import pytest

from testlib import HINTS, ROOT

INI = ('[pytest]\naddopts = -p no:cacheprovider\nmarkers =\n    radio: r\n    two_radios: t\n    sdr: s\n'
       '    manual: m\n')


@pytest.fixture
def bench(pytester, monkeypatch):
    """run(tests, *args): the real bench/conftest.py over bench/test_it.py in a scratch tree"""
    lib = str(ROOT / 'tests' / 'lib')
    for name in ('PYTEST_ADDOPTS', 'PYTEST_PLUGINS', 'OPENDMR_REQUIRE'):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv('PYTHONPATH', os.pathsep.join(p for p in (lib, os.environ.get('PYTHONPATH')) if p))
    pytester.makefile('.ini', pytest=INI)
    folder = pytester.mkdir('bench')
    (folder / 'conftest.py').write_text((ROOT / 'bench' / 'conftest.py').read_text())

    def run(source, *args):
        (folder / 'test_it.py').write_text('import pytest\n\n' + source)
        return pytester.runpytest_subprocess('bench', '-rs', *args, timeout=120)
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
    result = bench('@pytest.mark.sdr\ndef test_wrong(sdr_device, radio_port):\n    pass\n', '--sdr', '1', '--radio', 'X')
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


def test_manual_tests_skip_without_a_terminal(bench):
    result = bench('@pytest.mark.manual\ndef test_ask():\n    pass\n', '--manual')
    result.assert_outcomes(skipped=1)
    assert 'no terminal to ask the person at the bench' in result.stdout.str()


DEVICE = re.compile(r'mark\.(radio|two_radios|sdr|manual)\b|\b(radio_port|radio2_port|sdr_device)\b|'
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
