#!/usr/bin/env python3
"""A language file as a C header, for the debug build (src/Makefile DEBUG_LANG):

    python3 tools/text/slot_header.py zh.json src/build/debug_lang.h

The slot langfile.build_slot() makes, as `static const uint8_t debug_lang_slot[]` (in the flash): the debug build
reads it in place (src/services/language.c), with no RAM slot. Checked as check_lang.py checks it: errors stop.
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import langfile  # noqa: E402


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    doc = langfile.load(sys.argv[1])
    errors, _ = langfile.check(doc, langfile.load(os.path.join(HERE, 'languages', 'en.json')))
    if errors:
        raise SystemExit('%s: %s' % (sys.argv[1], '; '.join(errors)))
    slot = langfile.build_slot(doc)
    name = ascii(os.path.basename(sys.argv[1]))  # quoted and escaped: the comment stays one line of ASCII
    lines = ['// %s by tools/text/slot_header.py' % name,
             'static const uint8_t debug_lang_slot[%d] = {' % len(slot)]
    for i in range(0, len(slot), 16):
        lines.append('    ' + ' '.join('0x%02x,' % b for b in slot[i:i + 16]))
    lines.append('};')
    text = '\n'.join(lines) + '\n'
    # Written only when it changes (make runs this every build), and whole (a stopped build leaves no half file)
    if os.path.exists(sys.argv[2]):
        with open(sys.argv[2], encoding='ascii', errors='replace') as f:
            if f.read() == text:
                return
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(os.path.abspath(sys.argv[2])), suffix='.tmp')
    with os.fdopen(fd, 'w', encoding='ascii') as f:
        f.write(text)
    os.replace(tmp, sys.argv[2])
    print('%s: %s, %d bytes' % (sys.argv[2], name, len(slot)))


if __name__ == '__main__':
    main()
