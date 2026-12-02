"""The codeplug tests: a test zone swapped in for the radio's own zones and channels, and put back
(tools/debug/codeplug_zone.py). They need an English radio with Dual Watch off and no power-on PIN."""
import pytest

from testlib import devices


@pytest.fixture
def keys():
    """tools/debug/codeplug_zone.py, imported when a test runs: TestZone and the keys (pick_zone, go_to, new_channel)"""
    return devices.tool('codeplug_zone')


@pytest.fixture
def test_zone(radio, keys, tmp_path_factory):
    """the radio's zone and channel sectors saved beside basetemp (a test that stops keeps them for codeplug_zone.py
    restore), and put back after the test"""
    zone = keys.TestZone(radio, str(tmp_path_factory.getbasetemp().parent / 'bench-zone-saved.bin'))
    yield zone
    zone.restore()
