"""tools/fonts/mkfont.py: a glyph that does not fit font_glyph_t (src/graphics/font.h) is refused"""
import sys

import pytest

from testlib import ROOT

sys.path.insert(0, str(ROOT / 'tools' / 'fonts'))
mkfont = pytest.importorskip('mkfont')  # needs Pillow


def test_fitting_glyph_and_none_pass():
    mkfont.check_glyph(0x41, (255, 255, -128, 127, 255, 0xFFFFFE))
    mkfont.check_glyph(0x42, (0, 0, 0, 0, 0, mkfont.GLYPH_NONE))


@pytest.mark.parametrize('glyph, field', [
    ((256, 1, 0, 0, 1, 0), 'width'),
    ((1, 1, -129, 0, 1, 0), 'x offset'),
    ((1, 1, 0, 128, 1, 0), 'y offset'),
    ((1, 1, 0, 0, 256, 0), 'advance'),
    ((1, 1, 0, 0, 1, 0xFFFFFF), 'bitmap offset'),
])
def test_oversize_field_refused(glyph, field):
    with pytest.raises(SystemExit, match=field):
        mkfont.check_glyph(0x41, glyph)
