"""testlib.cc: the compiler found and checked, C programs built with one flag set and run with a time limit"""
import os
import re
import stat
import sys

import pytest

from testlib import HINTS, cc, platform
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


def test_two_programs_with_one_name_are_refused(check_c, tmp_path):
    check_c(program(tmp_path / 'a', 'int main(void) { return 0; }\n', name='selftest_same_name'))
    with pytest.raises(pytest.fail.Exception) as e:  # not the first one's executable run again
        check_c(program(tmp_path / 'b', 'int main(void) { return 1; }\n', name='selftest_same_name'))
    assert 'two C programs are named selftest_same_name' in str(e.value)


def test_hanging_program_fails_after_timeout(compiler, tmp_path):
    exe = build_c(compiler, program(tmp_path, 'int main(void) { for (;;) {} }\n'), tmp_path)
    with pytest.raises(pytest.fail.Exception) as e:
        run_c(compiler, exe, timeout=1)
    assert 'did not finish in 1' in str(e.value)


def test_a_compiler_that_hangs_on_dumpmachine_is_no_compiler(compiler, monkeypatch):
    real = cc.subprocess.run

    def run(cmd, *args, **kwargs):
        if '-dumpmachine' in cmd:
            raise cc.subprocess.TimeoutExpired(cmd, kwargs.get('timeout'))
        return real(cmd, *args, **kwargs)
    monkeypatch.setattr(cc.subprocess, 'run', run)
    monkeypatch.setenv('GCC', compiler.path)
    with pytest.raises(NoCompiler) as e:
        find_gcc()
    assert 'does not answer -dumpmachine' in str(e.value)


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
    r = run_c(compiler, build_c(compiler, prog, tmp_path))
    # UBSan's bounds check fires first on gcc; ASan's report where it does not
    assert r.returncode != 0 and re.search(r'runtime error: index 2 out of bounds|AddressSanitizer: global-buffer-overflow',
                                           r.stderr), r.stderr


REQUIRE_COMPILER = 'from testlib.cc import NoCompiler, require_compiler\n\ndef test_it():\n' \
                   '    require_compiler(NoCompiler("probe said no"))\n'


def test_a_compiler_that_was_asked_for_fails_instead_of_skipping(inner, monkeypatch):
    monkeypatch.setenv('GCC', '/no/such/gcc')
    result = inner(REQUIRE_COMPILER)
    result.assert_outcomes(failed=1)
    assert 'GCC=/no/such/gcc' in result.stdout.str() and 'apt install' not in result.stdout.str()


def test_no_compiler_at_all_skips_with_the_hint(inner, monkeypatch):
    monkeypatch.delenv('GCC', raising=False)
    result = inner(REQUIRE_COMPILER)
    result.assert_outcomes(skipped=1)
    out = result.stdout.str()
    assert 'test_it.py' in out and 'probe said no' in out and HINTS['gcc'][platform()] in out, out


def test_a_probe_file_that_cannot_be_removed_is_left_behind(compiler, monkeypatch):
    # on Windows an antivirus scanner may still hold the probe .exe just after it ran
    real_unlink = os.unlink

    def locked(path, *args, **kwargs):
        if os.path.basename(str(path)).startswith('probe'):
            raise PermissionError(13, 'locked by another process', str(path))
        return real_unlink(path, *args, **kwargs)
    monkeypatch.setattr(os, 'unlink', locked)
    monkeypatch.setenv('GCC', compiler.path)
    assert find_gcc().path == compiler.path


def test_a_link_failure_names_what_is_missing_and_where_it_is_used(compiler, tmp_path):
    source = ('void missing_fake(void);\nextern int missing_table[];\n'
              'int main(void) { missing_fake(); return missing_table[0]; }\n')
    with pytest.raises(BuildError) as e:
        build_c(compiler, program(tmp_path, source, name='uses'), tmp_path)
    assert list(e.value.missing) == ['missing_fake', 'missing_table'], e.value.output
    summary = e.value.summary('uses')
    assert summary.startswith('uses did not link') and 'missing_fake' in summary and 'missing_table' in summary
    assert 'collect2' not in summary  # the names, not the linker's lines


def test_a_compile_error_keeps_the_compiler_output(compiler, tmp_path):
    with pytest.raises(BuildError) as e:
        build_c(compiler, program(tmp_path, 'int main(void) { return undefined_name; }\n'), tmp_path)
    assert not e.value.missing and 'undefined_name' in e.value.summary('prog')


@pytest.mark.parametrize('output, missing', [
    ("/usr/bin/ld: /tmp/cc1.o: in function `draw':\nvfo_screen.c:(.text+0x1f): undefined reference to `dstar_call'\n"
     "/usr/bin/ld: lockouts.c:(.text+0x26eb): undefined reference to `SOUND_ERROR'\n",
     {'SOUND_ERROR': ['lockouts.c'], 'dstar_call': ['vfo_screen.c']}),
    ("C:/msys64/ucrt64/bin/ld.exe: C:\\Temp\\cc2.o:vfo_screen.c:(.text+0x1f): undefined reference to `dstar_call'\n"
     "C:/msys64/ucrt64/bin/ld.exe: C:\\Temp\\cc2.o:home.c:(.text+0x9): undefined reference to `dstar_call'\n",
     {'dstar_call': ['home.c', 'vfo_screen.c']}),
    ('ld.lld: error: undefined symbol: radio_monitor\n', {'radio_monitor': []}),
    ('Undefined symbols for architecture arm64:\n  "_radio_monitor", referenced from:\n      _draw in cc3.o\n',
     {'radio_monitor': []}),
], ids=['gnu', 'mingw', 'lld', 'macos'])
def test_missing_names_from_each_linker(output, missing):
    assert BuildError(output).missing == missing
    assert 'did not link, nothing defines' in BuildError(output).summary('prog')
    assert 'referenced' not in BuildError(output).summary('prog')


def test_a_multiple_definition_is_kept_beside_the_missing_names():
    # a merge also defines what a test faked: both kinds of line come in one link
    output = ("/usr/bin/ld: /tmp/cc1.o: in function `draw':\n"
              "vfo_screen.c:(.text+0x1f): undefined reference to `dstar_call'\n"
              "/usr/bin/ld: /tmp/cc2.o: in function `radio_monitor':\n"
              "radio.c:(.text+0x0): multiple definition of `radio_monitor'; /tmp/cc3.o:fakes.c:(.text+0x0): first "
              "defined here\n"
              "collect2: error: ld returned 1 exit status\n")
    summary = BuildError(output).summary('prog')
    assert summary.startswith('prog did not link, nothing defines: dstar_call')
    assert "multiple definition of `radio_monitor'" in summary and 'collect2' not in summary


BUILD_FAILS_IN_XFAIL = ('import pytest\n'
                        'from testlib.cc import BuildError, build_failed\n'
                        '\n'
                        '@pytest.mark.xfail(strict=True, reason="a bug this test pins")\n'
                        'def test_pins_a_bug():\n'
                        '    build_failed(BuildError("undefined reference to `gone\'"), "prog")\n'
                        '\n'
                        '@pytest.mark.xfail(strict=True, reason="a bug this test pins")\n'
                        'def test_still_a_bug():\n'
                        '    assert False\n')


def test_a_program_that_did_not_build_is_no_expected_failure(inner):
    result = inner(BUILD_FAILS_IN_XFAIL + BUILD_FAILS_TWICE, conftest="pytest_plugins = ['testlib.cc']\n")
    result.assert_outcomes(failed=3, xfailed=1)
    out = result.stdout.str()
    summary = out[out.index('C programs that did not build'):]
    assert summary.count('prog did not link, nothing defines: gone') == 1, out
    assert summary.count('other did not build') == 1, out


BUILD_FAILS_TWICE = ('\n@pytest.mark.parametrize("n", [1, 2])\n'
                     'def test_another_program(n):\n'
                     '    build_failed(BuildError("x.c:1: error: expected"), "other")\n')
