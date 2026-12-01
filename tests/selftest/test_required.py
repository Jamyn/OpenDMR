"""testlib.required: a required test module counts only when at least one of its tests passed"""
from testlib.required import missing, module

REPORT = '''<testsuites><testsuite>
<testcase classname="tests.codeplug.test_bands" name="test_bands"/>
<testcase classname="tests.tools.test_release.ReleasePackTests" name="test_pack"/>
<testcase classname="tests.selftest.test_cc" name="test_posix_only"><skipped/></testcase>
<testcase classname="tests.modules.test_p25" name="test_p25[imbe]"><failure/></testcase>
</testsuite></testsuites>'''
REQUIRED = {'test_bands': 'bands', 'test_release': 'release', 'test_cc': 'runner', 'test_p25': 'p25',
            'test_gone': 'a module no longer collected'}


def test_module_name_wherever_the_file_is():
    assert module('tests.codeplug.test_bands') == 'test_bands'
    assert module('tests.tools.test_release.ReleasePackTests') == 'test_release'


def test_skipped_failed_and_absent_modules_are_missing(tmp_path):
    report = tmp_path / 'results.xml'
    report.write_text(REPORT)
    assert [name for name, _ in missing(str(report), REQUIRED)] == ['test_cc', 'test_p25', 'test_gone']
