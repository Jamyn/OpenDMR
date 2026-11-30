"""The p25 submodule's own tests (va3bpf/p25-core: the IMBE vocoder and the P25 frames and error correction), built
from the source lists in p25/c/build.sh so a file the submodule adds is built here too; nothing is written into it"""
import re

import pytest

from testlib import ROOT, need_path
from testlib.cc import CProgram

BUILD_SH = ROOT / 'p25' / 'c' / 'build.sh'
FLAGS = ('-std=c11',  # as p25/c/build.sh
         '-Wno-unused-function')  # clang: p25/c/imbe/imbe_ana.c:85 and :95
NAMES = ('p25_fec', 'p25_frame', 'imbe')


def build_sh_sources(name):
    """the files of build.sh's NAME="c/... c/..." line, from the root; a missing line fails (the build changed)"""
    m = re.search(r'^%s="([^"]+)"' % name, BUILD_SH.read_text(), re.MULTILINE)
    if not m:
        pytest.fail('p25/c/build.sh has no %s="..." source list: update tests/modules/test_p25.py' % name,
                    pytrace=False)
    return tuple('p25/' + f for f in m.group(1).split())


def program(name):
    imbe = build_sh_sources('IMBE')
    if name == 'imbe':
        return CProgram('imbe', sources=('p25/c/test/imbe_test.c', *imbe), includes=('p25/c/imbe',), flags=FLAGS)
    return CProgram(name, sources=('p25/c/test/%s_test.c' % name, *build_sh_sources('P25'), *imbe),
                    includes=('p25/c/imbe', 'p25/c/p25'), flags=FLAGS)


@pytest.fixture(autouse=True, scope='module')
def p25_checked_out():
    need_path(BUILD_SH, 'p25', 'the p25 submodule is not checked out')


@pytest.mark.parametrize('name', NAMES)
def test_p25(check_c, name):
    check_c(program(name))
