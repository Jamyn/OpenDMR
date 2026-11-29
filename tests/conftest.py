"""The test run's set-up: OPENDMR_REQUIRE checked before anything runs. Helpers are in tests/lib/testlib."""
import testlib

pytest_plugins = ['pytester']  # tests/selftest runs small pytest sessions of its own


def pytest_configure(config):
    testlib.check_require(config)
