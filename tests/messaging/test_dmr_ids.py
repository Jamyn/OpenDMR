"""The DMR ID database (src/services/dmr_ids.c): the OpenGD77 formats written into the flash as the CPS does, and
ours built by tools/ids/id_db.py from made-up users, read back. The C test is tests/messaging/ids_test.c"""
import random
import sys

import pytest

from testlib import ROOT
from testlib.known_fault import fault, plain

SOURCES = ('src/services/dmr_ids.c', 'src/services/dmr_countries.c')
PLAIN = ('legacy_sizes', 'legacy_compressed', 'legacy_two_areas', 'legacy_empty', 'legacy_bad_header',
         'legacy_text_cut', 'caller_text', 'country_builtin', 'lookup_modes')
OURS = ('ours_lookup', 'ours_header', 'ours_damaged', 'ours_garbled')
OURS_FAULTS = (
    fault('ours_bad_offsets', 'dmr_ids.c ours_u32() trusts the header: an offset past the database reads outside it',
          'header offset at 32 read outside the database'),
    fault('ours_empty_suffix', 'CPS-022: dmr_ids.c list_entry_bytes() reads the new characters of a front coded entry '
          'even when there are none; flash_read() refuses 0 octets, so that entry and the rest of its chunk are not '
          'found', 'an entry that adds no characters not read'),
)

_TOOLS = str(ROOT / 'tools' / 'ids')


def _users():
    rnd = random.Random(5)
    names = ['Ann', 'Bob', 'Carl', 'Dave', 'Eve', 'Zoe Long Name', '']
    places = [('Boston', 'MA'), ('Austin', 'TX'), ('Reno', 'NV'), ('', '')]
    rows = {}
    for i in range(3000):
        rid = 3100000 + i * 3 + i // 500
        letters = ''.join(rnd.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZ') for _ in range(rnd.randint(0, 4)))
        city, state = rnd.choice(places)
        rows[rid] = (rid, 'K%d%s' % (rnd.randint(0, 9), letters), rnd.choice(names), city, state, 'United States')
    for i in range(300):
        rid = 3020000 + i * 5
        rows[rid] = (rid, 'VE%dAB' % (i % 10), 'Pierre', 'Ottawa', 'ON', 'Canada')
    # a Canadian in the US prefix, a callsign that is no prefix and letters, a place of another state
    rows[3100001] = (3100001, 'VA3XYZ', 'Visitor', 'Toronto', 'ON', 'Canada')
    rows[3100002] = (3100002, 'HELLO', 'Literal', 'Boston', 'MA', 'United States')
    rows[3100004] = (3100004, 'W1AW', 'Same', 'Boston', 'MA', 'United States')
    rows[3100005] = (3100005, 'W1AWX', '', '', '', 'United States')
    return [rows[k] for k in sorted(rows)]


@pytest.fixture(scope='module')
def ours_files(tmp_path_factory):
    if _TOOLS not in sys.path:
        sys.path.insert(0, _TOOLS)
    import id_db
    rows = _users()
    base, body, header, _ = id_db.build(rows)
    out = tmp_path_factory.mktemp('ids')
    image = out / 'ids.bin'
    image.write_bytes(header + body)
    ids = {r[0] for r in rows}
    lines = ['\t'.join(str(v) for v in r) for r in rows]
    lines += ['\t'.join(str(v) for v in (r[0] * 100 + 7,) + r[1:]) for r in rows[::50]]  # a hotspot's ESSID
    missing = {999999, 1000000, 3099999, 3100003, 3100006, 3020001, 3020002, 3020004, 9999999, 3200000}
    missing |= {r[0] + 1 for r in rows[::40]} | {r[0] - 1 for r in rows[::40]}
    lines += ['-\t%d' % m for m in sorted(missing - ids)]
    lookups = out / 'lookups.tsv'
    lookups.write_text('\n'.join(lines) + '\n')
    return str(image), str(lookups)


@pytest.mark.parametrize('scenario', PLAIN)
def test_dmr_ids(check_messaging, scenario):
    check_messaging('ids', sources=SOURCES, args=(scenario,))


@pytest.mark.parametrize('scenario, checks', plain(OURS) + list(OURS_FAULTS))
def test_dmr_ids_ours(check_messaging, ours_files, scenario, checks):
    check_messaging('ids', sources=SOURCES, args=(scenario, *ours_files), checks=checks)
