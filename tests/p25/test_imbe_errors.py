"""The p25 submodule's IMBE decoder on speech with bit errors (tests/p25/imbe_errtest.c): speech through its encoder,
144-bit frames with errors put in (independent bit errors, and bursts), its decoder, and the result against the same
decoder on the error-free frames: the share of frames muted or repeated, and the log-spectral distance (LSD) over the
frames that are neither. TIA-102.BABA's error handling (repeat a damaged frame, mute after several, smooth) keeps
the speech near the error-free decode; a decoder that plays every damaged frame as it came does not.

The speech is the THCHS-30 clips in the vocoder submodule (16 kHz), brought to 8 kHz here; nothing is added to the
repository and the program writes only under pytest's temporary folder."""
import importlib.util
import re
import wave

import pytest

from testlib import ROOT, need_module, need_path
from testlib.cc import BuildError, CProgram, build_c, build_failed, run_c

if importlib.util.find_spec('numpy') is not None:
    import numpy as np  # (missing, the speech fixture's need_module says so at each test)

BUILD_SH = ROOT / 'p25' / 'c' / 'build.sh'
DEC = ROOT / 'p25' / 'c' / 'imbe' / 'imbe_dec.c'
CLIPS = ('D13_750.wav', 'D4_750.wav', 'D7_750.wav')  # three talkers, 9 to 10 s each
SPEECH = ROOT / 'vocoder' / 'data' / 'thchs30'
SEEDS = (1, 2, 3)
# as tests/modules/test_p25.py, and the encoder shifts negative values left (two's complement, as GCC defines it)
FLAGS = ('-std=c11', '-Wno-unused-function', '-fno-sanitize=shift-base')


def merged():
    """True once the p25 submodule has TIA-102.BABA's error handling (va3bpf/p25-core, its decoder's ER_MUTE)"""
    return DEC.exists() and 'ER_MUTE' in DEC.read_text()


def imbe_sources():
    m = re.search(r'^IMBE="([^"]+)"', BUILD_SH.read_text(), re.MULTILINE)
    if not m:
        pytest.fail('p25/c/build.sh has no IMBE="..." source list: update tests/p25/test_imbe_errors.py',
                    pytrace=False)
    return tuple('p25/' + f for f in m.group(1).split())



# per scenario, the most each column of imbe_errtest's table may be, for the speech above
LIMITS = {
    'iid3': {'rep': 2.0, 'lsd': 3.6},
    'iid5': {'muted': 1.0, 'rep': 6.0, 'lsd': 5.5},
    'burst': {'muted': 1.0, 'rep': 8.0, 'lsd': 4.5},
}
COLUMNS = ('frames', 'muted', 'rep', 'bits', 'lsd', 'garbled', 'scored')  # the table's, after the row's name


def to_8k(path):
    """a 16 kHz 16 bit mono WAV as 8 kHz samples: a windowed-sinc low pass at 3.6 kHz, then every second sample"""
    with wave.open(str(path), 'rb') as w:
        assert (w.getnchannels(), w.getsampwidth(), w.getframerate()) == (1, 2, 16000), path
        x = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(float)
    n = np.arange(-40, 41)
    h = np.sinc(2 * 3600 / 16000 * n) * np.hamming(81)
    h /= h.sum()
    y = np.convolve(x, h)[40:40 + len(x)][::2]
    return np.clip(np.round(y), -32768, 32767).astype('<i2')


@pytest.fixture(scope='module')
def speech(tmp_path_factory):
    need_module('numpy')
    for clip in CLIPS:
        need_path(SPEECH / clip, 'vocoder', 'the vocoder submodule is not checked out')
    path = tmp_path_factory.mktemp('speech') / 'speech.raw'
    pcm = np.concatenate([to_8k(SPEECH / clip) for clip in CLIPS])
    assert len(pcm) > 8000 * 10
    path.write_bytes(pcm.tobytes())
    return path


@pytest.fixture(scope='module')
def run(compiler, speech, tmp_path_factory):
    """run(seed) -> {scenario: {column: value}} from imbe_errtest's table, its WAVs in a temporary folder"""
    need_path(BUILD_SH, 'p25', 'the p25 submodule is not checked out')
    prog = CProgram('imbe_errtest', sources=('tests/p25/imbe_errtest.c', *imbe_sources()), includes=('p25/c/imbe',),
                    flags=FLAGS)
    try:
        exe = build_c(compiler, prog, tmp_path_factory.mktemp('imbe_errtest'))
    except BuildError as e:
        build_failed(e, prog.name)
    tables = {}

    def table(seed):
        if seed not in tables:
            out = tmp_path_factory.mktemp('imbe_err_%d' % seed)
            r = run_c(compiler, exe, args=[str(speech), str(out / 'out'), str(seed)])
            if r.returncode:  # not an assert: a failed run is no expected failure of the limits
                pytest.fail('imbe_errtest exit %d\n%s' % (r.returncode, (r.stdout + r.stderr)[-3000:]), pytrace=False)
            rows = {}
            for line in r.stdout.splitlines()[1:]:  # the first is the column names
                name, *values = line.split()
                assert len(values) == len(COLUMNS), line
                rows[name] = dict(zip(COLUMNS, map(float, values)))
            assert set(rows) == {'clean', 'floor', 'iid1', 'iid2', 'iid3', 'iid5', 'burst'}, r.stdout
            tables[seed] = rows
        return tables[seed]
    return table


@pytest.mark.parametrize('seed', SEEDS)
def test_clean_frames_decode_exactly(run, seed):
    """no errors in: nothing muted or repeated and the same samples as the reference"""
    clean = run(seed)['clean']
    assert (clean['lsd'], clean['rep'], clean['muted']) == (0.0, 0.0, 0.0), clean


@pytest.mark.xfail(not merged(), strict=True, raises=AssertionError,
                   reason='va3bpf/p25-core: the IMBE decoder does not have TIA-102.BABA error handling merged yet')
@pytest.mark.parametrize('seed', SEEDS)
@pytest.mark.parametrize('scenario', sorted(LIMITS))
def test_bit_errors(run, seed, scenario):
    """3 % and 5 % independent bit errors and bursts: frames muted and repeated, and the speech's distance from the
    error-free decode, each within its limit"""
    row = run(seed)[scenario]
    for column, limit in LIMITS[scenario].items():
        assert row[column] <= limit, '%s %s is %g, limit %g: %s' % (scenario, column, row[column], limit, row)
