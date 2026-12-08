"""Known firmware faults as strict xfails that only the fault itself can meet.

A scenario program (one scenario per run, named on its command line) prints a FAIL line for each check that fails,
then END <failures> when the scenario ran to its end, and takes --no-dump to print nothing else. A known fault lists
the checks it breaks: the xfail is met only when the run ended normally with exit 1 and every FAIL line is one of
those checks, each of them failing. A crash, a sanitizer report, another failing check, or a cut-off run fails the
test; a fixed fault passes, and strict=True then asks for its mark to go.

A fault only a sanitizer sees stops the program before its END line: sanitized() meets its xfail only with a
sanitizer report that matches the fault's own diagnostic.
"""
import re

import pytest


class KnownFault(Exception):
    """A scenario failed exactly at the checks its firmware fault breaks (and nowhere else)."""


def fault(scenario, reason, *checks):
    """A strict xfail met only by KnownFault."""
    return pytest.param(scenario, checks, id=scenario,
                        marks=pytest.mark.xfail(strict=True, raises=KnownFault, reason=reason))


def fixed(scenario):
    """A known fault fixed upstream: kept where it was listed, run as a plain scenario (it must pass)."""
    return pytest.param(scenario, (), id=scenario)


def plain(names):
    return [pytest.param(name, (), id=name) for name in names]


def run(check_c, prog, scenario, checks=(), args=()):
    """args: the program's own arguments after the scenario's name"""
    if not checks:
        check_c(prog, args=(scenario, *args))
        return
    try:
        check_c(prog, args=(scenario, *args, '--no-dump'))
    except pytest.fail.Exception as e:
        lines = str(e).splitlines()
        fails = lines[1:-1]
        named = lambda line, c: line == 'FAIL ' + c or line.startswith('FAIL ' + c + ':')
        # all of the output (check_c keeps 60 lines): the run's end, and nothing but the named checks, each failing
        if (len(lines) < 60) and (lines[0] == '%s exit 1' % prog.name) and (lines[-1] == 'END %d' % len(fails)) and \
                fails and all(any(named(line, c) for c in checks) for line in fails) and \
                all(any(named(line, c) for line in fails) for c in checks):
            raise KnownFault(str(e)) from None
        raise


def sanitized(check_c, prog, args, diagnostic):
    """For a test marked xfail(strict=True, raises=KnownFault): met only when the program stops with a sanitizer report
    matching `diagnostic` (a regular expression: the report's kind and the firmware file, e.g.
    hotspot.c and its line). Any other failure fails the test."""
    try:
        check_c(prog, args=args)
    except pytest.fail.Exception as e:
        text = str(e)
        # check_c keeps the last 60 lines: a full tail may have lost a FAIL line before the report, so it is not met
        whole = text.count('\n') < 60  # check_c's line, then the output: 60 kept lines may be a cut tail
        if whole and re.search(diagnostic, text) and not re.search(r'^FAIL', text, re.M):  # no check failed first
            raise KnownFault(text) from None
        raise
