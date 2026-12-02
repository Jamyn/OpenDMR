"""Zones edited from the keypad, on a test zone (tools/debug/codeplug_zone.py): VFO --> New Chan appends the new
channel to the zone it was made in, and leaves the channel each other zone is on alone (va3bpf/OpenDMR#211)"""
import struct

import pytest

pytestmark = pytest.mark.radio


def zone_channels(zone, keys, count):
    """the channel numbers stored in the test zone"""
    return list(struct.unpack('<%dH' % count, zone.read(keys.ZONE_LIST, 16 + (2 * count))[16:]))


def test_new_channels_are_appended_to_the_zone(radio, test_zone, keys):
    """On a zone, VFO --> New Chan saves channel 4 and appends it; in All Channels it saves 5 and leaves the zone;
    Quick Menu -> Add to zone, then the zone, appends 5"""
    test_zone.write(1, 2, 3)
    keys.pick_zone(radio, 'Test zone')
    keys.new_channel(radio)
    assert test_zone.in_use(4)
    assert zone_channels(test_zone, keys, 5) == [1, 2, 3, 4, 0]

    keys.pick_zone(radio, 'All Channels')
    keys.new_channel(radio)
    assert test_zone.in_use(5)
    assert zone_channels(test_zone, keys, 5) == [1, 2, 3, 4, 0]

    keys.go_to(radio, 'New channel 5')
    radio.quick_menu('Add to zone')
    radio.key('green')  # the row opens the zone list
    radio.wait(lambda s: s.get('title') != 'Channel quick menu')
    radio.row('Test zone')
    radio.key('green')
    keys.channel_screen(radio)
    assert zone_channels(test_zone, keys, 5) == [1, 2, 3, 4, 5]


def test_a_new_channel_elsewhere_leaves_a_zone_on_its_channel(radio, test_zone, keys):
    """Test zone moved off the channel it opens on; All Channels, VFO --> New Chan; Test zone is still where it was"""
    test_zone.write(1, 2, 3, 4)
    saved = test_zone.saved_position(0)
    start = saved if saved < 4 else 0  # where Test zone opens (channel_screen.c zone_start_position())
    at = 2 if start != 2 else 3        # another position
    want = 'Test %d' % (at + 1)
    assert keys.pick_zone(radio, 'Test zone').get('name') == 'Test %d' % (start + 1)

    keys.go_to(radio, want)
    keys.pick_zone(radio, 'All Channels')
    keys.new_channel(radio)
    assert test_zone.in_use(5)
    s = keys.pick_zone(radio, 'Test zone')
    assert (s.get('name'), s.get('zone')) == (want, '0')


def test_a_new_channel_leaves_its_own_zone_on_its_channel(radio, test_zone, keys):
    """VFO --> New Chan made from a zone leaves that zone on the channel shown, each new channel filling a gap in
    channels 1, 3, 5, 7, 8: All Channels on Test 8, then on Test 1, then Test zone on Test 8"""
    test_zone.write(1, 3, 5, 7, 8)
    zones = ('Test zone', 'All Channels')
    index = None
    for step, (pick, shown, number) in enumerate([(1, 'Test 8', 2), (None, 'Test 1', 4), (0, 'Test 8', 6)], 1):
        if pick is not None:  # None: the zone the step before left
            keys.pick_zone(radio, zones[pick])
            index = pick
        keys.go_to(radio, shown)
        s = keys.new_channel(radio)
        assert test_zone.in_use(number), 'step %d: new channel %d not written' % (step, number)
        assert (s.get('name'), s.get('zone')) == (shown, str(index)), 'step %d' % step
