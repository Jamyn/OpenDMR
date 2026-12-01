"""Compile each in-scope firmware C file that no test built, with --coverage, so gcovr counts it at 0% instead of
leaving it out of the total. Run after a first gcovr pass and before the final one:

  python tests/lib/testlib/coverage_baseline.py first-pass.json BASETEMP

The .gcno files land in BASETEMP/baseline; a file whose test build gcovr already reports is left alone, because
merging two builds made with different flags would count some of its lines twice.
"""
import json
from pathlib import Path
import subprocess
import sys

from coverage_summary import ROOT, in_scope, tracked_sources

INCLUDES = ['tests/dmr',  # hal.h without the C-SKY psr instructions
            'vocoder/c/ambe', 'p25/c/p25', 'p25/c/imbe',
            *('src/' + d for d in ('config', 'hal', 'drivers', 'dmr', 'graphics', 'graphics/fonts', 'ui', 'ui/text',
                                   'ui/widgets', 'services', 'app', 'freertos/include', 'freertos/portable/CK803'))]


def main(report_path, basetemp):
    reported = {entry['filename'] for entry in json.loads(Path(report_path).read_text(encoding='utf-8'))['files']}
    out = Path(basetemp, 'baseline')
    out.mkdir(parents=True, exist_ok=True)
    failed = []
    for path in sorted(p for p in tracked_sources() if in_scope(p) and p not in reported):
        obj = out / (path.replace('/', '_') + '.o')
        flags = ['-c', '--coverage', '-O2', '-w', '-std=gnu11', *('-I' + i for i in INCLUDES)]
        if subprocess.run(['gcc', *flags, path, '-o', str(obj)], cwd=ROOT, capture_output=True).returncode:
            failed.append(path)
    for path in failed:
        print(f'not compiled on this computer (left out of the total): {path}')


if __name__ == '__main__':
    main(*sys.argv[1:])
