"""D-STAR (src/services/dstar_core.c, dstar_demod.c) against a model of JARL's D-STAR standard (STD 7.0, the parts in
dstar/facts.md) written here, not dstar/py's: the P_FCS against the X.25 CRC's published check value, the scrambler
against the 127-bit sequence IEEE 802.11 publishes for the same polynomial, the convolutional code and the interleave
as the standard's figure and table give them. Then whole transmissions through the firmware's receiver (a call, bit
errors, a late start, lost syncs), and as GMSK through its demodulator. The C side is tests/dstar/dstar_harness.c."""
import math
import random

import pytest

from testlib import need_module
from testlib.cc import BuildError, CProgram, build_c, run_c

HARNESS = CProgram('dstar_harness',
                   sources=('tests/dstar/dstar_harness.c', 'src/services/dstar_core.c', 'src/services/dstar_demod.c',
                            'src/services/crc.c'),
                   includes=('src/services',))

# The standard's patterns, in the order sent (dstar/facts.md "Frames")
FRAME_SYNC = '111011001010000'
END = '10' * 16 + '000100110101111' + '0'
DATA_SYNC = '101010101011010001101000'
# IEEE 802.11's scrambler (x^7 + x^4 + 1) from all ones: the 127-bit sequence its standard prints
PN_80211 = ('00001110' '11110010' '11001001' '00000010' '00100110' '00101110' '10110110' '00001100' '11010100'
            '11100111' '10110100' '00101010' '11111010' '01010001' '10111000' '1111111')


def bits_lsb(data):
    """bytes as sent: each byte LSB first"""
    return ''.join(str((b >> i) & 1) for b in data for i in range(8))


def pn(n):
    """x^7 + x^4 + 1 from all ones (Ap1.1)"""
    s, out = [1] * 7, []
    for _ in range(n):
        b = s[6] ^ s[3]
        out.append(b)
        s = [b] + s[:6]
    return out


def crc_x25(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc ^ 0xFFFF


def with_fcs(h39):
    c = crc_x25(h39)
    return bytes(h39) + bytes([c & 0xFF, c >> 8])


def header(my1='VA3XYZ', my2='DM32', your='CQCQCQ', rpt1='DIRECT', rpt2='DIRECT', flags=(0, 0, 0)):
    def field(s, n):
        return s.upper().ljust(n)[:n].encode('ascii')
    return with_fcs(bytes(flags) + field(rpt2, 8) + field(rpt1, 8) + field(your, 8) + field(my1, 8) + field(my2, 4))


def header_air(h41):
    """the 660 bits on the air: convolutional code (G1 = 1 + D + D^2 first, G2 = 1 + D^2), interleave (bit k in row
    k mod 24, column k div 24; the rows sent in turn), scrambled"""
    s1 = s2 = 0
    coded = []
    for b in (int(c) for c in bits_lsb(h41) + '00'):
        coded += [b ^ s1 ^ s2, b ^ s2]
        s1, s2 = b, s1
    air = [coded[c * 24 + r] for r in range(24) for c in range(28) if c * 24 + r < 660]
    return ''.join(str(a ^ p) for a, p in zip(air, pn(660)))


def coded_index(air_position):
    """the coded bit sent at an air position (to place bit errors in the code's order)"""
    order = [c * 24 + r for r in range(24) for c in range(28) if c * 24 + r < 660]
    return order[air_position]


def flip(bits, positions):
    b = list(bits)
    for p in positions:
        b[p] = '1' if b[p] == '0' else '0'
    return ''.join(b)


SLOW_PN = bytes([0x70, 0x4F, 0x93])  # the first 24 bits of the PN, LSB first (Ap1, p. 60)


def slow_blocks(h41, msg, superframe):
    """the 10 blocks (frames 1 + 2 ... 19 + 20) of a superframe, as this model chooses to fill them: the message in
    even superframes (mini header 4x), the header resent in odd ones (5x), 66 for none"""
    none = bytes([0x66] * 6)
    if superframe % 2 == 0:
        text = msg.ljust(20)[:20].encode('ascii')
        return [bytes([0x40 | b]) + text[5 * b:5 * b + 5] for b in range(4)] + [none] * 6
    blocks = [bytes([0x55]) + h41[5 * b:5 * b + 5] for b in range(8)]
    blocks.append(bytes([0x51, h41[40]]) + bytes([0x66] * 4))
    return blocks + [none]


def slow_air(h41, msg, n):
    """frame n's 24 bits of slow data, as sent"""
    k = n % 21
    if k == 0:
        return DATA_SYNC
    block = slow_blocks(h41, msg, n // 21)[(k - 1) // 2]
    half = block[:3] if k % 2 else block[3:]
    return bits_lsb(bytes(a ^ b for a, b in zip(half, SLOW_PN)))


def voices(count, seed=1):
    r = random.Random(seed)
    return [bytes(r.randrange(256) for _ in range(9)) for _ in range(count)]


def transmission(h41, frames, msg='HELLO FROM THE TEST', preamble=64, air=None, slow=None):
    """bit sync, frame sync, the header, the voice frames with their slow data, the end"""
    out = ['10' * (preamble // 2), FRAME_SYNC, air if air is not None else header_air(h41)]
    for n, v in enumerate(frames):
        out.append(bits_lsb(v) + (slow(n) if slow else slow_air(h41, msg, n)))
    out.append(END)
    return ''.join(out)


@pytest.fixture(scope='module')
def harness(compiler, tmp_path_factory):
    try:
        exe = build_c(compiler, HARNESS, tmp_path_factory.mktemp('dstar'))
    except BuildError as e:
        pytest.fail('%s did not build:\n%s' % (HARNESS.name, e.output), pytrace=False)

    def run(*args):
        r = run_c(compiler, exe, args=[str(a) for a in args])
        assert r.returncode == 0, r.stdout + r.stderr
        return r.stdout.splitlines()
    return run


@pytest.fixture
def receive(harness, tmp_path):
    def rx(bits):
        path = tmp_path / 'bits.txt'
        path.write_text(bits)
        return [line.split() for line in harness('rx', path)]
    return rx


def voice_events(events):
    return [e for e in events if e[0] == 'VOICE']


# ---- the model checked against what is published ----

def test_model_against_published_values():
    assert crc_x25(b'123456789') == 0x906E  # CRC-16/X-25's check value (the CRC catalogue)
    assert ''.join(map(str, pn(127))) == PN_80211
    assert bits_lsb(SLOW_PN) == PN_80211[:24]
    assert bits_lsb(bytes([0x55, 0x2D, 0x16])) == DATA_SYNC  # the data sync as bytes received (facts.md)


def test_frame_sync_and_end_pattern(harness):
    out = dict(line.split() for line in harness('consts'))
    assert out == {'frame_sync': FRAME_SYNC, 'end': END}


# ---- the header ----

@pytest.mark.parametrize('h39', (bytes(39), bytes(range(39)), bytes([0xFF] * 39), header()[:39]),
                         ids=('zeros', 'counting', 'ones', 'callsigns'))
def test_p_fcs_is_the_x25_crc_low_byte_first(harness, h39):
    assert harness('fcs', h39.hex().upper()) == [with_fcs(h39).hex().upper()]


def test_header_make(harness):
    assert harness('make', 'va3xyz', 'dm32', 'CQCQCQ', 'DIRECT', 'DIRECT') == [header().hex().upper()]
    assert harness('make', 'VA3XYZ', '', '', 'VA3BPF B', 'VA3BPF G') == \
        [header(my2='', your='', rpt1='VA3BPF B', rpt2='VA3BPF G', flags=(0x40, 0, 0)).hex().upper()]


@pytest.mark.parametrize('h41', (header(), header('W1AW', 'ABCD', 'VA3BPF L', 'VA3BPF B', 'VA3BPF G', (0x40, 0, 0)),
                                 with_fcs(bytes(range(39)))), ids=('simplex', 'repeater', 'counting'))
def test_header_coded_as_the_standard(harness, h41):
    assert harness('encode', h41.hex().upper()) == [header_air(h41)]


def test_header_decoded_through_bit_errors(harness, tmp_path):
    h = header()
    air = header_air(h)
    path = tmp_path / 'header.txt'
    path.write_text(air)
    assert harness('decode', path) == ['%s 0 1' % h.hex().upper()]
    # 13 errors, each 50 coded bits from the next: every one corrected (free distance 5), each one counted
    errors = [p for p in range(660) if coded_index(p) % 50 == 10]
    path.write_text(flip(air, errors))
    assert harness('decode', path) == ['%s %d 1' % (h.hex().upper(), len(errors))]
    # a P_FCS that does not match: decoded, said not ok
    bad = h[:39] + bytes([h[39] ^ 1, h[40]])
    path.write_text(header_air(bad))
    assert harness('decode', path) == ['%s 0 0' % bad.hex().upper()]


# ---- the receiver ----

def test_a_call_received_whole(receive):
    h, frames = header(), voices(63)
    events = receive(transmission(h, frames))
    assert events[0] == ['HEADER', '1', '0', h.hex().upper()]
    voice = voice_events(events)
    assert [int(e[1]) for e in voice] == [n % 21 for n in range(63)]
    assert [e[3] for e in voice] == [v.hex().upper() for v in frames]
    assert all(e[2] == '1' for e in voice if e[1] == '0'), 'a data sync not taken for one'
    assert [' '.join(e[1:]) for e in events if e[0] == 'MSG'] == ['HELLO FROM THE TEST']
    assert [e[1] for e in events if e[0] == 'RESENT'] == [h.hex().upper()]
    assert events[-1][0] == 'END' and not [e for e in events if e[0] == 'LOST']
    # the slow data descrambled: the blocks of the model (the sync frames' as received)
    for n, e in enumerate(voice):
        k = n % 21
        if k:
            block = slow_blocks(h, 'HELLO FROM THE TEST', n // 21)[(k - 1) // 2]
            assert e[4] == (block[:3] if k % 2 else block[3:]).hex().upper(), 'frame %d' % n


def test_header_bit_errors_corrected(receive):
    h = header()
    errors = [p for p in range(660) if coded_index(p) % 40 == 7]
    events = receive(transmission(h, voices(3), air=flip(header_air(h), errors)))
    assert events[0] == ['HEADER', '1', str(len(errors)), h.hex().upper()]


def test_a_header_lost_on_the_air_comes_from_the_slow_data(receive):
    """a header beyond correction, found by hunting: dropped; the call picked up at its data sync, the header from
    the slow data"""
    h, frames = header(), voices(42)
    air = flip(header_air(h), range(100, 160))
    events = receive(transmission(h, frames, air=air))
    assert not [e for e in events if e[0] == 'HEADER']
    voice = voice_events(events)
    assert voice[0][1] == '1' and voice[0][3] == frames[1].hex().upper(), 'not picked up after the first data sync'
    assert [e[3] for e in voice] == [v.hex().upper() for v in frames[1:]]
    assert [e[1] for e in events if e[0] == 'RESENT'] == [h.hex().upper()]


def test_a_resent_header_with_a_wrong_p_fcs_is_not_taken(receive):
    """the slow data's header checked too: one with a wrong P_FCS leaves the header received"""
    h, frames = header(), voices(42)
    bad = h[:27] + b'XX9XXX  ' + h[35:]  # MY1 changed, the P_FCS not

    def slow(n):
        return slow_air(bad if n // 21 == 1 else h, 'HELLO FROM THE TEST', n)
    events = receive(transmission(h, frames, slow=slow))
    assert events[0] == ['HEADER', '1', '0', h.hex().upper()]
    assert not [e for e in events if e[0] == 'RESENT']
    assert len(voice_events(events)) == 42


def test_late_start(receive):
    """tuned in during a superframe: nothing until the next data sync, then its frames in order"""
    h, frames = header(), voices(63)
    bits = transmission(h, frames)
    start = 64 + 15 + 660 + 5 * 96 + 37  # within frame 5
    events = receive(bits[start:])
    voice = voice_events(events)
    assert voice[0][1] == '1' and voice[0][3] == frames[22].hex().upper()
    assert [e[3] for e in voice] == [v.hex().upper() for v in frames[22:]]
    assert [e[1] for e in events if e[0] == 'RESENT'] == [h.hex().upper()]


@pytest.mark.parametrize('wrong, kept', ((2, True), (3, False)))
def test_data_sync_bit_errors(receive, wrong, kept):
    """the data sync with 2 bits wrong is still one, with 3 a miss"""
    h, frames = header(), voices(43)

    def slow(n):
        bits = slow_air(h, 'HELLO FROM THE TEST', n)
        return flip(bits, range(0, 2 * wrong, 2)) if n == 21 else bits
    voice = voice_events(receive(transmission(h, frames, slow=slow)))
    assert voice[21][1] == '0' and voice[21][2] == ('1' if kept else '0')
    assert len(voice) == 43


def test_three_data_syncs_missed_lose_the_call_until_the_next(receive):
    h, frames = header(), voices(105)
    r = random.Random(7)
    noise = {n: ''.join(r.choice('01') for _ in range(24)) for n in (21, 42, 63)}

    def slow(n):
        return noise.get(n) or slow_air(h, 'HELLO FROM THE TEST', n)
    events = receive(transmission(h, frames, slow=slow))
    lost = [i for i, e in enumerate(events) if e[0] == 'LOST']
    assert len(lost) == 1
    before = voice_events(events[:lost[0]])
    assert len(before) == 63, 'lost after %d frames, not at the third sync missed' % len(before)
    after = voice_events(events[lost[0]:])
    assert after[0][1] == '1' and [e[3] for e in after] == [v.hex().upper() for v in frames[85:]]


@pytest.mark.parametrize('wrong, ends', ((0, True), (3, True), (4, False)))
def test_end_pattern_bit_errors(receive, wrong, ends):
    h, frames = header(), voices(5)
    bits = transmission(h, frames)
    end_at = len(bits) - len(END)
    bits = flip(bits, range(end_at + 1, end_at + 1 + 4 * wrong, 4))
    events = receive(bits)
    assert (events[-1][0] == 'END') == ends
    assert len(voice_events(events)) == 5


# ---- the transmitter's slow data ----

@pytest.mark.parametrize('msg', ('HELLO FROM THE TEST', ''), ids=('message', 'none'))
def test_tx_slow_data_as_the_standard(harness, msg):
    """the firmware's slow data: the data sync every 21st frame, the message (4x) in even superframes, the header
    resent (5x) otherwise, scrambled; each block as the model makes it (the model's schedule is the firmware's)"""
    h = header()
    got = harness('slow', h.hex().upper(), msg, 84)
    for n, g in enumerate(got):
        k = n % 21
        if k == 0:
            assert g == '552D16'
            continue
        superframe = (n // 21) if msg else 1  # no message: the header in every superframe
        block = slow_blocks(h, msg, superframe)[(k - 1) // 2]
        half = block[:3] if k % 2 else block[3:]
        assert g == bytes(a ^ b for a, b in zip(half, SLOW_PN)).hex().upper(), 'frame %d' % n


# ---- GMSK through the demodulator ----

def gmsk(bits, ppm=0.0, phase=0.0, amplitude=6000, dc=1500, noise=500, seed=3):
    """the FM discriminator at 8 kHz: NRZ (a 1 positive) at 4800 bit/s through the Gaussian filter (BT 0.5), with a
    DC offset (the carrier's offset) and noise; the transmitter's clock off by ppm, its first bit at phase bits"""
    need_module('numpy')
    import numpy as np
    sps = 20  # samples a bit on the fine grid (96 kHz)
    nrz = np.repeat(np.array([1.0 if b == '1' else -1.0 for b in bits]), sps)
    b = 0.5 * 4800
    t = np.arange(-2 * sps, 2 * sps + 1) / (4800.0 * sps)
    g = np.exp(-2 * (math.pi * b * t) ** 2 / math.log(2))
    shaped = np.convolve(nrz, g / g.sum(), mode='same')
    fine_t = (np.arange(len(shaped)) + 0.5) / (4800.0 * sps * (1 + ppm * 1e-6))
    t8k = (np.arange(int(fine_t[-1] * 8000)) + phase * 8000 / 4800) / 8000.0
    x = amplitude * np.interp(t8k, fine_t, shaped) + dc
    x += np.random.default_rng(seed).normal(0, noise, len(x))
    return np.clip(np.round(x), -32768, 32767).astype('<i2').tobytes()


@pytest.fixture
def demodulate(harness, tmp_path):
    def run(samples):
        path = tmp_path / 'call.raw'
        path.write_bytes(samples)
        return [line.split() for line in harness('demod', path)]
    return run


def quiet(bits_count, seed):
    r = random.Random(seed)
    return ''.join(r.choice('01') for _ in range(bits_count))  # a carrier with nothing on it: random data


@pytest.mark.parametrize('phase', (0.0, 0.37, 0.71), ids=('on-bit', 'third', 'two-thirds'))
@pytest.mark.parametrize('ppm', (0, 100, -100))  # crystals: 20 ppm each, so twice the worst pair
def test_gmsk_call_demodulated(demodulate, phase, ppm):
    h, frames = header(), voices(42, seed=5)
    bits = quiet(240, 1) + transmission(h, frames) + quiet(240, 2)
    events = demodulate(gmsk(bits, ppm=ppm, phase=phase))
    headers = [e for e in events if e[0] == 'HEADER']
    assert headers and headers[0][1:] == ['1', '0', h.hex().upper()], headers
    assert [e[3] for e in voice_events(events)] == [v.hex().upper() for v in frames]
    assert [' '.join(e[1:]) for e in events if e[0] == 'MSG'] == ['HELLO FROM THE TEST']
    assert any(e[0] == 'END' for e in events)


def test_gmsk_inverted_is_not_a_call(demodulate):
    """a 1 is a positive deviation (Ap1.5): the call with its polarity turned gives no header, no frames"""
    h = header()
    bits = transmission(h, voices(21, seed=5))
    inverted = ''.join('1' if b == '0' else '0' for b in bits)
    events = demodulate(gmsk(inverted))
    assert not [e for e in events if e[0] in ('HEADER', 'VOICE')]
