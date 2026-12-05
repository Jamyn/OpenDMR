"""testlib.need(): a missing prerequisite skips with the reason and the fix, or fails when OPENDMR_REQUIRE names it"""
import pytest

NEEDS_NUMPY = 'from testlib import need\n\ndef test_it():\n    need("numpy", "x missing")\n'


def test_need_skips_by_default(inner):
    result = inner(NEEDS_NUMPY)
    result.assert_outcomes(skipped=1)
    assert 'x missing' in result.stdout.str()


def test_need_fails_when_required(inner):
    inner(NEEDS_NUMPY, require='numpy').assert_outcomes(failed=1)


def test_all_requires_everything(inner):
    inner(NEEDS_NUMPY, require=' all ').assert_outcomes(failed=1)


def test_unknown_require_name_stops_the_run(inner):
    result = inner(NEEDS_NUMPY, require='nump',
                 conftest='import testlib\n\ndef pytest_configure(config):\n    testlib.check_require(config)\n')
    assert result.ret == pytest.ExitCode.USAGE_ERROR
    assert 'nump' in result.stdout.str() + result.stderr.str()


def test_need_module_present_is_silent(inner):
    inner('from testlib import need_module\n\ndef test_it():\n    need_module("sys")\n').assert_outcomes(passed=1)


def test_a_skip_names_the_test_not_the_helper(inner):
    skipped = [line for line in inner(NEEDS_NUMPY).stdout.lines if line.startswith('SKIPPED')]
    assert len(skipped) == 1 and 'test_it.py:' in skipped[0] and 'testlib' not in skipped[0], skipped


@pytest.mark.parametrize('system, required', (('linux', True), ('darwin', True), ('win32', False)))
def test_all_requires_the_sanitizers_except_on_windows(monkeypatch, system, required):
    import testlib
    monkeypatch.setenv('OPENDMR_REQUIRE', 'all')
    monkeypatch.setattr(testlib.sys, 'platform', system)
    assert ('sanitizers' in testlib.required()) == required


def test_need_still_skips_once_every_testlib_module_is_loaded(inner):
    """a submodule named like a testlib function hides it: need() would raise TypeError, not skip"""
    inner('import testlib.cc, testlib.known_fault, testlib.required_modules\n' + NEEDS_NUMPY).assert_outcomes(skipped=1)
