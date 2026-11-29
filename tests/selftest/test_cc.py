"""testlib.cc: the compiler found and checked, C programs built with one flag set and run with a time limit"""
import os
import stat
import sys

import pytest

from testlib.cc import BuildError, CProgram, NoCompiler, build_c, find_gcc, run_c


def program(tmp_path, source, flags=(), name='prog'):
    tmp_path.mkdir(parents=True, exist_ok=True)
    path = tmp_path / (name + '.c')
    path.write_text(source)
    return CProgram(name, sources=(str(path),), flags=flags)


def test_builds_and_runs_in_a_path_with_spaces(compiler, tmp_path):
    where = tmp_path / 'a b'
    exe = build_c(compiler, program(where, 'int main(void) { return 0; }\n'), where)
    assert run_c(compiler, exe).returncode == 0


def test_build_error_carries_compiler_output(compiler, tmp_path):
    with pytest.raises(BuildError) as e:
        build_c(compiler, program(tmp_path, 'int main(void) { return undefined_name; }\n'), tmp_path)
    assert 'undefined_name' in e.value.output


def test_warnings_are_errors(compiler, tmp_path):
    with pytest.raises(BuildError):
        build_c(compiler, program(tmp_path, 'int main(void) { int unused; return 0; }\n'), tmp_path)


def test_listed_exception_allows_a_warning(compiler, tmp_path):
    prog = program(tmp_path, 'int main(void) { int unused; return 0; }\n', flags=('-Wno-unused-variable',))
    assert run_c(compiler, build_c(compiler, prog, tmp_path)).returncode == 0


def test_hanging_program_fails_after_timeout(compiler, tmp_path):
    exe = build_c(compiler, program(tmp_path, 'int main(void) { for (;;) {} }\n'), tmp_path)
    with pytest.raises(pytest.fail.Exception) as e:
        run_c(compiler, exe, timeout=1)
    assert 'did not finish in 1' in str(e.value)


@pytest.mark.skipif(sys.platform == 'win32', reason='the stand-in compiler is a POSIX shell script')
def test_cross_compiler_is_rejected(tmp_path, monkeypatch):
    fake = tmp_path / 'fake-gcc'
    # writes a file that is not a program for this computer wherever -o points, like a cross compiler
    fake.write_text('#!/bin/sh\nwhile [ "$1" != "-o" ]; do shift; done\nprintf "\\177ELF-not-this" > "$2"\n'
                    'chmod +x "$2"\n')
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    monkeypatch.setenv('GCC', str(fake))
    with pytest.raises(NoCompiler) as e:
        find_gcc()
    assert 'cannot run' in str(e.value)


def test_sanitizers_catch_an_out_of_bounds_write(compiler, tmp_path):
    if not compiler.sanitize:
        pytest.skip('%s has no address/undefined sanitizers' % compiler.path)
    prog = program(tmp_path, 'int a[2];\nint main(int c, char **v) { (void)v; a[c + 1] = 1; return 0; }\n')
    assert run_c(compiler, build_c(compiler, prog, tmp_path)).returncode != 0
