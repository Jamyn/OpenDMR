"""The p25 submodule's IMBE codec built without -fno-sanitize=shift-base (tests/p25/imbe_shift_test.c): its
fixed-point scaling must not shift negative values left, which C11 leaves undefined. On p25-core a74450d the encode
scenario reaches 16 such lines in the analysis, quantizer and decoder, and decode the decoder's 4, on random parameter
frames. Other inputs may reach lines these do not."""
import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram
from testlib.known_fault import KnownFault, sanitized

IMBE = ('imbe_ana.c', 'imbe_ana_tables.c', 'imbe_dec.c', 'imbe_enc.c', 'imbe_frame.c', 'imbe_parms.c',
        'imbe_tables.c')
PROG = CProgram('imbe_shift', sources=('tests/p25/imbe_shift_test.c',) + tuple('p25/c/imbe/' + f for f in IMBE),
                includes=('p25/c/imbe',), flags=('-std=c11', '-Wno-unused-function'))

# va3bpf/p25-core: the fix is Jamyn/p25-core fix/imbe-signed-shifts; flip to plain runs when it merges
FAULT = ("va3bpf/p25-core imbe_ana.c, imbe_enc.c, imbe_dec.c: signed fixed-point values scaled with a left shift, "
         "negative ones included (undefined behaviour, caught by UBSan)")


@pytest.fixture(autouse=True)
def _p25():
    need_path(ROOT / 'p25' / 'c' / 'imbe' / 'imbe_ana.c', 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('scenario', ('encode', 'decode'))
def test_imbe_shifts(check_c, compiler, request, scenario):
    if compiler.sanitize:  # without the sanitizer the shifts wrap unseen
        request.applymarker(pytest.mark.xfail(strict=True, raises=KnownFault, reason=FAULT))
        sanitized(check_c, PROG, (scenario,), r'imbe_(ana|enc|dec)\.c:\d+:\d+: runtime error: left shift of '
                  r'negative value')
        return
    check_c(PROG, args=(scenario,))
