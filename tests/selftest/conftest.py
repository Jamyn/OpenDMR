"""inner pytest sessions for the self-tests: testlib importable (through PYTHONPATH, which keeps a path with spaces
whole, unlike the ini file's pythonpath), no cache written, OPENDMR_REQUIRE as the test says"""
import os

import pytest

from testlib import ROOT


@pytest.fixture
def inner(pytester, monkeypatch):
    lib = str(ROOT / 'tests' / 'lib')
    for name in ('PYTEST_ADDOPTS', 'PYTEST_PLUGINS'):  # the outer run's options would change what the inner one does
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv('PYTHONPATH', os.pathsep.join(p for p in (lib, os.environ.get('PYTHONPATH')) if p))
    pytester.makefile('.ini', pytest='[pytest]\naddopts = -p no:cacheprovider\n')

    def run(source, require=None, conftest=None):
        if require is None:
            monkeypatch.delenv('OPENDMR_REQUIRE', raising=False)
        else:
            monkeypatch.setenv('OPENDMR_REQUIRE', require)
        if conftest:
            pytester.makeconftest(conftest)
        pytester.makepyfile(test_it=source)
        return pytester.runpytest_subprocess('-rs', timeout=120)
    return run
