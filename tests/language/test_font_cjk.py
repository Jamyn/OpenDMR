"""The font files in the flash (src/graphics/font_cjk.c) built here with the font tool's own code (tools/fonts/
mkfont_pack.py: its compress(), write_file() and GB2312 table; its glyph drawing needs Pillow and the TTF, so the
levels come from here): each glyph found at the size the docstring gives, drawn level for level, the caches, the
preferred file, the GB2312 names against Python's codec, and damaged or cut files and directories refused or drawn
inside their box. tests/language/font_cjk_test.c runs the script each test writes."""
import ast
import os
import random
import struct
import zlib

import pytest

from testlib import ROOT
from testlib.cc import CProgram
from testlib.known_fault import KnownFault, run as run_known

FONT_CJK = CProgram('font_cjk', sources=('tests/language/font_cjk_test.c', 'src/graphics/font_cjk.c'),
                    includes=('src/graphics', 'src/drivers', 'src/services', 'src/hal', 'src/config'))

# src/graphics/font_cjk.h, docs/i18n.en.md 4
DIRECTORY = 0x2A0000
FONTS = 0x2A1000
FONTS_END = 0x68C000


def _tool():
    """compress(), gb2312_table() and write_file() of the font tool, without its Pillow import"""
    path = ROOT / 'tools' / 'fonts' / 'mkfont_pack.py'
    tree = ast.parse(path.read_text(encoding='utf-8'))
    keep = [n for n in tree.body if (isinstance(n, ast.FunctionDef) and n.name in
                                     ('compress', 'gb2312_table', 'write_file')) or
            (isinstance(n, ast.Assign) and any(getattr(t, 'id', '') in ('HEADER_SIZE', 'MAGIC') for t in n.targets))]
    ns = {'os': os, 'struct': struct, 'zlib': zlib, 'print': lambda *a: None}
    exec(compile(ast.Module(body=keep, type_ignores=[]), str(path), 'exec'), ns)  # noqa: S102 (the repository's tool)
    return ns


TOOL = _tool()
HEADER = TOOL['HEADER_SIZE']


class Glyph:
    def __init__(self, w, h, x0, top, advance, levels):
        assert len(levels) == w * h
        self.w, self.h, self.x0, self.top, self.advance, self.levels = w, h, x0, top, advance, levels

    def hex(self):
        return ''.join('%x' % v for v in self.levels) or '='


def strokes(w, h, seed):
    """a Han-like glyph: solid strokes (runs of 15), empty space (runs of 0) and anti-aliased edges"""
    rng = random.Random(seed)
    px = [[0] * w for _ in range(h)]
    for _ in range(4):
        if rng.random() < 0.5:
            y, x0, x1 = rng.randrange(h), rng.randrange(w // 2), rng.randrange(w // 2, w)
            for x in range(x0, x1):
                px[y][x] = 15
                if y + 1 < h:
                    px[y + 1][x] = max(px[y + 1][x], rng.choice((3, 7, 11)))
        else:
            x, y0, y1 = rng.randrange(w), rng.randrange(h // 2), rng.randrange(h // 2, h)
            for y in range(y0, y1):
                px[y][x] = 15
                if x + 1 < w:
                    px[y][x + 1] = max(px[y][x + 1], rng.choice((2, 9, 13)))
    return [v for row in px for v in row]


def noise(w, h, seed):
    """levels 1 - 14 everywhere: literal runs only, cut at 128"""
    rng = random.Random(seed)
    return [rng.randrange(1, 15) for _ in range(w * h)]


def blank_then(w, h, seed):
    """long runs of 0 and of 15 (cut at 64), then strokes"""
    return [0] * (w * 4) + [15] * (w * 3) + strokes(w, h - 7, seed)


def font_body(glyphs):
    """one font as the docstring has it: codes (sorted, padded to 4), 8 byte records, the bitmaps (compress())"""
    codes = sorted(glyphs)
    data = struct.pack('<%dH' % len(codes), *codes)
    data += b'\0' * (-len(data) % 4)
    start = len(data) + 8 * len(codes)
    records, bitmaps = bytearray(), bytearray()
    for c in codes:
        g = glyphs[c]
        offset = len(bitmaps)
        bitmaps += TOOL['compress'](g.levels) if g.levels else b''
        records += struct.pack('<I', start + offset)[:3] + struct.pack('<BBbbB', g.w, g.h, g.x0, g.top, g.advance)
    return data + records + bitmaps


def font_file(tmp_path, name, fonts, table=True, language=''):
    """the file write_file() makes: fonts [(size, bold, {code: Glyph})]; table: the GB2312 table, else none"""
    body, entries = bytearray(), []
    for size, bold, glyphs in fonts:
        data = font_body(glyphs)
        entries.append((HEADER + len(body), len(glyphs), size, bold))
        body += data
        body += bytes(-len(body) % 4)
    TOOL['BUILD'] = str(tmp_path)
    TOOL['write_file'](name + '.bin', name, language, body, entries, TOOL['gb2312_table']() if table else [])
    data = bytearray((tmp_path / (name + '.bin')).read_bytes())
    if not table:
        data[36:40] = bytes(4)  # "0: no table"
    return data


def directory(files, count=None):
    """the font directory sector and the files after it: [(name, address, data)]"""
    d = bytearray(b'DM32FDIR') + struct.pack('<B3x', len(files) if count is None else count)
    for name, address, data in files:
        d += name.encode('ascii').ljust(8, b'\0')[:8] + struct.pack('<III', address, len(data),
                                                                    zlib.crc32(bytes(data)) & 0xFFFFFFFF)
    return [(DIRECTORY, bytes(d))] + [(address, bytes(data)) for _, address, data in files]


def image(tmp_path, name, pieces):
    path = tmp_path / (name + '.img')
    with open(path, 'wb') as f:
        for address, data in pieces:
            f.write(struct.pack('<II', address, len(data)) + data)
    return 'load %s' % path


def glyph_line(code, ascent, g):
    return 'glyph 0x%X %d %d %d %d %d %d %s' % (code, ascent, g.w, g.h, g.x0, g.top, g.advance, g.hex())


def run(check_c, tmp_path, lines, checks=()):
    script = tmp_path / 'script.txt'
    script.write_text('\n'.join(lines) + '\n')
    run_known(check_c, FONT_CJK, str(script), checks)


# the "cjk" file: 17 px all, 24 px and 32 px bold the common ones (mkfont_pack.py)
ZHONG, WEN, YI, ONLY17, RARE = 0x4E2D, 0x6587, 0x4E00, 0x9F44, 0x3007


def cjk_fonts(seed=0):
    def g(size, code, maker=strokes, w=None):
        w = w or size - 1
        return Glyph(w, size - 2, -1 if size < 20 else 1, -(size - 4), size, maker(w, size - 2, code + size + seed))
    common = (ZHONG, WEN, YI)
    return [(17, 0, {c: g(17, c) for c in common + (ONLY17, RARE)}),
            (24, 1, {c: g(24, c) for c in common}),
            (32, 1, {c: g(32, c) for c in common})]


def test_sizes_and_levels(check_c, tmp_path):
    """the size for each built-in font (the largest not over ascent + 2, else the smallest), another size when it has
    not the code, every level drawn where the record puts it"""
    fonts = cjk_fonts()
    f17, f24, f32 = (f[2] for f in fonts)
    # glyphs the compression splits: runs over 64, literals over 128, a 70 px wide one (64 drawn), an empty one
    f17[0x4E01] = Glyph(20, 15, 0, -13, 20, blank_then(20, 15, 1))
    f17[0x4E02] = Glyph(16, 16, 2, -15, 17, noise(16, 16, 2))
    f17[0x4E03] = Glyph(70, 5, -3, -5, 70, noise(70, 5, 3))
    f17[0x3000] = Glyph(0, 0, 0, 0, 17, [])
    img = image(tmp_path, 'cjk', directory([('cjk', FONTS, font_file(tmp_path, 'cjk', fonts))]))
    lines = [img, 'has cjk 1', 'has jp 0', 'has cjk_long 0']
    for code in (ZHONG, WEN, YI):
        lines += [glyph_line(code, 15, f17[code]),   # 17 px fonts: ascent 15
                  glyph_line(code, 22, f24[code]),   # 24 px: 22
                  glyph_line(code, 30, f32[code]),   # 32 px bold: 30
                  glyph_line(code, 9, f17[code]),    # none fits: the smallest
                  glyph_line(code, 60, f32[code])]   # the largest not over
    lines += [glyph_line(ONLY17, 30, f17[ONLY17]), glyph_line(RARE, 22, f17[RARE])]
    lines += [glyph_line(c, 15, f17[c]) for c in (0x4E01, 0x4E02, 0x4E03, 0x3000)]
    lines += ['glyph 0x4E04 15 -', 'glyph 0x0041 15 -', 'glyph 0xFFFF 15 -', 'glyph 0 15 -',
              'glyph 0x14E2D 15 -', 'glyph 0x10000 15 -']  # beyond U+FFFF: not its low 16 bits
    run(check_c, tmp_path, lines)


def test_caches(check_c, tmp_path):
    """a glyph found again without the flash, its bitmap drawn again from the last 8 (160 bytes or less) and a larger
    one read again; the one drawn longest ago gives way"""
    small = {0x5000 + i: Glyph(10, 10, 0, -10, 11, strokes(10, 10, i)) for i in range(10)}
    big = Glyph(30, 30, 0, -28, 31, noise(30, 30, 9))
    small[0x5100] = big
    img = image(tmp_path, 'cache', directory([('cjk', FONTS, font_file(tmp_path, 'cjk', [(17, 0, small)]))]))
    big_bytes = len(TOOL['compress'](big.levels))
    assert big_bytes > 160
    first8 = [0x5000 + i for i in range(8)]
    lines = [img] + [glyph_line(c, 15, small[c]) for c in first8]
    lines += ['mark', glyph_line(0x5000, 15, small[0x5000]), 'reads 0']                      # all 8 kept
    lines += ['mark', glyph_line(0x5008, 15, small[0x5008])]                                  # the 9th: 0x5001 out
    lines += ['mark', glyph_line(0x5000, 15, small[0x5000]), 'reads 0']
    lines += ['mark', glyph_line(0x5001, 15, small[0x5001]), 'reads 1']                       # read again (1 x 128)
    lines += [glyph_line(0x5100, 15, big), 'mark', glyph_line(0x5100, 15, big),
              'reads %d' % ((big_bytes + 127) // 128)]                                      # too large to keep
    lines += ['mark', 'glyph 0x5200 15 -', 'mark', 'glyph 0x5200 15 -', 'reads 0']           # a miss kept too
    run(check_c, tmp_path, lines)


def test_bitmap_past_64k(check_c, tmp_path):
    """a glyph whose bitmap starts more than 64 KiB into its font (the record's offset is 24 bits)"""
    glyphs = {0x4E00 + i: Glyph(255, 255, 0, -120, 255, noise(255, 255, 20 + i)) for i in range(3)}
    far = Glyph(16, 16, 1, -15, 17, strokes(16, 16, 30))
    glyphs[0x9000] = far  # after them in code order: its bitmap last
    data = font_body(glyphs)
    records = ((2 * len(glyphs) + 3) & ~3)
    offset = struct.unpack_from('<I', data[records + 8 * 3:records + 8 * 3 + 3] + b'\0')[0]
    assert offset > 0x10000
    img = image(tmp_path, 'far', directory([('cjk', FONTS, font_file(tmp_path, 'cjk', [(17, 0, glyphs)]))]))
    run(check_c, tmp_path, [img, glyph_line(0x9000, 15, far), 'box 0x4E02 15'])


def test_window(check_c, tmp_path):
    """the rows outside the window not drawn; the rows under it not read, and the glyph then not kept as whole"""
    tall = Glyph(16, 40, 0, -30, 17, strokes(16, 40, 6))
    img = image(tmp_path, 'win', directory([('cjk', FONTS, font_file(tmp_path, 'cjk', [(17, 0, {0x6000: tall})]))]))
    top = 150 - 30
    size = len(TOOL['compress'](tall.levels))
    assert size <= 160  # kept once drawn whole
    lines = [img, 'window %d %d' % (top + 5, top + 12), glyph_line(0x6000, 15, tall),   # cut: rows under not read
             'window 0 400', 'mark', glyph_line(0x6000, 15, tall), 'reads %d' % ((size + 127) // 128),
             'mark', glyph_line(0x6000, 15, tall), 'reads 0',
             'window %d %d' % (top + 30, top + 60), glyph_line(0x6000, 15, tall),       # its last rows
             'window %d %d' % (top - 20, top), glyph_line(0x6000, 15, tall),            # above it: nothing
             'window 0 400']
    run(check_c, tmp_path, lines)


def test_gb2312(check_c, tmp_path):
    """a GB2312 name's characters (the codeplug) against Python's codec; the first file with a table; none: 0"""
    fonts = cjk_fonts()
    plain = font_file(tmp_path, 'plain', [(17, 0, {YI: Glyph(4, 4, 0, -4, 5, [15] * 16)})], table=False)
    cjk = font_file(tmp_path, 'cjk', fonts)
    second = 0x400000
    rng = random.Random(5)
    pairs = [(0xA1, 0xA1), (0xB0, 0xA1), (0xD6, 0xD0), (0xCE, 0xC4), (0xF7, 0xFE), (0xA2, 0xA1), (0xFE, 0xFE)]
    pairs += [(rng.randrange(0xA1, 0xFF), rng.randrange(0xA1, 0xFF)) for _ in range(40)]

    def unicode(hi, lo):
        try:
            return ord(bytes([hi, lo]).decode('gb2312'))
        except UnicodeDecodeError:
            return 0
    lines = [image(tmp_path, 'gb', directory([('plain', FONTS, plain), ('cjk', second, cjk)]))]
    lines += ['gb 0x%02X 0x%02X 0x%04X' % (hi, lo, unicode(hi, lo)) for hi, lo in pairs]
    lines += ['gb 0xA0 0xB0 0', 'gb 0xB0 0xA0 0', 'gb 0xFF 0xA1 0', 'gb 0xA1 0xFF 0', 'gb 0x41 0x42 0']
    lines += [image(tmp_path, 'nogb', directory([('plain', FONTS, plain)])), 'reload', 'gb 0xD6 0xD0 0',
              image(tmp_path, 'none', []), 'reload', 'gb 0xD6 0xD0 0']
    assert unicode(0xD6, 0xD0) == 0x4E2D
    run(check_c, tmp_path, lines)


def test_preferred(check_c, tmp_path):
    """Han characters from the current language's file first (zh and ja draw them differently), then directory order"""
    zh = font_file(tmp_path, 'cjk', cjk_fonts(0))
    ja_fonts = cjk_fonts(100)
    ja = font_file(tmp_path, 'jafont', ja_fonts, language='ja')
    other = {0x3042: Glyph(8, 8, 0, -8, 9, strokes(8, 8, 7))}  # only in the third
    named8 = font_file(tmp_path, 'abcdefgh', [(17, 0, other)], table=False)
    zh17, ja17 = cjk_fonts(0)[0][2], ja_fonts[0][2]
    lines = ['prefer jafont',  # before the directory is read
             image(tmp_path, 'pref', directory([('cjk', FONTS, zh), ('jafont', 0x400000, ja),
                                                ('abcdefgh', 0x600000, named8)])),
             glyph_line(ZHONG, 15, ja17[ZHONG]), 'has abcdefgh 1', glyph_line(0x3042, 15, other[0x3042]),
             'prefer -', glyph_line(ZHONG, 15, zh17[ZHONG]),
             'prefer jafont', glyph_line(WEN, 15, ja17[WEN]),
             'prefer nothere', glyph_line(WEN, 15, zh17[WEN]),
             'prefer abcdefghij', glyph_line(ZHONG, 15, zh17[ZHONG]), glyph_line(0x3042, 15, other[0x3042]),
             # the CPS deleted the Japanese file: the preference stays, unmet
             'prefer jafont', image(tmp_path, 'pref2', directory([('cjk', FONTS, zh)])), 'reload',
             glyph_line(ZHONG, 15, zh17[ZHONG]), 'has jafont 0']
    run(check_c, tmp_path, lines)


def test_reload(check_c, tmp_path):
    """the CPS wrote another font where the last one was: found and drawn anew after font_cjk_reload(), the caches
    with it"""
    a, b = cjk_fonts(0), cjk_fonts(50)
    lines = [image(tmp_path, 'one', directory([('cjk', FONTS, font_file(tmp_path, 'cjk', a))])),
             glyph_line(ZHONG, 15, a[0][2][ZHONG]),
             image(tmp_path, 'two', directory([('cjk', FONTS, font_file(tmp_path, 'cjk', b))])),
             'mark', glyph_line(ZHONG, 15, a[0][2][ZHONG]), 'reads 0',  # not read again before the reload
             'reload', glyph_line(ZHONG, 15, b[0][2][ZHONG]), glyph_line(WEN, 30, b[2][2][WEN])]
    run(check_c, tmp_path, lines)


def _damaged(tmp_path):
    good = font_file(tmp_path, 'good', cjk_fonts(0))
    files, lines = [], []
    address = FONTS

    def add(name, data, length=None, at=None, installed=0):
        nonlocal address
        at = address if at is None else at
        d = bytearray(data)
        files.append((name, at, d if length is None else d[:length]))
        if length is not None and length > len(d):
            files[-1] = (name, at, d + bytes(length - len(d)))
        lines.append('has %s %d' % (name, installed))
        if FONTS <= at < FONTS_END:
            address = max(address, at + len(d) + 0x1000) & ~0xFFF

    def variant(name, change, seed=0):
        d = bytearray(font_file(tmp_path, name, cjk_fonts(seed)))
        change(d)
        return d

    def put32(d, at, v):
        d[at:at + 4] = struct.pack('<I', v)

    add('magic', variant('magic', lambda d: d.__setitem__(slice(0, 8), b'DM32FNT2')))
    add('length', variant('length', lambda d: put32(d, 8, len(d) + 4)))
    add('named', variant('named', lambda d: d.__setitem__(slice(16, 24), b'other\0\0\0')))
    add('table', variant('table', lambda d: put32(d, 40, len(d) - 8)))  # 3 font entries do not fit
    add('below', good, at=0x290000)  # the language slots
    add('beyond', good, at=FONTS_END)
    add('short', good[:HEADER - 1])
    # the 4th: a font entry out of the file and one empty, the others kept
    def two_bad(d):
        table = struct.unpack_from('<I', d, 40)[0]
        put32(d, table, len(d))              # the 17 px font beyond the file
        d[table + 20:table + 22] = bytes(2)  # the 32 px font without glyphs
    add('partial', variant('partial', two_bad, seed=7), installed=1)
    add('good', good, installed=1)
    return files, lines, good


def test_damaged(check_c, tmp_path):
    """a directory or file that does not hold together is not used; the good file next to them is"""
    files, lines, good = _damaged(tmp_path)
    f, p = cjk_fonts(0), cjk_fonts(7)
    lines = [image(tmp_path, 'damaged', directory(files))] + lines
    # 'partial' keeps its 24 px only and comes first: its glyphs at every size; the codes it has not from 'good'
    lines += [glyph_line(ZHONG, 22, p[1][2][ZHONG]), glyph_line(ZHONG, 15, p[1][2][ZHONG]),
              glyph_line(ZHONG, 30, p[1][2][ZHONG]), glyph_line(ONLY17, 15, f[0][2][ONLY17]),
              'prefer good', glyph_line(ZHONG, 15, f[0][2][ZHONG]), 'prefer -']
    # no directory, another sector's magic, a read failing
    lines += [image(tmp_path, 'erased', []), 'reload', 'has good 0', 'glyph 0x4E2D 15 -', 'gb 0xD6 0xD0 0']
    bad = directory([('good', FONTS, good)])
    bad[0] = (DIRECTORY, b'DM32FDIX' + bad[0][1][8:])
    lines += [image(tmp_path, 'magic', bad), 'reload', 'has good 0', 'glyph 0x4E2D 15 -']
    lines += [image(tmp_path, 'readfail', directory([('good', FONTS, good)])),
              'fail 0x%X 0x%X' % (DIRECTORY, DIRECTORY + 1), 'reload', 'has good 0',
              'fail 0x%X 0x%X' % (FONTS + 8, FONTS + 9), 'reload', 'has good 0',   # the file's header
              'fail 0 0', 'reload', 'has good 1', glyph_line(ZHONG, 15, f[0][2][ZHONG])]
    run(check_c, tmp_path, lines)


def test_directory_limits(check_c, tmp_path):
    """more than 16 files listed: 16 read; more than 32 fonts in all: 32 kept, nothing written past them"""
    tiny = {0x7000: Glyph(3, 3, 0, -3, 4, [15] * 9)}
    files = [('f%02d' % i, FONTS + i * 0x1000, font_file(tmp_path, 'f%02d' % i, [(17, 0, tiny)], table=False))
             for i in range(17)]
    lines = [image(tmp_path, 'many', directory(files, count=200))]
    lines += ['has f%02d %d' % (i, i < 16) for i in range(17)]
    many = [(10 + i, 0, {0x7100 + i: Glyph(3, 3, 0, -3, 4, [i % 16] * 9)}) for i in range(40)]
    big = font_file(tmp_path, 'many', many, table=False)
    after = font_file(tmp_path, 'after', [(17, 0, {0x7200: Glyph(3, 3, 0, -3, 4, [15] * 9)})], table=False)
    lines += [image(tmp_path, 'fonts', directory([('many', FONTS, big), ('after', 0x500000, after)])), 'reload',
              'has many 1', 'has after 1',
              glyph_line(0x7100, 15, many[0][2][0x7100]), glyph_line(0x7100 + 31, 15, many[31][2][0x7100 + 31]),
              'glyph 0x%X 15 -' % (0x7100 + 32), 'glyph 0x7200 15 -']
    run(check_c, tmp_path, lines)


def test_erased_glyph_data(check_c, tmp_path):
    """a file whose glyph data reads erased (0xFF): the 17 px bitmaps, the 24 px codes; each glyph found is drawn
    inside its box whatever it reads, a code not found is not"""
    fonts = cjk_fonts(0)
    data = bytearray(font_file(tmp_path, 'erased', fonts))
    table = struct.unpack_from('<I', data, 40)[0]
    ends = [struct.unpack_from('<I', data, table + 8 * i)[0] for i in range(3)]
    ends.append(struct.unpack_from('<I', data, 36)[0])  # the GB2312 table after the fonts
    n17 = len(fonts[0][2])
    bitmaps17 = ends[0] + ((2 * n17 + 3) & ~3) + 8 * n17
    data[bitmaps17:ends[1]] = b'\xff' * (ends[1] - bitmaps17)
    n24 = len(fonts[1][2])
    data[ends[1]:ends[1] + 2 * n24] = b'\xff' * (2 * n24)
    lines = [image(tmp_path, 'erased', directory([('erased', FONTS, data)])), 'has erased 1']
    lines += ['box 0x%X %d' % (c, a) for c in (ZHONG, WEN, YI, ONLY17, RARE) for a in (15, 22, 30)]
    lines += [glyph_line(ZHONG, 30, fonts[2][2][ZHONG])]  # the 32 px font untouched
    run(check_c, tmp_path, lines)


TABLE_WRAP = ('has wrap 0',)


@pytest.mark.xfail(strict=True, raises=KnownFault,
                   reason="font_cjk.c read_file(): a font table offset of 0xFFFFFFF8 passes the check that the table "
                          "fits in the file ((table + count * 8) > length wraps past 2^32): the file is installed")
def test_table_offset_wraps(check_c, tmp_path):
    """a font table offset past the file's end refused, also one so large that table + count * 8 passes 2^32"""
    past = bytearray(font_file(tmp_path, 'past', cjk_fonts(0)))
    struct.pack_into('<I', past, 40, len(past) - 8)  # its 3 entries past the end
    data = bytearray(font_file(tmp_path, 'wrap', cjk_fonts(0)))
    struct.pack_into('<I', data, 40, 0xFFFFFFF8)  # + 3 x 8 wraps to 16
    lines = [image(tmp_path, 'past', directory([('past', FONTS, past)])), 'has past 0',
             image(tmp_path, 'fits', directory([('wrap', FONTS, font_file(tmp_path, 'wrap', cjk_fonts(0)))])),
             'reload', 'has wrap 1',  # the same file, its table where it is: installed
             image(tmp_path, 'wrap', directory([('wrap', FONTS, data)])), 'reload', 'has wrap 0']
    run(check_c, tmp_path, lines, TABLE_WRAP)
