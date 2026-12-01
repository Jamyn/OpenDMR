"""testlib.check_markers(): a marker pytest.ini does not declare stops the run, so a misspelt device marker cannot leave
a test unmarked for CI to run; declared markers and pytest's own pass"""

CONFTEST = ('import testlib\n\n'
            'def pytest_configure(config):\n'
            '    config.addinivalue_line("markers", "radio: needs one radio")\n\n'
            'def pytest_collection_modifyitems(items):\n'
            '    testlib.check_markers(items)\n')


def test_a_misspelt_marker_stops_the_run(inner):
    result = inner('import pytest\n\n@pytest.mark.radios\ndef test_it():\n    pass\n', conftest=CONFTEST)
    assert result.ret != 0
    assert 'markers not declared in pytest.ini: radios (test_it.py)' in result.stderr.str()


def test_declared_and_builtin_markers_run(inner):
    result = inner('import pytest\n\n@pytest.mark.radio\n@pytest.mark.parametrize("n", (1, 2))\n'
                   '@pytest.mark.filterwarnings("ignore")\ndef test_it(n):\n    pass\n\n'
                   '@pytest.mark.xfail(strict=True)\ndef test_fails():\n    assert 0\n\n'
                   '@pytest.mark.skipif(False, reason="x")\ndef test_kept():\n    pass\n', conftest=CONFTEST)
    result.assert_outcomes(passed=3, xfailed=1)
