"""testlib.guards: an expected failure must name the failure it expects, or it fails"""

CONFTEST = 'pytest_plugins = ["testlib.guards"]\n'
SOURCE = ('import pytest\n\n'
          '@pytest.mark.xfail(strict=True, reason="bare")\ndef test_bare():\n    assert 0\n\n'
          'def test_added_at_run_time(request):\n'
          '    request.node.add_marker(pytest.mark.xfail(strict=True, reason="bare"))\n    assert 0\n\n'
          'def test_imperative():\n    pytest.xfail("bare")\n\n'
          '@pytest.mark.xfail(strict=True, raises=ZeroDivisionError, reason="named")\ndef test_named():\n    1 / 0\n')


def test_a_bare_expected_failure_fails_and_a_named_one_stays_expected(inner):
    result = inner(SOURCE, conftest=CONFTEST)
    result.assert_outcomes(failed=3, xfailed=1)
    assert 'does not name the failure it expects' in result.stdout.str()
