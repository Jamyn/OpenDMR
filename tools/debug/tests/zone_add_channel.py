"""Zones can be edited from the keypad: new channels are appended to a zone (no CPS).

With a test codeplug of three channels in "Test zone" (codeplug_zone.py):

  * VFO --> New Chan on that zone saves channel 4 and appends it to the zone;
  * VFO --> New Chan in All Channels saves channel 5 without adding it to the zone;
  * Quick Menu -> Add to zone on channel 5, then "Test zone", appends it there.

The radio's zones and channels are put back after (codeplug_zone.py). Needs an English radio with Dual Watch off
and no power-on PIN.

    py tools/debug/tests/zone_add_channel.py PORT
"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from radio import Radio  # noqa: E402
from codeplug_zone import TestZone, ZONE_LIST, channel_screen, go_to, new_channel, pick_zone  # noqa: E402

if len(sys.argv) != 2:
    sys.exit(__doc__)
radio = Radio(sys.argv[1])
zone = TestZone(radio, 'zone_add_channel-saved.bin')
results = []


def check(name, ok, detail=''):
    results.append((name, ok))
    print('%-66s %s %s' % (name, 'OK  ' if ok else 'FAIL', detail))


def zone_channels(count):
    """The channel numbers stored in the test zone"""
    data = zone.read(ZONE_LIST, 16 + (2 * count))
    return list(struct.unpack('<%dH' % count, data[16:]))


try:
    zone.write(1, 2, 3)
    pick_zone(radio, 'Test zone')
    new_channel(radio)
    check('VFO --> New Chan saves channel 4', zone.in_use(4))
    check('VFO --> New Chan appends 4 to Test zone', zone_channels(5)[:4] == [1, 2, 3, 4],
          str(zone_channels(5)[:5]))

    pick_zone(radio, 'All Channels')
    new_channel(radio)
    check('new channel 5 stays out of Test zone', zone.in_use(5) and zone_channels(5)[:4] == [1, 2, 3, 4],
          str(zone_channels(5)[:5]))

    go_to(radio, 'New channel 5')
    radio.edit('Add zone')
    radio.key('green')  # the tile opens the zone list
    radio.wait(lambda s: s['screen'] != 'channel_grid')
    radio.row('Test zone')
    radio.key('green')
    channel_screen(radio)
    check('Editing screen -> Add to zone appends 5', zone_channels(5) == [1, 2, 3, 4, 5], str(zone_channels(5)))
finally:
    zone.restore()
    print('\n%d of %d passed' % (sum(1 for _, ok in results if ok), len(results)))
sys.exit(0 if results and all(ok for _, ok in results) else 1)
