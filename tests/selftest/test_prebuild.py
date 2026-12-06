"""testlib.prebuild: which programs are built ahead, and how many at once"""
import types

import pytest

from testlib import prebuild
from testlib.cc import CProgram

A = CProgram('alpha', sources=('a.c',))


def items(*modules):
    return [types.SimpleNamespace(module=m) for m in modules]


def module(name, **programs):
    m = types.ModuleType(name)
    vars(m).update(programs)
    return m


def test_jobs(monkeypatch):
    monkeypatch.setenv('OPENDMR_BUILD_JOBS', '3')
    assert prebuild.jobs() == 3
    monkeypatch.setenv('OPENDMR_BUILD_JOBS', '0')
    assert prebuild.jobs() == 1  # 0 or 1: each built when first used
    monkeypatch.delenv('OPENDMR_BUILD_JOBS')
    assert 1 <= prebuild.jobs() <= 4
    monkeypatch.setenv('OPENDMR_BUILD_JOBS', 'many')
    with pytest.raises(pytest.UsageError):
        prebuild.jobs()


def test_each_selected_module_once_and_the_same_recipe_once():
    one = module('one', A=A, B=CProgram('beta', sources=('b.c',)), not_a_program='x')
    two = module('two', A=A)
    assert [p.name for p in prebuild._programs(items(one, one, two))] == ['alpha', 'beta']


def test_names_that_clash_are_left_to_check_c():
    # check_c refuses two recipes under one name; on Windows two names differing in case are one executable
    other = module('other', A=CProgram('alpha', sources=('other.c',)), C=CProgram('ALPHA', sources=('c.c',)))
    assert prebuild._programs(items(module('one', A=A), other)) == []


def test_a_prebuilt_program_is_taken_only_for_the_same_compiler(monkeypatch):
    from concurrent.futures import Future
    from testlib.cc import Compiler
    built = Future()
    built.set_result('alpha.exe')
    cc = Compiler('gcc', {}, 'x86_64-linux-gnu', True)
    monkeypatch.setattr(prebuild, '_cc', cc)
    monkeypatch.setitem(prebuild._builds, 'alpha', (A, built))
    assert prebuild.take(A, Compiler('gcc', {'PYTEST_CURRENT_TEST': 'x'}, 'x86_64-linux-gnu', True)) == 'alpha.exe'
    assert prebuild.take(A, Compiler('gcc', {}, 'x86_64-linux-gnu', False)) is None  # sanitizers: other flags
    assert prebuild.take(CProgram('alpha', sources=('other.c',)), cc) is None
    assert prebuild.take(A, Compiler('gcc', {'CPATH': '/x'}, 'x86_64-linux-gnu', True)) is None
