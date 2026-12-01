"""Summarize a gcovr JSON report against the coverage goals and list tracked firmware C files absent from it.

Goals: (a) 70% of the lines in scope, (b) 80% of the lines in the high-value files. In-scope files no test builds are
counted at 0% once coverage_baseline.py has compiled them; the 50% per-file tracker stays below the goals.
"""

import fnmatch
import json
from pathlib import Path, PurePosixPath
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
SCOPE_GOAL, HIGH_VALUE_GOAL, FILE_GOAL = 0.70, 0.80, 0.50

# not in scope: third-party, startup and register-level code a host test cannot drive, and generated tables
OUT_OF_SCOPE = (
    'src/freertos/*',        # the FreeRTOS kernel
    'src/hal/*',             # clocks, interrupts, startup
    'src/graphics/fonts/*', 'src/graphics/themes/*', 'src/ui/text/text_*.c',  # generated tables
    'src/dmr/hr_c7000.c',    # the HR_C7000 chip's registers and interrupts
    'src/app/main.c',
    *('src/drivers/' + name for name in (
        'adc.c', 'backlight.c', 'keys.c', 'leds.c', 'modem.c', 'panel.c', 'rda5807.c', 'rotary.c', 'rtc.c',
        'spi0.c', 'trx.c', 'trx_fd6818.c', 'trx_fd6818b.c', 'trx_fd68xx.c', 'trx_spi.c', 'uart.c')),
)

# goal (b): the code used most, or whose failure costs most (lost settings, a wrong or stuck transmission, no DMR)
HIGH_VALUE = {
    'stored data': ('src/services/codeplug.c', 'src/services/settings.c', 'src/services/custom_data.c',
                    'src/drivers/flash.c', 'src/services/factory_cal.c', 'src/app/lockouts.c',
                    'src/services/dmr_ids.c'),
    'transmit': ('src/services/radio_tx_check.c', 'src/services/radio_tx.c', 'src/services/radio_fsm.c',
                 'src/services/radio_vox.c'),
    'DMR': ('src/services/dmr_soft.c', 'src/services/dmr_l2.c', 'src/services/dmr_data.c',
            'src/services/dmr_sms.c', 'src/services/dmr_demod.c', 'src/dmr/dmr_compat.c', 'src/dmr/dmr.c'),
    'receive, scan, dual watch': ('src/services/radio_rx.c', 'src/services/radio.c', 'src/app/dual_watch.c',
                                  'src/app/scan.c'),
    'text messages': ('src/services/sms.c',),
}


def ratio(covered, total):
    return f'{covered}/{total} ({covered / total:.1%})' if total else '—'


def in_scope(path):
    return path.startswith('src/') and not any(fnmatch.fnmatch(path, pattern) for pattern in OUT_OF_SCOPE)


def tracked_sources():
    tracked = subprocess.check_output(['git', 'ls-files', '-z', '--', 'src/'], text=True, cwd=ROOT)
    return {path for path in tracked.split('\0') if path.endswith('.c')}


def goal_line(name, paths, files, goal):
    covered = sum(files[p]['line_covered'] for p in paths if p in files)
    total = sum(files[p]['line_total'] for p in paths if p in files)
    absent = sum(p not in files for p in paths)
    met = 'met' if total and covered >= goal * total else 'not met'
    note = f'; {absent} file(s) not compiled, not counted' if absent else ''
    return f'- **{name}, {goal:.0%} goal:** {ratio(covered, total)} of lines, {met}{note}'


def summarize(report, sources):
    files = {entry['filename']: entry for entry in report['files']}
    scope = sorted(p for p in sources if in_scope(p))
    high_value = [p for group in HIGH_VALUE.values() for p in group]
    subsystems = sorted({str(PurePosixPath(path).parent) for path in sources})
    missing = sorted(sources - files.keys())
    executable = sorted(path for path in sources & files.keys() if files[path]['line_total'])
    below = sorted((path for path in executable if files[path]['line_covered'] < FILE_GOAL * files[path]['line_total']),
                   key=lambda p: files[p]['line_covered'] - files[p]['line_total'])
    at_goal = len(executable) - len(below)
    without_lines = len(sources) - len(missing) - len(executable)

    print('# Host C coverage\n')
    print(goal_line(f'(a) in scope ({len(scope)} files)', scope, files, SCOPE_GOAL))
    print(goal_line(f'(b) high value ({len(high_value)} files)', high_value, files, HIGH_VALUE_GOAL))
    print('\nOut of scope: the FreeRTOS kernel, `src/hal`, generated fonts, themes and text tables, `hr_c7000.c`,')
    print('`main.c` and register-level drivers (`OUT_OF_SCOPE` in `coverage_summary.py`).\n')

    print('## High-value files\n')
    print('| Area | File | Lines | Branches |')
    print('| --- | --- | ---: | ---: |')
    for area, paths in HIGH_VALUE.items():
        for path in paths:
            entry = files.get(path)
            lines, branches = ((ratio(entry[k + '_covered'], entry[k + '_total']) for k in ('line', 'branch'))
                               if entry else ('not compiled', '—'))
            print(f'| {area} | `{path}` | {lines} | {branches} |')

    print('\n## Per file\n')
    print(f'**{FILE_GOAL:.0%} line coverage per file.** {at_goal}/{len(sources)} tracked firmware C files meet it,')
    print(f'{len(below)} are below it, {len(missing)} are absent, and {without_lines} have no executable lines')
    print('in the report.\n')
    print('| Directory | C files reported | Lines | Branches |')
    print('| --- | ---: | ---: | ---: |')
    submodules = ('p25', 'vocoder')
    for subsystem in [*subsystems, *submodules]:
        if subsystem in submodules:
            entries = [entry for path, entry in files.items() if path.startswith(subsystem + '/')]
            c_files = str(sum(entry['filename'].endswith('.c') for entry in entries))
        else:
            tracked = {path for path in sources if str(PurePosixPath(path).parent) == subsystem}
            entries = [entry for path, entry in files.items() if str(PurePosixPath(path).parent) == subsystem]
            c_files = f'{len(tracked & files.keys())}/{len(tracked)}'
        lines, branches = (
            ratio(sum(entry[kind + '_covered'] for entry in entries),
                  sum(entry[kind + '_total'] for entry in entries))
            for kind in ('line', 'branch')
        )
        print(f'| `{subsystem}` | {c_files} | {lines} | {branches} |')

    print(f'\n## Firmware C files absent from the host report ({len(missing)})\n')
    for path in missing:
        print(f'- `{path}`' + ('' if in_scope(path) else ' (out of scope)'))

    print(f'\n## Firmware C files below {FILE_GOAL:.0%} line coverage, most uncovered lines first ({len(below)})\n')
    for path in below:
        entry = files[path]
        print(f"- `{path}` {ratio(entry['line_covered'], entry['line_total'])}"
              + ('' if in_scope(path) else ' (out of scope)'))


if __name__ == '__main__':
    summarize(json.loads(Path(sys.argv[1]).read_text(encoding='utf-8')), tracked_sources())
