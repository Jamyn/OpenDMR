"""The FD68xx transceiver drivers (src/drivers/trx.c, trx_fd68xx.c, trx_fd6818.c, trx_fd6818b.c) over a register file in
place of the chip's SPI: the AFC (0x73) after each mode switch (#491), the IF bandwidth (0x43) in each mode, narrow and
wide (#510: the digital modes' 25 kHz for NXDN96). The C test is tests/trx/trx_fd68xx_test.c."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import plain, run

TRX = CProgram(
    'trx_fd68xx',
    sources=('tests/trx/trx_fd68xx_test.c', 'src/drivers/trx.c', 'src/drivers/trx_fd68xx.c',
             'src/drivers/trx_fd6818.c', 'src/drivers/trx_fd6818b.c', 'tests/lib/c/scenario.c'),
    includes=('tests/lib/c', 'src/drivers', 'src/services', 'src/dmr', 'src/hal', 'src/config', 'src/ui',
              'src/freertos/include', 'src/freertos/portable/CK803'),
    flags=('-Wno-asm-operand-widths',),  # clang: the CK803 port's inline asm, never run here
)

AFC = ('fd6818_afc', 'fd6818b_afc')
BANDWIDTH = ('fd6818_bandwidth', 'fd6818b_bandwidth')


@pytest.mark.parametrize('scenario,checks', plain(AFC))
def test_trx_afc(check_c, scenario, checks):
    run(check_c, TRX, scenario, checks)


@pytest.mark.parametrize('scenario,checks', plain(BANDWIDTH))
def test_trx_bandwidth(check_c, scenario, checks):
    run(check_c, TRX, scenario, checks)


# The frequency correction (freq_cal.h): every frequency word, receive, transmit and the DMR bursts
CORRECTION = ('fd6818_correction', 'fd6818b_correction')


@pytest.mark.parametrize('scenario,checks', plain(CORRECTION))
def test_trx_correction(check_c, scenario, checks):
    run(check_c, TRX, scenario, checks)
