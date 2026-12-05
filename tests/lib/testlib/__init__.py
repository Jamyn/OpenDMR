"""What every test may need: the repository root, and need() for a prerequisite this computer may lack.

A missing prerequisite skips the test with the reason and the command that installs it. OPENDMR_REQUIRE (comma
separated names, or all) makes it a failure instead, so a CI run cannot pass by running nothing.
"""
import importlib.util
import os
import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[3]

HINTS = {
    'gcc': {
        'linux': 'Ubuntu: sudo apt install gcc',
        'darwin': 'macOS: xcode-select --install',
        'win32': 'Windows: MSYS2 (msys2.org), then in its UCRT64 shell: pacman -S mingw-w64-ucrt-x86_64-gcc '
                 '(C:\\msys64\\ucrt64\\bin\\gcc.exe is found by itself)',
    },
    'numpy': {
        'linux': 'Ubuntu: sudo apt install python3-numpy',
        'darwin': 'macOS: python3 -m pip install numpy',
        'win32': 'Windows: py -3 -m pip install numpy',
    },
    # the address and undefined-behaviour sanitizers, found by cc.find_gcc(); the known faults only they show need them
    'sanitizers': {
        'linux': 'Ubuntu: sudo apt install gcc (libasan and libubsan come with it)',
        'darwin': 'macOS: xcode-select --install',
        'win32': "MSYS2's UCRT64 gcc has none (OPENDMR_REQUIRE=all leaves them out on Windows)",
    },
    'p25': dict.fromkeys(('linux', 'darwin', 'win32'), 'git submodule update --init p25'),
    'vocoder': dict.fromkeys(('linux', 'darwin', 'win32'), 'git submodule update --init vocoder'),
}


def defines(path):
    """the #define NAME value lines of a firmware file whose value is a number or a sum of numbers"""
    found = {}
    for name, value in re.findall(r'^#define (\w+)[ \t]+([^/\n]*)', (ROOT / path).read_text(), re.M):
        value = value.strip()
        if re.fullmatch(r'[(\d][0-9A-Fa-fxUL +*()<]*', value):
            found[name] = eval(value.replace('UL', ''), {'__builtins__': {}})  # digits, x, + * << ( ) only
    return found


def platform():
    if sys.platform in ('win32', 'cygwin'):
        return 'win32'
    return 'darwin' if sys.platform == 'darwin' else 'linux'


def required():
    """the prerequisites OPENDMR_REQUIRE names; an unknown name is an error, so a typo cannot weaken it"""
    names = {n.strip() for n in os.environ.get('OPENDMR_REQUIRE', '').split(',') if n.strip()}
    if 'all' in names:  # MSYS2's UCRT64 gcc has no sanitizers: all on Windows is everything else
        names = (names - {'all'}) | (set(HINTS) - ({'sanitizers'} if platform() == 'win32' else set()))
    unknown = names - set(HINTS)
    if unknown:
        raise pytest.UsageError('OPENDMR_REQUIRE: no prerequisite %s (there are: all, %s)'
                                % (', '.join(sorted(unknown)), ', '.join(HINTS)))
    return names


def check_require(config):
    required()


def check_markers(items):
    """stop the run on a marker pytest.ini does not declare: a misspelt device marker would leave a test unmarked, and
    CI would run it. pytest 9 ignores --strict-markers given in addopts; pytest 8 has no strict_markers ini key."""
    if not items:
        return
    declared = {line.split(':')[0].split('(')[0].strip() for line in items[0].config.getini('markers')}
    unknown = sorted({'%s (%s)' % (m.name, item.nodeid.split('::')[0]) for item in items for m in item.iter_markers()
                      if m.name not in declared})
    if unknown:
        raise pytest.UsageError('markers not declared in pytest.ini: %s' % ', '.join(unknown))


def need(name, why):
    """skip this test because `name` is missing, or fail it when OPENDMR_REQUIRE names it"""
    __tracebackhide__ = True  # a skip or failure is reported at the test, not here
    message = '%s\n  %s' % (why, HINTS.get(name, {}).get(platform(), 'python3 -m pip install ' + name))
    if name in required():
        pytest.fail(message + '\n  (OPENDMR_REQUIRE=%s)' % os.environ['OPENDMR_REQUIRE'], pytrace=False)
    pytest.skip(message)


def need_module(module):
    __tracebackhide__ = True  # a skip or failure is reported at the test, not here
    if importlib.util.find_spec(module) is None:
        need(module, 'Python module %s is missing for %s' % (module, sys.executable))


def need_path(path, name, why):
    """need(name, why) unless `path` exists (a file a submodule or a download brings)"""
    __tracebackhide__ = True  # a skip or failure is reported at the test, not here
    if not Path(path).exists():
        need(name, why)
