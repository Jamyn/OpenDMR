"""The bench tests' gate (bench/conftest.py loads it): a test that needs hardware or a person carries a marker and runs
only when what it needs is named on the command line; otherwise it is skipped, saying what to give. CI runs tests/
only and never names a device (OPENDMR_REQUIRE=all covers the compiler, Python modules and submodules, never devices).

  marker       runs with                          fixture it may use
  radio        --radio PORT                       radio_port: one radio on its programming cable
  two_radios   --radio PORT --radio2 PORT         radio_port, radio2_port: two radios, each on its own cable
  sdr          --sdr SERIAL                       sdr_device: a receive-only RTL-SDR
  manual       --manual                           ask: the person at the bench answers y or n (skips without a
                                                  terminal, so --manual given by mistake cannot hang a run)

A test with several markers needs all of them. A bench test without any of them is refused (it belongs in tests/), and
so is a fixture used without its marker. tests/selftest/test_devices.py checks this, and that nothing in tests/ reaches
for a device.
"""
import sys
from contextlib import contextmanager
from pathlib import Path

import pytest

from testlib import check_markers

# marker: the options it needs
NEEDS = {
    'radio': ('radio',),
    'two_radios': ('radio', 'radio2'),
    'sdr': ('sdr',),
    'manual': ('manual',),
}
HOW = {'radio': '--radio PORT', 'radio2': '--radio2 PORT', 'sdr': '--sdr SERIAL', 'manual': '--manual'}


def addoption(parser):
    group = parser.getgroup('bench', 'the devices the bench/ tests may use')
    group.addoption('--radio', metavar='PORT', help='the radio under test: its programming cable (COM6, /dev/ttyUSB0)')
    group.addoption('--radio2', metavar='PORT', help="the second radio's cable, for two_radios tests")
    group.addoption('--sdr', metavar='SERIAL', help='a receive-only RTL-SDR, by its serial (rtl_test lists it)')
    group.addoption('--manual', action='store_true', help='a person is at the bench: run the attended tests')


def named(config):
    """the options given: {'radio': 'COM6', 'manual': True, ...}; an empty or repeated device stops the run"""
    given = {}
    for name in ('radio', 'radio2', 'sdr'):
        value = config.getoption(name)
        if value is None:
            continue
        if not value.strip():
            raise pytest.UsageError('--%s is empty: name the device' % name)
        given[name] = value.strip()
    if given.get('radio2') and given.get('radio2') == given.get('radio'):
        raise pytest.UsageError('--radio and --radio2 name the same port %s: two radios need two cables' % given['radio'])
    if config.getoption('manual'):
        given['manual'] = True
    return given


def wanted(item):
    """the device markers a test carries, in NEEDS order"""
    return [m for m in NEEDS if item.get_closest_marker(m) is not None]


def gate(config, items, root):
    """refuse a test under `root` (bench/) without a device marker; skip one whose devices were not named"""
    check_markers(items)
    root = Path(root).resolve()
    given = named(config)
    unmarked = []
    for item in items:
        if root not in Path(item.path).resolve().parents:
            continue
        markers = wanted(item)
        if not markers:
            unmarked.append(item.nodeid)
            continue
        missing = [n for m in markers for n in NEEDS[m] if n not in given]
        missing = [n for i, n in enumerate(missing) if n not in missing[:i]]
        if missing:
            item.add_marker(pytest.mark.skip(reason='needs %s: give %s' % (
                ', '.join(markers), ' '.join(HOW[n] for n in missing))))
    if unmarked:
        raise pytest.UsageError('bench tests without a device marker (radio, two_radios, sdr, manual), which belong in '
                                'tests/: %s' % ', '.join(unmarked))


def _need(request, markers):
    if not any(request.node.get_closest_marker(m) is not None for m in markers):
        pytest.fail('%s uses %s without a %s marker: it would run where no device is named'
                    % (request.node.nodeid, request.fixturename, ' or '.join(markers)), pytrace=False)


def _named(request, markers, name):
    _need(request, markers)
    return request.config.getoption(name).strip()


@contextmanager
def _terminal(config):
    """pytest's capture suspended, stdin included, as its debugger does (a captured stdin is never a terminal):
    True when a person can answer"""
    capture = config.pluginmanager.getplugin('capturemanager')
    if capture is not None:
        capture.suspend(in_=True)
    try:
        yield sys.stdin is not None and sys.stdin.isatty()
    finally:
        if capture is not None:
            capture.resume()


@pytest.fixture
def radio_port(request):
    """the port of the radio a test marked radio (or two_radios) drives"""
    return _named(request, ('radio', 'two_radios'), 'radio')


@pytest.fixture
def radio2_port(request):
    """the second radio's port, for a test marked two_radios"""
    return _named(request, ('two_radios',), 'radio2')


@pytest.fixture
def sdr_device(request):
    """the RTL-SDR's serial, for a test marked sdr"""
    return _named(request, ('sdr',), 'sdr')


@pytest.fixture
def ask(request):
    """ask(question): True when the person at the bench answers y, for a test marked manual; the test skips
    without a terminal, and the question and answer go in the report (user_properties)"""
    _need(request, ('manual',))

    def ask(question):
        with _terminal(request.config) as terminal:
            if not terminal:
                pytest.skip('manual: no terminal to ask the person at the bench')
            answer = ''
            while answer not in ('y', 'n'):
                try:
                    answer = input('\n%s [y/n] ' % question).strip().lower()[:1]
                except EOFError:
                    pytest.fail('no answer to: %s' % question, pytrace=False)
        request.node.user_properties.append(('asked', '%s %s' % (question, answer)))
        return answer == 'y'
    return ask
