"""Checks on how the tests are written, loaded as a plugin (tests/conftest.py pytest_plugins).

An expected failure must say which failure it expects. A bare xfail is met by any failure: a crash, another check
failing, a scenario renamed away. The bug it pins could be fixed, or a new one could appear, and the run would still
report one expected failure. testlib.known_fault.fault() names the checks the bug breaks; xfail(raises=...) names
the exception. The self-tests (tests/selftest/) test xfails themselves and are left alone.
"""
import pytest


def _named(item):
    return any(mark.kwargs.get('raises') for mark in item.iter_markers('xfail'))


@pytest.hookimpl(hookwrapper=True)
def pytest_runtest_makereport(item, call):
    outcome = yield
    rep = outcome.get_result()
    if getattr(rep, 'wasxfail', None) is None or 'selftest' in item.path.parts or _named(item):
        return
    rep.outcome = 'failed'
    rep.longrepr = ('%s: an expected failure that does not name the failure it expects (%s). Any failure meets it. '
                    'Use testlib.known_fault.fault() with the checks the bug breaks, or xfail(raises=...).'
                    % (item.nodeid, rep.wasxfail or 'pytest.xfail()'))
    del rep.wasxfail
