"""The bench tests' gate (bench/conftest.py loads it): a test that needs hardware or a person carries a marker and runs
only when what it needs is named on the command line; otherwise it is skipped, saying what to give. CI runs tests/
only and never names a device (OPENDMR_REQUIRE=all covers the compiler, Python modules and submodules, never devices).

  marker       runs with                          fixture it may use
  radio        --radio PORT                       radio (tools/debug/radio.py), or radio_port: one radio
  two_radios   --radio PORT --radio2 PORT         radio and radio2, or radio_port and radio2_port: two radios
  sdr          --sdr SERIAL                       sdr_device: a receive-only RTL-SDR
  manual       --manual                           ask: the person at the bench answers y or n (skips without a
                                                  terminal, so --manual given by mistake cannot hang a run)

Each radio is opened once a session, at the home screen before each test. Before its first test its stored data is
read (tools/debug/snapshot.py, about 30 s) and kept beside the session's temporary folder; after the last test it is
read again, and the session fails if anything changed. A test that writes must put back what it wrote.

A test that keys a transmitter also carries transmits(freq_hz, power='low', load='dummy', licence='amateur',
seconds=10) and keys through the ptt fixture. It runs only when the bench states the same load and licence
(--rf-load dummy --licence amateur); ptt refuses a radio set to another frequency, releases the key however the test
ends, and fails a test that held it longer than `seconds`. The run's header lists every transmission.

A test with several markers needs all of them. A bench test without any of them is refused (it belongs in tests/), and
so is a fixture used without its marker. tests/selftest/test_devices.py checks this, and that nothing in tests/ reaches
for a device.
"""
import json
import sys
import time
from contextlib import contextmanager
from pathlib import Path

import pytest

from testlib import ROOT, check_markers

TOOLS = ROOT / 'tools' / 'debug'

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
    group.addoption('--rf-load', choices=('dummy', 'antenna'), help='what the transmitters feed, for transmits tests')
    group.addoption('--licence', metavar='CLASS', help="the operator's licence, for transmits tests (amateur)")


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
        raise pytest.UsageError('--radio and --radio2 name the same port %s: two radios need two cables'
                                % given['radio'])
    if config.getoption('manual'):
        given['manual'] = True
    return given


def wanted(item):
    """the device markers a test carries, in NEEDS order"""
    return [m for m in NEEDS if item.get_closest_marker(m) is not None]


def _transmits(freq_hz, power='low', load='dummy', licence='amateur', seconds=10):
    if not (isinstance(freq_hz, int) and 100000000 <= freq_hz <= 1000000000):
        raise ValueError('freq_hz %r: a frequency in Hz' % (freq_hz,))
    if power not in ('low', 'high') or load not in ('dummy', 'antenna'):
        raise ValueError("power is 'low' or 'high', load 'dummy' or 'antenna'")
    if not (isinstance(seconds, (int, float)) and seconds > 0):
        raise ValueError('seconds %r: the longest key-down' % (seconds,))
    return {'freq_hz': freq_hz, 'power': power, 'load': load, 'licence': licence, 'seconds': seconds}


def transmission(item):
    """the transmits marker's conditions, or None; a malformed one stops the run"""
    marker = item.get_closest_marker('transmits')
    if marker is None:
        return None
    try:
        return _transmits(*marker.args, **marker.kwargs)
    except (TypeError, ValueError) as e:
        raise pytest.UsageError("%s: transmits(freq_hz, power='low', load='dummy', licence='amateur', seconds=10): %s"
                                % (item.nodeid, e))


def mhz(hz):
    return '%.4f MHz' % (hz / 1e6)


def describe(rf):
    return '%s, %s power, %s load, at most %g s' % (mhz(rf['freq_hz']), rf['power'], rf['load'], rf['seconds'])


def _refusal(rf, config):
    load, licence = config.getoption('rf_load'), config.getoption('licence')
    if load is None or not licence:
        return 'transmits %s: give --rf-load %s --licence %s' % (describe(rf), rf['load'], rf['licence'])
    if load != rf['load']:
        return 'transmits into a %s load; this bench has --rf-load %s' % (rf['load'], load)
    if licence.strip() != rf['licence']:
        return 'transmits under a %s licence; this bench has --licence %s' % (rf['licence'], licence.strip())
    return None


def transmit_lines(items):
    """the run header's list of what will be transmitted"""
    lines = ['transmits: %s: %s' % (item.nodeid, describe(transmission(item))) for item in items
             if item.get_closest_marker('transmits') is not None and item.get_closest_marker('skip') is None]
    return lines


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
        rf = transmission(item)
        if rf is not None and not ({'radio', 'two_radios'} & set(markers)):
            raise pytest.UsageError('%s transmits without a radio or two_radios marker' % item.nodeid)
        if missing:
            item.add_marker(pytest.mark.skip(reason='needs %s: give %s' % (
                ', '.join(markers), ' '.join(HOW[n] for n in missing))))
        elif rf is not None and _refusal(rf, config):
            item.add_marker(pytest.mark.skip(reason=_refusal(rf, config)))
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


def tool(name):
    """a module of tools/debug, imported only when a bench test runs: collecting tests/ never needs pyserial"""
    if str(TOOLS) not in sys.path:
        sys.path.insert(0, str(TOOLS))
    return __import__(name)


def open_radio(port):
    return tool('radio').Radio(port)


def read_snapshot(radio):
    """(snapshot, bytes) of the radio's stored data, through the session's own cable"""
    return tool('snapshot').snapshot(radio.port)


class Bench:
    """the radios of a session, by role: opened once, their stored data compared before the first test and after
    the last"""

    def __init__(self, keep):
        self.keep, self.radios = Path(keep), {}

    def files(self, role):
        return self.keep / ('bench-%s.json' % role), self.keep / ('bench-%s.json.bin' % role)

    def radio(self, role, port):
        if role not in self.radios:
            saved, image_file = self.files(role)
            if saved.exists():
                pytest.fail('%s is left from a bench run that stopped: check the radio against it '
                            '(python3 tools/debug/snapshot.py %s check %s), put it back, then delete the file'
                            % (saved, port, saved), pytrace=False)
            radio = open_radio(port)
            snap, image = read_snapshot(radio)
            saved.write_text(json.dumps(snap, indent=1))
            image_file.write_bytes(image)
            self.radios[role] = (radio, port, snap)
        return self.radios[role][0]

    def finish(self):
        changed = []
        for role, (radio, port, before) in self.radios.items():
            try:
                after, _ = read_snapshot(radio)
            finally:
                radio.close()
            lines = tool('snapshot').diff(before, after)
            if lines:
                changed.append('%s (%s), saved as %s:\n  %s' % (role, port, self.files(role)[0], '\n  '.join(lines)))
            else:
                for path in self.files(role):
                    path.unlink()
        if changed:
            pytest.fail('the bench tests left the stored data changed:\n' + '\n'.join(changed), pytrace=False)


@pytest.fixture(scope='session')
def bench_session(tmp_path_factory):
    """beside basetemp, not in it: a session that stops keeps its snapshot for the next run to find"""
    bench = Bench(tmp_path_factory.getbasetemp().parent)
    yield bench
    bench.finish()


@pytest.fixture
def radio(request, bench_session):
    """the radio under test (tools/debug/radio.py Radio), at the home screen, for a test marked radio or two_radios"""
    found = bench_session.radio('radio', _named(request, ('radio', 'two_radios'), 'radio'))
    found.home()
    return found


@pytest.fixture
def radio2(request, bench_session):
    """the second radio, at the home screen, for a test marked two_radios"""
    found = bench_session.radio('radio2', _named(request, ('two_radios',), 'radio2'))
    found.home()
    return found


@pytest.fixture
def ptt(request):
    """with ptt(radio): the radio transmits, for a test marked transmits. Refused when the radio is set to another
    frequency than the marker's; the key is released however the block ends, and the test fails if it was held
    longer than the marker's seconds (checked on release: the radio's own time-out timer is the hard limit). The power
    is recorded, not checked: a channel's 0 means the settings' level, and a VFO has none."""
    _need(request, ('transmits',))
    rf = transmission(request.node)
    keyed = []

    @contextmanager
    def ptt(radio):
        on = int(radio.state()['tx']) * 10  # 10 Hz units
        if on != rf['freq_hz']:
            pytest.fail('the radio would transmit on %s; the test declares %s' % (mhz(on), mhz(rf['freq_hz'])),
                        pytrace=False)
        keyed.append(radio)
        began = time.time()
        radio.ptt(True)
        try:
            radio.wait(lambda s: s['transmitting'] == '1')
            yield radio
        finally:
            radio.ptt(False)
            keyed.remove(radio)
            held = time.time() - began
            request.node.user_properties.append(('transmitted', '%s for %.1f s' % (describe(rf), held)))
            radio.wait(lambda s: s['transmitting'] == '0')
        if held > rf['seconds']:
            pytest.fail('the key was held %.1f s; the test declares at most %g s' % (held, rf['seconds']),
                        pytrace=False)
    yield ptt
    for radio in keyed:  # a release that failed above: once more
        radio.ptt(False)
