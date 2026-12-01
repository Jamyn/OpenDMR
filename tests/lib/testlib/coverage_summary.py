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

    print('# Host C coverage\n')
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


if __name__ == '__main__':
    tracked = subprocess.check_output(['git', 'ls-files', '-z', '--', 'src/'], text=True)
    sources = {path for path in tracked.split('\0') if path.endswith('.c')}
    summarize(json.loads(Path(sys.argv[1]).read_text(encoding='utf-8')), sources)
