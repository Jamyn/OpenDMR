"""testlib.need(): a missing prerequisite skips with the reason and the fix, or fails when OPENDMR_REQUIRE names it"""
import pytest

from testlib import ROOT

INI = '[pytest]\npythonpath = %s\naddopts = -p no:cacheprovider\n' % (ROOT / 'tests' / 'lib').as_posix()
NEEDS_NUMPY = 'from testlib import need\n\ndef test_it():\n    need("numpy", "x missing")\n'


@pytest.fixture
def run(pytester, monkeypatch):
    pytester.makefile('.ini', pytest=INI)

    def run(source, require=None, conftest=None):
        if require is None:
            monkeypatch.delenv('OPENDMR_REQUIRE', raising=False)
        else:
            monkeypatch.setenv('OPENDMR_REQUIRE', require)
        if conftest:
            pytester.makeconftest(conftest)
        pytester.makepyfile(test_it=source)
        return pytester.runpytest_subprocess('-rs')
    return run


def test_need_skips_by_default(run):
    result = run(NEEDS_NUMPY)
    result.assert_outcomes(skipped=1)
    assert 'x missing' in result.stdout.str()


def test_need_fails_when_required(run):
    run(NEEDS_NUMPY, require='numpy').assert_outcomes(failed=1)


def test_all_requires_everything(run):
    run(NEEDS_NUMPY, require=' all ').assert_outcomes(failed=1)


def test_unknown_require_name_stops_the_run(run):
    result = run(NEEDS_NUMPY, require='nump',
                 conftest='import testlib\n\ndef pytest_configure(config):\n    testlib.check_require(config)\n')
    assert result.ret == pytest.ExitCode.USAGE_ERROR
    assert 'nump' in result.stdout.str() + result.stderr.str()


def test_need_module_present_is_silent(run):
    run('from testlib import need_module\n\ndef test_it():\n    need_module("sys")\n').assert_outcomes(passed=1)
