"""LRRP positions received from other radios (src/services/lrrp.c, #397): upstream's own check dmr_soft/c/lrrp_test.c
(OpenDMR's own report through a DMR packet, documents written from the token layout, requests, other ports, cut and
unknown tokens), and fault injection over the decoder and the datagram around it (tests/messaging/lrrp_fault_test.c)."""
from testlib.cc import CProgram

SOURCES = ('src/services/lrrp.c', 'src/services/aprs_dmr.c', 'src/services/dmr_data.c', 'src/services/dmr_l2.c',
           'src/services/crc.c')
UPSTREAM = CProgram('lrrp', sources=('dmr_soft/c/lrrp_test.c',) + SOURCES, includes=('src/services',))
FAULTS = CProgram('lrrp_faults', sources=('tests/messaging/lrrp_fault_test.c',) + SOURCES, includes=('src/services',))


def test_lrrp(check_c):
    check_c(UPSTREAM)


def test_lrrp_fault_injection(check_c):
    check_c(FAULTS)
