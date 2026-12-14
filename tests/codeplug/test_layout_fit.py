"""src/ui/widgets/layout_fit.c: the auto layout (#551) gives the heights of the design note's cases (the channel screen
with and without recent callers, one to three lines of chips; the VFO screen). The C test is
tools/layout/test_layout_fit.c"""
from testlib.cc import CProgram

LAYOUT = CProgram('layout_fit', sources=('tools/layout/test_layout_fit.c',), includes=('src/ui/widgets',))


def test_layout_fit(check_c):
    check_c(LAYOUT)
