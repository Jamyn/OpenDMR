"""The bench tests: those that need a radio, two radios, an RTL-SDR or a person at the bench. Never collected by a
plain `python -m pytest` (pytest.ini's testpaths is tests/) and never run in CI. Run them by naming this folder and the
devices, e.g. `python -m pytest bench --radio /dev/ttyUSB0`; the gate is tests/lib/testlib/devices.py."""
from pathlib import Path

from testlib import devices
from testlib.devices import (ask, bench_session, ptt, radio, radio2, radio2_port, radio_port,  # noqa: F401
                             sdr_device)

HERE = Path(__file__).parent


def pytest_addoption(parser):
    devices.addoption(parser)


def pytest_collection_modifyitems(config, items):
    devices.gate(config, items, HERE)


def pytest_report_collectionfinish(items):
    return devices.transmit_lines(items)
