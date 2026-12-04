"""tools/debug/elf.py, the debug tools' symbol reader (no toolchain): ELF files built here, 32 and 64 bit, both byte
orders, holding what a firmware's symbol table holds (file names, statics of the same name in two files, a global,
mapping and section symbols, an undefined reference)"""
import struct
import sys
import types

import pytest

from testlib import ROOT

DEBUG = str(ROOT / 'tools' / 'debug')
if DEBUG not in sys.path:
    sys.path.insert(0, DEBUG)
import elf  # noqa: E402

FILE, SECTION, OBJECT, FUNC = 4, 3, 1, 2
LOCAL, GLOBAL = 0, 1
SYMBOLS = [  # name, address, binding, type, section (0: undefined), size
    ('a.c', 0, LOCAL, FILE, 0xFFF1, 0), ('', 0, LOCAL, SECTION, 1, 0),
    ('palette', 0x100, LOCAL, OBJECT, 1, 4), ('count', 0x104, LOCAL, OBJECT, 1, 2), ('$d', 0x108, LOCAL, 0, 1, 0),
    ('dir\\b.c', 0, LOCAL, FILE, 0xFFF1, 0), ('palette', 0x200, LOCAL, OBJECT, 1, 64),
    ('count', 0x204, LOCAL, OBJECT, 1, 1), ('main', 0x300, GLOBAL, FUNC, 1, 0x58),
    ('count', 0x400, GLOBAL, OBJECT, 1, 12), ('memcpy', 0, GLOBAL, FUNC, 0, 0),
]


def build(wide, end):
    """an ELF file: a null section, .text, .symtab, .strtab, .shstrtab"""
    names, strtab = {}, b'\0'
    for name, *_ in SYMBOLS:
        if name and name not in names:
            names[name], strtab = len(strtab), strtab + name.encode() + b'\0'
    entry = end + ('IBBHQQ' if wide else 'IIIBBH')
    symtab = bytes(24 if wide else 16)
    for name, value, bind, kind, shndx, size in SYMBOLS:
        fields = (names.get(name, 0), (bind << 4) | kind, 0, shndx, value, size) if wide else \
            (names.get(name, 0), value, size, (bind << 4) | kind, 0, shndx)
        symtab += struct.pack(entry, *fields)
    shstrtab = b'\0.text\0.symtab\0.strtab\0.shstrtab\0'
    header_size, text = 64 if wide else 52, bytes(16)
    blobs, offset, placed = [text, symtab, strtab, shstrtab], header_size, []
    for blob in blobs:
        placed.append(offset)
        offset += len(blob)
    shoff = offset
    section = end + ('IIQQQQIIQQ' if wide else 'IIIIIIIIII')
    sections = [bytes(64 if wide else 40)]
    for (name, kind, link, size_entry), at, blob in zip(((1, 1, 0, 0), (7, 2, 3, 24 if wide else 16), (15, 3, 0, 0),
                                                         (23, 3, 0, 0)), placed, blobs):
        sections.append(struct.pack(section, name, kind, 0, 0, at, len(blob), link, 0, 1, size_entry))
    ident = b'\x7fELF' + bytes([2 if wide else 1, 1 if end == '<' else 2, 1]) + bytes(9)
    if wide:
        header = ident + struct.pack(end + 'HHIQQQIHHHHHH', 1, 0, 1, 0, 0, shoff, 0, 64, 0, 0, 64, 5, 4)
    else:
        header = ident + struct.pack(end + 'HHIIIIIHHHHHH', 1, 0, 1, 0, 0, shoff, 0, 52, 0, 0, 40, 5, 4)
    return header + b''.join(blobs) + b''.join(sections)


@pytest.mark.parametrize('wide', (False, True), ids=('elf32', 'elf64'))
@pytest.mark.parametrize('end', ('<', '>'), ids=('little', 'big'))
def test_symbols_as_nm_lists_them_and_statics_by_their_file(tmp_path, wide, end):
    path = tmp_path / 'firmware.elf'
    path.write_bytes(build(wide, end))
    found, unclear = elf.table(str(path))
    assert found == {'main': 0x300, 'count': 0x400, 'a.c:palette': 0x100, 'a.c:count': 0x104, 'b.c:palette': 0x200,
                     'b.c:count': 0x204}
    assert unclear == {'palette'}  # statics in two files and no global: not guessed
    assert elf.symbols(str(path)) == found and elf.ambiguous(str(path)) == unclear


@pytest.mark.parametrize('wide', (False, True), ids=('elf32', 'elf64'))
@pytest.mark.parametrize('end', ('<', '>'), ids=('little', 'big'))
def test_sizes_as_nm_s_lists_them_for_the_symbol_chosen(tmp_path, wide, end):
    """the debug tools size their rings from these (dm32dbg.Symbols.size(): src/Makefile DEBUG decides the length)"""
    path = tmp_path / 'firmware.elf'
    path.write_bytes(build(wide, end))
    found, unclear, sizes = elf.read(str(path))
    assert (found, unclear) == elf.table(str(path))
    # count: the global's size, not a static's of the same name; each static by its file its own
    assert sizes == {'main': 0x58, 'count': 12, 'a.c:palette': 4, 'a.c:count': 2, 'b.c:palette': 64, 'b.c:count': 1}


def test_dm32dbg_symbols_size_reads_the_elf(tmp_path, monkeypatch):
    # pyserial only opens the radio's port (dm32dbg.Radio): a stand-in, so CI needs no pyserial
    monkeypatch.setitem(sys.modules, 'serial', sys.modules.get('serial') or types.ModuleType('serial'))
    import dm32dbg
    path = tmp_path / 'firmware.elf'
    path.write_bytes(build(False, '<'))
    symbols = dm32dbg.Symbols(str(path))
    assert symbols.size('b.c:palette') == 64 and symbols.resolve('b.c:palette') == 0x200
    assert symbols.size('count') == 12
    with pytest.raises(SystemExit, match='static in several files'):
        symbols.size('palette')
    with pytest.raises(SystemExit, match='unknown symbol'):
        symbols.size('nothing')


def test_not_an_elf_file_is_refused(tmp_path):
    path = tmp_path / 'opendmr.bin'
    path.write_bytes(b'\x00' * 64)
    with pytest.raises(ValueError, match='not an ELF file'):
        elf.symbols(str(path))
