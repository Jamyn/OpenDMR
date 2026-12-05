"""testlib.required_modules: a required test module counts only when at least one of its tests passed, and only modules under
tests/ that exist may be required"""
from testlib.required_modules import bad_entries, missing, module

REPORT = '''<testsuites><testsuite>
<testcase classname="tests.codeplug.test_bands" name="test_bands"/>
<testcase classname="tests.tools.test_release.ReleasePackTests" name="test_pack"/>
<testcase classname="tests.selftest.test_cc" name="test_posix_only"><skipped/></testcase>
<testcase classname="tests.modules.test_p25" name="test_p25[imbe]"><failure/></testcase>
<testcase classname="tests.other.test_bands" name="test_bands"/>
</testsuite></testsuites>'''
WANT = {'tests/codeplug/test_bands.py': 'bands', 'tests/tools/test_release.py': 'release',
        'tests/selftest/test_cc.py': 'runner', 'tests/modules/test_p25.py': 'p25',
        'tests/gone/test_gone.py': 'a module no longer collected',
        'tests/dmr/test_bands.py': 'a module of the same name passing elsewhere does not count'}


def test_module_path_from_the_classname():
    assert module('tests.codeplug.test_bands') == 'tests/codeplug/test_bands.py'
    assert module('tests.tools.test_release.ReleasePackTests') == 'tests/tools/test_release.py'


def test_skipped_failed_absent_and_namesake_modules_are_missing(tmp_path):
    report = tmp_path / 'results.xml'
    report.write_text(REPORT)
    assert [name for name, _ in missing(str(report), WANT)] == [
        'tests/selftest/test_cc.py', 'tests/modules/test_p25.py', 'tests/gone/test_gone.py', 'tests/dmr/test_bands.py']


def test_only_existing_modules_under_tests_may_be_required(tmp_path):
    for path in ('tests/codeplug/test_bands.py', 'bench/test_scan.py', 'tests/codeplug/helper.py'):
        (tmp_path / path).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / path).write_text('')
    entries = dict.fromkeys(('tests/codeplug/test_bands.py', 'bench/test_scan.py', 'tests/../bench/test_scan.py',
                             'tests/codeplug/helper.py', 'tests/codeplug/test_gone.py'), 'x')
    assert [name for name, _ in bad_entries(entries, tmp_path)] == [
        'bench/test_scan.py', 'tests/../bench/test_scan.py', 'tests/codeplug/helper.py', 'tests/codeplug/test_gone.py']


def test_every_required_entry_is_a_test_module_under_tests():
    assert bad_entries() == []
