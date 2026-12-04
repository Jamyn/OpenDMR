"""The C compiler for this computer, and C test programs built with one set of flags and run with a time limit.

The compiler is $GCC, else gcc on the PATH, else MSYS2's UCRT64 gcc on Windows. It is checked by building and running
a program, because a cross compiler (such as the firmware's csky one) builds programs this computer cannot run.
"""
import os
import re
import shutil
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path

import pytest

from testlib import ROOT, need

MSYS_GCC = 'C:/msys64/ucrt64/bin/gcc.exe'
EXE = '.exe' if os.name == 'nt' else ''
WARNINGS = ('-O2', '-Wall', '-Wextra', '-Werror')
SANITIZE = ('-fsanitize=address,undefined', '-fno-sanitize-recover=undefined')  # where the compiler has them
# OPENDMR_COVERAGE=1: gcov counters in each test program; the .gcno/.gcda files land beside it, under pytest's basetemp
COVERAGE = ('--coverage',) if os.environ.get('OPENDMR_COVERAGE') == '1' else ()


@dataclass(frozen=True)
class Compiler:
    path: str
    env: dict
    machine: str
    sanitize: bool


@dataclass(frozen=True)
class CProgram:
    """a C test program: sources and include directories relative to the repository root, and the warnings it is
    excused from (each with its reason where the program is declared)"""
    name: str
    sources: tuple
    includes: tuple = ()
    flags: tuple = ()


class NoCompiler(Exception):
    pass


# what the linker could not find: GNU ld and MinGW, lld, and macOS ld (with its leading underscore)
_UNDEFINED = (re.compile(r"(?:([\w.-]+\.c):\([^)]*\): )?undefined reference to [`'\u2018]([A-Za-z_]\w*)"),
              re.compile(r"()undefined symbol: ([A-Za-z_]\w*)"),
              re.compile(r'^\s+"_([A-Za-z_]\w*)", referenced from:', re.M))


# the lines that only repeat a missing name, where it is used, or that the link failed
_LINK_NOISE = re.compile(r"undefined reference|undefined symbol|in function [`'\u2018]|more undefined references|"
                         r"referenced (?:from|by)|^>>>|^\s+_\w+ in |symbol\(s\) not found|collect2|ld returned|"
                         r"linker command failed|Undefined symbols for architecture")


class BuildError(Exception):
    def __init__(self, output):
        super().__init__(output)
        self.output = output

    @property
    def missing(self):
        """{name: sorted source files that use it} for each function or variable no source defined"""
        found = {}
        for pattern in _UNDEFINED:
            for m in pattern.finditer(self.output):
                user, name = (None, m.group(1)) if pattern.groups == 1 else m.groups()
                found.setdefault(name, set()).update([user] if user else [])
        return {name: sorted(users) for name, users in sorted(found.items())}

    def summary(self, name):
        """One message for every test of the program. A link failure is a new dependency of the code under test, as
        a merge brings them: its names, then any other linker line (a multiple definition) as the linker wrote it"""
        missing = self.missing
        if not missing:  # the first error on the headline: it is all the run's end shows (pytest_terminal_summary)
            errors = [line.strip() for line in self.output.splitlines()
                      if re.search(r'error|multiple definition', line)]
            return '%s did not build: %s\n%s' % (name, errors[0] if errors else '', self.output)
        other = [line for line in self.output.splitlines() if line.strip() and not _LINK_NOISE.search(line)]
        return ('%s did not link, nothing defines: %s\nGive the test a fake for each, or list the source that '
                'defines it in its CProgram:\n%s\n%s' % (name, ', '.join(missing), '\n'.join(
                    '  %s%s' % (n, ' (used in %s)' % ', '.join(u) if u else '') for n, u in missing.items()),
                    ''.join(line + '\n' for line in other)))


class BuildFailed(pytest.fail.Exception):
    """pytest.fail for a test whose C program did not build: never an expected failure (pytest_runtest_makereport)"""


def build_failed(error, name):
    raise BuildFailed(error.summary(name), pytrace=False)


@pytest.hookimpl(hookwrapper=True, tryfirst=True)
def pytest_runtest_makereport(item, call):
    """A strict xfail stays a failure when its program did not build: the bug it pins was not run, so it says nothing
    (tests/conftest.py imports it)"""
    outcome = yield
    rep = outcome.get_result()
    if getattr(rep, 'wasxfail', None) is not None and call.excinfo is not None and call.excinfo.errisinstance(
            BuildFailed):
        rep.outcome = 'failed'
        del rep.wasxfail


_DID_NOT_BUILD = re.compile(r'^(\S+ did not (?:link|build)\b.*)$', re.M)


def pytest_terminal_summary(terminalreporter):
    """Each C program that did not build, once, at the end: its tests all failed for that one reason"""
    lines = []
    for rep in terminalreporter.stats.get('failed', []) + terminalreporter.stats.get('error', []):
        m = _DID_NOT_BUILD.search(getattr(rep, 'longreprtext', '') or '')  # under xdist not on the first line
        if m and m.group(1) not in lines:
            lines.append(m.group(1))
    if lines:
        terminalreporter.write_sep('=', 'C programs that did not build')
        for line in lines:
            terminalreporter.write_line(line)


def _probe(path, env, flags):
    """None when a program built with `flags` runs and returns 42, else what went wrong"""
    tmp = tempfile.mkdtemp(prefix='opendmr-probe-')
    try:
        src, exe = Path(tmp, 'probe.c'), Path(tmp, 'probe' + EXE)
        src.write_text('int main(void) { return 42; }\n')
        try:
            r = subprocess.run([path, *flags, '-o', str(exe), str(src)], capture_output=True, text=True,
                               errors='replace', env=env, timeout=120)
        except (OSError, subprocess.TimeoutExpired) as e:
            return 'the C compiler %s does not run: %s' % (path, e)
        if r.returncode:
            return 'the C compiler %s cannot build a program:\n%s' % (path, (r.stdout + r.stderr).strip())
        try:
            ran = subprocess.run([str(exe)], env=env, capture_output=True, timeout=30).returncode
        except (OSError, subprocess.TimeoutExpired) as e:
            ran = e
        if ran != 42:
            return ('%s builds programs this computer cannot run (%s): set GCC to a gcc for this computer, not the '
                    'firmware cross compiler' % (path, ran))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)  # Windows: a virus scanner may still hold the probe .exe
    return None


def find_gcc():
    path = os.environ.get('GCC') or shutil.which('gcc') or (MSYS_GCC if os.name == 'nt' and os.path.exists(MSYS_GCC)
                                                            else None)
    if not path:
        raise NoCompiler('no C compiler: gcc is not on the PATH and GCC is not set')
    env = dict(os.environ)
    if os.path.dirname(path):  # MSYS2's gcc needs its own directory on the PATH for cc1 and its DLLs
        env['PATH'] = os.path.dirname(path) + os.pathsep + env.get('PATH', '')
    problem = _probe(path, env, ())
    if problem:
        raise NoCompiler(problem)
    try:
        machine = subprocess.run([path, '-dumpmachine'], capture_output=True, text=True, errors='replace', env=env,
                                 timeout=60).stdout.strip()
    except (OSError, subprocess.TimeoutExpired) as e:
        raise NoCompiler('the C compiler %s does not answer -dumpmachine: %s' % (path, e))
    return Compiler(path, env, machine, sanitize=_probe(path, env, SANITIZE) is None)


def build_c(cc, prog, out_dir):
    exe = Path(out_dir) / (prog.name + EXE)
    cmd = [cc.path, *WARNINGS, *(SANITIZE if cc.sanitize else ()), *COVERAGE, *prog.flags,
           *(a for d in prog.includes for a in ('-I', str(ROOT / d))), '-o', str(exe),
           *(str(ROOT / s) for s in prog.sources), '-lm']
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=cc.env, timeout=300)
    except subprocess.TimeoutExpired:
        raise BuildError('the compiler did not finish in 300 s: ' + ' '.join(cmd))
    if r.returncode:
        raise BuildError((r.stdout + r.stderr).strip())
    return exe


def run_c(cc, exe, args=(), timeout=300):
    try:
        return subprocess.run([str(exe), *args], cwd=str(ROOT), env=cc.env, capture_output=True, text=True,
                              errors='replace', timeout=timeout)
    except subprocess.TimeoutExpired:
        pytest.fail('%s did not finish in %g s' % (Path(exe).stem, timeout), pytrace=False)


def require_compiler(found):
    """the Compiler, else: fail when GCC named one (it was asked for, so a skip would hide the mistake), skip with the
    install hint when nothing was found"""
    if isinstance(found, Compiler):
        return found
    if os.environ.get('GCC'):
        pytest.fail('GCC=%s: %s' % (os.environ['GCC'], found), pytrace=False)
    need('gcc', str(found))
