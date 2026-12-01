"""Summarize a gcovr JSON report and list tracked firmware C files absent from it."""

import json
from pathlib import Path, PurePosixPath
import subprocess
import sys


def ratio(covered, total):
    return f'{covered}/{total} ({covered / total:.1%})' if total else '—'


def summarize(report, sources):
    files = {entry['filename']: entry for entry in report['files']}
    subsystems = sorted({str(PurePosixPath(path).parent) for path in sources})
    missing = sorted(sources - files.keys())
    executable = sorted(path for path in sources & files.keys() if files[path]['line_total'])
    below_half = [path for path in executable if 2 * files[path]['line_covered'] < files[path]['line_total']]
    at_goal = len(executable) - len(below_half)
    without_lines = len(sources) - len(missing) - len(executable)

    print('# Host C coverage\n')
    print(f'**50% line coverage goal.** {at_goal}/{len(sources)} tracked firmware C files meet it,')
    print(f'{len(below_half)} are below it, {len(missing)} are absent, and {without_lines} have no executable lines')
    print('in the report.\n')
    print('Line and branch counts cover files reported by gcovr. The C files column counts')
    print('reported files out of tracked firmware C sources in each directory.\n')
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
        print(f'- `{path}`')

    print(f'\n## Measured firmware C files below 50% line coverage ({len(below_half)})\n')
    for path in below_half:
        entry = files[path]
        print(f"- `{path}` {ratio(entry['line_covered'], entry['line_total'])}")


if __name__ == '__main__':
    tracked = subprocess.check_output(['git', 'ls-files', '-z', '--', 'src/'], text=True)
    sources = {path for path in tracked.split('\0') if path.endswith('.c')}
    summarize(json.loads(Path(sys.argv[1]).read_text(encoding='utf-8')), sources)
