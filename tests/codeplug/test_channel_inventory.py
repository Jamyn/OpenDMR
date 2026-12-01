"""Blank flash and fully populated bank detection at codeplug load, plus first save and zone append (PRs #208 and #211)."""


def test_channel_inventory(check_codeplug):
    check_codeplug('channel_inventory')
