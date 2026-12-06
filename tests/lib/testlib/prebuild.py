"""Builds the selected tests' C programs in parallel before the first test runs (a plugin: tests/conftest.py).

Building is most of a run's time, and each program is one gcc call, so a few run at once. Only module-level
CProgram objects are known before the tests run; check_c builds any other program itself, as before.
OPENDMR_BUILD_JOBS sets how many builds run at once (default: the CPUs, at most 4; 1 builds each when first used).
"""
import os

import pytest
from concurrent.futures import ThreadPoolExecutor

from testlib.cc import BuildError, CProgram, NoCompiler, build_c, find_gcc

_pool = None
_cc = None    # the compiler the builds used: check_c takes them only if its own is the same
_builds = {}  # program name -> (CProgram, Future of the executable's path)


def jobs():
    value = os.environ.get('OPENDMR_BUILD_JOBS', '').strip()
    if value:
        try:
            return max(1, int(value))
        except ValueError:
            raise pytest.UsageError('OPENDMR_BUILD_JOBS=%s: give a number of builds at once' % value)
    return min(os.cpu_count() or 1, 4)


def _programs(items):
    """the module-level programs of the modules that have selected tests, in the order the tests use them"""
    found, seen = [], set()
    for item in items:
        module = getattr(item, 'module', None)
        if module is None or module.__name__ in seen:
            continue
        seen.add(module.__name__)
        found.extend(v for v in vars(module).values() if isinstance(v, CProgram))
    by_name = {}
    for prog in found:
        by_name.setdefault(prog.name.lower(), []).append(prog)
    # a name used by two different recipes (or two names differing in case: one file on Windows) is left to check_c,
    # which refuses it at the test
    return [p[0] for p in by_name.values() if all(q == p[0] for q in p)]


def _build(cc, prog, out):
    try:
        return build_c(cc, prog, out)
    except BuildError as e:
        return e
    except OSError as e:  # the compiler could not be started: that recipe fails, the others go on
        return BuildError('the compiler did not start: %s' % e)


def pytest_collection_finish(session):
    global _pool, _cc
    _builds.clear()  # a session of its own (pytest.main() run twice in one process)
    n = jobs()
    if n < 2 or session.config.option.collectonly:
        return
    try:
        cc = find_gcc()
    except NoCompiler:
        return  # the compiler fixture reports it at each test
    progs = _programs(session.items)
    if len(progs) < 2:
        return
    out = session.config._tmp_path_factory.mktemp('prebuilt')
    _cc = cc
    _pool = ThreadPoolExecutor(max_workers=n)
    for prog in progs:
        _builds[prog.name] = (prog, _pool.submit(_build, cc, prog, out))


def _same(a, b):
    """what the build depends on, the environment too (CPATH...) but for what pytest sets during a test"""
    def key(cc):
        return cc.path, cc.machine, cc.sanitize, {k: v for k, v in cc.env.items() if k != 'PYTEST_CURRENT_TEST'}
    return key(a) == key(b)


def take(prog, compiler):
    """the executable (or BuildError) built for prog, None when it was not prebuilt (check_c builds it then)"""
    entry = _builds.get(prog.name)
    if entry is None or entry[0] != prog or not _same(compiler, _cc):
        return None
    return entry[1].result()


def pytest_sessionfinish(session):
    global _pool
    if _pool is not None:
        _pool.shutdown(wait=True, cancel_futures=True)  # an interrupted run does not wait for unused builds
        _pool = None
    _builds.clear()
