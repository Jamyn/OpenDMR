"""The interface language (src/services/language.c) over slots built by tools/text/langfile.py, the module the CPS's
language tool shares: the firmware and the tool agree on the slot, or these fail."""
import re
import struct
import sys
import zlib

import pytest

from testlib import ROOT, need
from testlib.cc import CProgram, build_c, run_c
from testlib.known_fault import KnownFault

sys.path.insert(0, str(ROOT / 'tools' / 'text'))
import langfile  # noqa: E402

LANGUAGE = CProgram(
    'language',
    sources=('tests/language/language_test.c', 'src/services/language.c', 'src/services/crc.c', 'src/ui/text/text.c',
             'src/ui/text/text_en.c', 'src/ui/text/text_keys.c'),
    includes=('src/services', 'src/drivers', 'src/graphics', 'src/ui/text', 'src/ui', 'src/hal', 'src/config',
              'src/dmr', 'src/freertos/include', 'src/freertos/portable/CK803'),
)

EMPTY = b'\xff' * langfile.SLOT_SIZE


def lang(code, name, english_name, strings, font=''):
    return {'format': 1, 'code': code, 'name': name, 'english_name': english_name, 'font': font, 'strings': strings}


ZH = lang('zh', '中文', 'Chinese', {'TEXT_BATTERY': '电池', 'TEXT_TIME': '时间'}, font='cjk')
ES = lang('es', 'Español', 'Spanish', {
    'TEXT_NOT_IN_THIS_FIRMWARE': 'ignorada',  # a name the radio doesn't know (a newer CPS's): first, the rest after it
    'TEXT_BATTERY': 'Batería', 'TEXT_TIME': 'Hora', 'TEXT_UI_PIN_WAIT': 'Espere %u s',
})
FR = lang('fr', 'Français', 'French', {'TEXT_BATTERY': 'Batterie'})
DE = lang('de', 'Deutsch', 'German', {'TEXT_BATTERY': 'Akku'})
POR = lang('por-BRA', 'Português', 'Portuguese', {'TEXT_BATTERY': 'Bateria'})  # a code of 7, the most
EN = lang('en', 'English', 'English', {'TEXT_BATTERY': 'Power'})


def reseal(slot, length):
    """The slot with another length and the CRC of it: a slot the CRC passes but the layout does not"""
    body = slot[16:length]
    return langfile.MAGIC + struct.pack('<II', length, zlib.crc32(body) & 0xFFFFFFFF) + body


def image(*slots):
    data = b''.join(s.ljust(langfile.SLOT_SIZE, b'\xff') for s in slots)
    return data.ljust(langfile.SLOT_SIZE * 8, b'\xff')


def build(doc):
    errors, _ = langfile.check(doc)
    assert not errors or doc is ES, errors  # ES carries a name the radio doesn't know, on purpose
    return langfile.build_slot(doc)


def images():
    zh, es = build(ZH), build(ES)
    bad_crc = bytearray(build(FR))
    bad_crc[-1] ^= 0x20
    too_long = bytearray(build(DE))
    too_long[8:12] = struct.pack('<I', langfile.SLOT_SIZE + 1)
    wrong = lang('es', 'Español', 'Spanish', dict(ES['strings'], TEXT_UI_PIN_WAIT='Espere %d s'))
    # the last string's NUL cut off by the length (sealed again, so only the bounds catch it)
    last = lang('es', 'Español', 'Spanish', {'TEXT_BATTERY': 'Batería', 'TEXT_TIME': 'Hora'})
    cut = build(last)
    unterminated = reseal(cut, len(cut) - 1)
    # filled to the slot's end: the last string ends at byte 16383
    pad = langfile.SLOT_SIZE - len(build(lang('es', 'Español', 'Spanish', {'TEXT_BATTERY': 'Batería', 'TEXT_TIME': 'Hora'})))
    full = build(lang('es', 'Español', 'Spanish', {'TEXT_BATTERY': 'Batería', 'TEXT_TIME': 'Hora' + 'a' * pad}))
    assert len(full) == langfile.SLOT_SIZE
    counted = bytearray(build(ES))
    counted[88:90] = struct.pack('<H', 3000)  # 3000 entries do not fit before the length
    counted = reseal(bytes(counted), len(counted))
    # entries pointing where no string may be: into the header (the name there), and past the length (inside the slot)
    pointed = bytearray(build(ES))
    keys = list(ES['strings'])
    length = struct.unpack('<I', pointed[8:12])[0]
    for key, offset in (('TEXT_BATTERY', 24), ('TEXT_TIME', length + 10)):
        at = langfile.HEADER_SIZE + 6 * keys.index(key) + 4
        pointed[at:at + 2] = struct.pack('<H', offset)
    pointed = reseal(bytes(pointed), length)
    return {
        'bad_offsets': (image(pointed),),
        'installed': (image(zh, EMPTY, es, bytes(bad_crc), es, build(EN), build(DE), bytes(too_long)),),
        'strings': (image(es),),
        'wrong_specs': (image(build(wrong)),),
        'unterminated': (image(unterminated),),
        'full_slot': (image(full),),
        'bad_count': (image(counted),),
        'choice': (image(zh, es, build(POR)),),
        'choose': (image(zh, es),),
        'rescan': (image(zh, es), image(EMPTY, EMPTY, EMPTY, EMPTY, EMPTY, es)),
    }


@pytest.mark.parametrize('scenario', list(images()))
def test_language(check_c, tmp_path, scenario):
    paths = []
    for n, data in enumerate(images()[scenario]):
        p = tmp_path / ('image%d.bin' % n)
        p.write_bytes(data)
        paths.append(str(p))
    check_c(LANGUAGE, args=(scenario, *paths))


def test_the_tool_refuses_what_the_radio_would_not_show():
    """langfile.check(): the CPS refuses other format specifiers before they reach a radio (language.c drops them)"""
    english = langfile.load(ROOT / 'tools' / 'text' / 'languages' / 'en.json')
    wrong = lang('es', 'Español', 'Spanish', {'TEXT_UI_PIN_WAIT': 'Espere %d s'})
    errors, _ = langfile.check(wrong, english)
    assert any('TEXT_UI_PIN_WAIT' in e for e in errors)
    right = lang('es', 'Español', 'Spanish', {'TEXT_UI_PIN_WAIT': 'Espere %u s'})
    assert not langfile.check(right, english)[0]


@pytest.mark.xfail(strict=True, raises=KnownFault,
                   reason='language.c load_current(): &slot_data[offset] formed before the offset is checked')
def test_an_offset_past_the_slot(compiler, tmp_path):
    """Known fault: load_current() takes &slot_data[offset] before checking the offset against the length, so an entry
    at 0xFFFF forms a pointer 48 KB past the 16 KB slot (undefined in C; nothing is read, the check then drops it).
    Only the sanitizers see it."""
    if not compiler.sanitize:
        need('sanitizers', 'only the sanitizers see it')
    slot = bytearray(build(ES))
    length = struct.unpack('<I', slot[8:12])[0]
    at = langfile.HEADER_SIZE + 6 * list(ES['strings']).index('TEXT_BATTERY') + 4
    slot[at:at + 2] = struct.pack('<H', 0xFFFF)
    path = tmp_path / 'image.bin'
    path.write_bytes(image(reseal(bytes(slot), length)))
    r = run_c(compiler, build_c(compiler, LANGUAGE, tmp_path), args=('far_offset', str(path)))
    if r.returncode and re.search(r'language\.c:\d+:\d+: runtime error: index 65535 out of bounds', r.stderr):
        raise KnownFault(r.stderr)
    assert r.returncode == 0, r.stdout + r.stderr
