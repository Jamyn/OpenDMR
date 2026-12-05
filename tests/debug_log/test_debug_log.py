"""The debug log (src/services/debug_log.c) on the production flash driver over the SPI flash simulator, and what the
owner's reader (tools/debug/debug_log.py) prints from the area it leaves."""
import importlib
import io
import sys
import types
from contextlib import redirect_stdout

import pytest

from testlib import ROOT
from testlib.cc import CProgram

DEBUG_LOG = CProgram(
    'debug_log',
    sources=('tests/debug_log/debug_log_test.c', 'tests/lib/c/flashsim.c', 'src/services/debug_log.c',
             'src/drivers/flash.c'),
    includes=('tests/lib/c', 'src/services', 'src/drivers', 'src/config', 'src/hal', 'src/freertos/include',
              'src/freertos/portable/CK803'),
    flags=('-DFLASHSIM_REAL_DEBUG_LOG',
           '-Wno-format',  # the formatter is checked with formats printf warns of (a float spec, a lone %)
           '-Wno-format-extra-args',
           '-Wno-asm-operand-widths'),  # C-SKY register asm, never called on the PC
)

RING = ('ring_fresh', 'ring_continue', 'ring_wrap', 'ring_capture', 'ring_stock', 'ring_power_cut')


def reader_prints(area, monkeypatch):
    """tools/debug/debug_log.py's main() over the area instead of a radio's cable"""
    if 'serial' not in sys.modules:  # the reader imports pyserial; its port is not used here
        monkeypatch.setitem(sys.modules, 'serial', types.SimpleNamespace(Serial=None))
    monkeypatch.syspath_prepend(str(ROOT / 'tools' / 'debug'))
    monkeypatch.delitem(sys.modules, 'debug_log', raising=False)
    reader = importlib.import_module('debug_log')
    base = reader.BASE
    monkeypatch.setattr(reader, 'read', lambda port, address, length: area[address - base:address - base + length])
    monkeypatch.setattr(reader.serial, 'Serial', lambda *a, **k: None)
    monkeypatch.setattr(sys, 'argv', ['debug_log.py', 'PORT'])
    out = io.StringIO()
    with redirect_stdout(out):
        reader.main()
    monkeypatch.delitem(sys.modules, 'debug_log')
    return out.getvalue()


@pytest.mark.parametrize('scenario', ('format', 'queue_full', 'start'))
def test_debug_log(check_c, scenario):
    check_c(DEBUG_LOG, args=(scenario,))


@pytest.mark.parametrize('scenario', RING)
def test_debug_log_ring_and_reader(check_c, tmp_path, monkeypatch, scenario):
    area, expected = tmp_path / 'area.bin', tmp_path / 'expected.txt'
    check_c(DEBUG_LOG, args=(scenario, str(area), str(expected)))
    want = expected.read_bytes().decode('utf-8')
    assert want, '%s wrote no expected reader output' % scenario  # every ring scenario says what the reader shows
    assert reader_prints(area.read_bytes(), monkeypatch) == want
