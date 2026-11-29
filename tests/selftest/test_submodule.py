"""testlib.need_path(): a submodule that is not checked out skips its tests with the git command, or fails them
under OPENDMR_REQUIRE"""
import pytest

from testlib import ROOT

INI = '[pytest]\npythonpath = %s\naddopts = -p no:cacheprovider\n' % (ROOT / 'tests' / 'lib').as_posix()


@pytest.mark.parametrize('require, outcome', [(None, 'skipped'), ('p25', 'failed')])
def test_missing_submodule_skips_with_hint(pytester, monkeypatch, tmp_path, require, outcome):
    if require:
        monkeypatch.setenv('OPENDMR_REQUIRE', require)
    else:
        monkeypatch.delenv('OPENDMR_REQUIRE', raising=False)
    empty = tmp_path / 'p25'
    empty.mkdir()  # git leaves an empty directory for a submodule it has not checked out
    pytester.makefile('.ini', pytest=INI)
    pytester.makepyfile(test_it='from pathlib import Path\nfrom testlib import need_path\n\n'
                                'def test_it():\n    need_path(Path(%r) / "c" / "build.sh", "p25", '
                                '"the p25 submodule is not checked out")\n' % str(empty))
    result = pytester.runpytest_subprocess('-rs')
    result.assert_outcomes(**{outcome: 1})
    assert 'git submodule update --init p25' in result.stdout.str()
