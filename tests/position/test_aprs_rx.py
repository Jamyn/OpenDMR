"""APRS received (#381). The firmware's packet parser (src/services/aprs_parse.c) on the frames that
tools/aprs/aprs_parse_check.py makes from APRS 1.0.1, and its AFSK demodulator (aprs_demod.c) on the frames of
tools/aprs/afsk_c_check.py (tools/aprs/afsk_demod.py's signal at three tilts and three SNRs). tools/aprs/c's programs
are built as every test's here (warnings as errors, the sanitizers where the compiler has them), not with the scripts'
own gcc. The parser under fault injection and with positions past the ends: tests/position/aprs_parse_fault_test.c."""
import importlib.util
import subprocess

import pytest

from testlib import ROOT, need_module
from testlib.cc import CProgram, build_c
from testlib.known_fault import fault, plain, run

PARSE = CProgram('aprs_parse_pc', sources=('tools/aprs/c/aprs_parse_pc.c', 'src/services/aprs_parse.c'),
                 includes=('src/services',))
# aprs_demod.c aprs_demod_samples() shifts negative samples left: undefined in ISO C, defined by GCC, which builds the
# firmware (tests/dmrsoft/test_dmr_soft.py has it too)
DEMOD = CProgram('aprs_demod_pc', sources=('tools/aprs/c/aprs_demod_pc.c', 'src/services/aprs_demod.c'),
                 includes=('src/services',), flags=('-fno-sanitize=shift-base',))
FAULTS = CProgram('aprs_parse_faults', sources=('tests/position/aprs_parse_fault_test.c', 'src/services/aprs_parse.c',
                                                'tests/lib/c/scenario.c'),
                  includes=('tests/lib/c', 'src/services'))


def tool(name):
    """a module of tools/aprs, loaded from its file (the folder is not put on sys.path)"""
    spec = importlib.util.spec_from_file_location('aprs_tool_' + name, str(ROOT / 'tools' / 'aprs' / (name + '.py')))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_aprs_parse(compiler, tmp_path):
    """aprs_parse_check.py's cases: call, position within 200 micro degrees, symbol and text, or '-' (not kept)"""
    cases = tool('aprs_parse_check').cases()
    exe = build_c(compiler, PARSE, tmp_path)
    r = subprocess.run([str(exe)], input=''.join(f.hex() + '\n' for f, _ in cases).encode(), env=compiler.env,
                       capture_output=True, timeout=60)
    assert r.returncode == 0, r.stderr.decode(errors='replace')
    lines = r.stdout.decode('utf-8').splitlines()
    assert len(lines) == len(cases)
    wrong = []
    for (frame, want), line in zip(cases, lines):
        if want is None:
            good = line == '-'
        else:
            parts = line.split('|', 4)
            good = (len(parts) == 5 and parts[0] == want[0] and abs(int(parts[1]) - want[1]) <= 200 and
                    abs(int(parts[2]) - want[2]) <= 200 and parts[3] == want[3] and parts[4] == want[4])
        if not good:
            wrong.append('%s: %s, expected %s' % (frame.hex(), line, want))
    assert not wrong, '\n'.join(wrong)


@pytest.fixture(scope='module')
def demod(compiler, tmp_path_factory):
    need_module('numpy')
    return tool('afsk_demod'), build_c(compiler, DEMOD, tmp_path_factory.mktemp('aprs_demod'))


@pytest.mark.parametrize('tilt', (-6, 0, 6))
@pytest.mark.parametrize('snr', (20, 12, 8))
def test_afsk_demod(compiler, demod, tmp_path, tilt, snr):
    """one frame, tilted (the radio's de-emphasis) and in noise, decoded once and whole (afsk_c_check.py)"""
    import numpy as np
    model, exe = demod
    info = '!4339.19N/07923.03W>OpenDMR RX test'
    rng = np.random.default_rng(1 + (tilt + 6) * 100 + snr)
    sig = model.afsk(model.frame_bits(info), tilt)
    sig = np.concatenate([np.zeros(800), sig, np.zeros(800)])
    noise = rng.normal(0, np.sqrt(np.mean(sig ** 2)) / 10 ** (snr / 20), len(sig))
    raw = tmp_path / 'samples.raw'  # a file: stdin is text mode on Windows
    raw.write_bytes(np.clip((sig + noise + 0.3) * 8000, -32768, 32767).astype('<i2').tobytes())
    r = subprocess.run([str(exe), str(raw)], env=compiler.env, capture_output=True, timeout=60)
    assert r.returncode == 0, r.stderr.decode(errors='replace')
    frames = [bytes.fromhex(line) for line in r.stdout.decode().split()]
    assert len(frames) == 1 and model.ax25_text(frames[0]).endswith(info), \
        '%s: %s' % (r.stderr.decode().strip(), [model.ax25_text(f) for f in frames])


PARSE_FAULTS = (
    fault('past_the_ends', "aprs_parse.c position() and mic_e(): the degrees and minutes are not checked against "
                           "90 / 180 and 60 (only a Mic-E longitude's degrees are), and the largest compressed values "
                           "decode past the ends: a station 'heard' past a pole or the date line, or 75 minutes "
                           "taken as 1 degree 15",
          "uncompressed 91 30' N", "uncompressed 181 30' W", "Mic-E 91 30' N", 'compressed past the ends',
          "uncompressed 45 75' N"),
)


@pytest.mark.parametrize('scenario, checks', plain(('injection',)) + list(PARSE_FAULTS))
def test_aprs_parse_faults(check_c, scenario, checks):
    run(check_c, FAULTS, scenario, checks)
