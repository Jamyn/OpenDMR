"""DMR layer 2 (src/services/dmr_l2.c) beyond tests/dmr/test_lc.py: the SYNC patterns, EMB (QR (16,7,6)), Slot Type
error correction, TACT (Hamming (7,4)), the voice burst layout, the embedded LC and its checksum, CRC-CCITT with the
CSBK and data header masks, the message CRC-32, and the BPTC / RS decoders' limits. The vectors are made without the
firmware by tests/tx_core/make_l2_vectors.py; the C test is tests/tx_core/dmr_l2_more_test.c."""
import pytest

from testlib.cc import CProgram

DMR_L2 = CProgram('dmr_l2_more', sources=('tests/tx_core/dmr_l2_more_test.c', 'src/services/dmr_l2.c',
                                         'src/services/crc.c'),
                  includes=('src/services',))

SCENARIOS = ('sync', 'emb', 'slot_type', 'tact', 'voice', 'emb_lc', 'crc', 'limits')


@pytest.mark.parametrize('scenario', SCENARIOS)
def test_dmr_l2_more(check_c, scenario):
    check_c(DMR_L2, args=(scenario,))
