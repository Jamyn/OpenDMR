"""The test run's set-up: OPENDMR_REQUIRE checked before anything runs, every marker declared in pytest.ini, the C
compiler found once, and check_c to build and run a C test program. Helpers are in tests/lib/testlib."""
import pytest

import testlib
from testlib.cc import BuildError, NoCompiler, build_c, build_failed, find_gcc, require_compiler, run_c
# hooks: a test whose program did not build is no xfail, and each such program is named once at the end
from testlib.cc import pytest_runtest_makereport, pytest_terminal_summary  # noqa: F401

pytest_plugins = ['pytester', 'testlib.guards', 'testlib.prebuild']  # pytester: tests/selftest runs pytest sessions

_found = []  # [Compiler or NoCompiler], filled on first use


def _compiler():
    if not _found:
        try:
            _found.append(find_gcc())
        except NoCompiler as e:
            _found.append(e)
    return _found[0]


def pytest_configure(config):
    testlib.check_require(config)


def pytest_collection_modifyitems(items):
    testlib.check_markers(items)


def pytest_report_header(config):
    cc = _compiler()
    if isinstance(cc, NoCompiler):
        return 'compiler: none'
    return 'compiler: %s (%s), sanitizers %s' % (cc.path, cc.machine, 'on' if cc.sanitize else 'off')


@pytest.fixture(scope='session')
def compiler():
    return require_compiler(_compiler())


@pytest.fixture(scope='session')
def check_c(compiler, tmp_path_factory):
    """Build the C program once per run, pass optional command-line arguments, and fail on a nonzero exit."""
    built = {}
    out = tmp_path_factory.mktemp('c')

    def check(prog, timeout=300, *, args=()):
        if prog.name.lower() not in built:  # keyed by name, as the executable is (one file on Windows whatever the
            # case): two recipes with one name are refused
            from testlib.prebuild import take  # here: loaded as a plugin first (pytest_plugins)
            exe = take(prog, compiler)  # built in parallel before the tests ran, or None
            try:
                built[prog.name.lower()] = (prog, exe if exe is not None else build_c(compiler, prog, out))
            except BuildError as e:
                built[prog.name.lower()] = (prog, e)
        first, exe = built[prog.name.lower()]
        if first != prog:
            pytest.fail('two C programs are named %s (case aside), with different sources or flags: give each its own '
                        'name' % prog.name, pytrace=False)
        if isinstance(exe, BuildError):
            build_failed(exe, prog.name)
        r = run_c(compiler, exe, args=args, timeout=timeout)
        if r.returncode:
            tail = '\n'.join((r.stdout + r.stderr).splitlines()[-60:])
            pytest.fail('%s exit %d\n%s' % (prog.name, r.returncode, tail), pytrace=False)
    return check
