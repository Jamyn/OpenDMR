"""D-STAR DV air interface model (JARL STD 7.0; see dstar/facts.md).

Bits are lists of 0/1 in transmission order. Bytes go on the air LSB first (Ap1.4).
Run `python dstar/py/dstar.py` for the self-test.
"""

FRAME_SYNC = [1, 1, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 0, 0]          # 4.1.1 b, 15 bits
DATA_SYNC = [int(c) for c in "101010101011010001101000"]            # 4.1.2 d, slow data every 21 frames
END_PATTERN = [1, 0] * 16 + [int(c) for c in "000100110101111"] + [0]  # 4.1.2 h, 48 bits
HEADER_BYTES = 41   # flag1..3, RPT2, RPT1, UR, MY1, MY2, P_FCS
HEADER_CODED = 660  # (41 * 8 + 2) * 2
VOICE_BITS = 72
FRAME_BITS = 96     # voice + slow data, 20 ms
SILENCE = bytes.fromhex("9E8D3288261A3F61E8")  # 6.6: AMBE silence


def bytes_to_bits(data):
    return [(b >> i) & 1 for b in data for i in range(8)]


def bits_to_bytes(bits):
    out = bytearray()
    for k in range(0, len(bits) - 7, 8):
        out.append(sum(bits[k + i] << i for i in range(8)))
    return bytes(out)


# --- Ap1 scrambler: S(x) = x^7 + x^4 + 1, all ones at the start point ---------------------------------------------

def pn(n):
    s = [1] * 7
    out = []
    for _ in range(n):
        b = s[3] ^ s[6]   # taps x^4, x^7
        out.append(b)
        s = [b] + s[:6]
    return out


def scramble(bits):
    return [b ^ p for b, p in zip(bits, pn(len(bits)))]


SLOW_DATA_PN = bits_to_bytes(pn(24))  # the 3 bytes XOR-ed onto each slow data frame


# --- P_FCS: CRC-CCITT x^16 + x^12 + x^5 + 1, bits LSB first (reflected 0x8408), init 0xFFFF, result inverted ------

def crc_ccitt(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc ^ 0xFFFF


def header_with_fcs(h39):
    c = crc_ccitt(h39)
    return bytes(h39) + bytes([c & 0xFF, c >> 8])


def header_ok(h41):
    return crc_ccitt(h41[:39]) == h41[39] | (h41[40] << 8)


# --- Ap2: convolutional code r 1/2 K 3, G1 = 1 + D + D^2 (first), G2 = 1 + D^2; 24-row interleave ---------------

def conv_encode(bits):
    x1 = x2 = 0
    out = []
    for b in list(bits) + [0, 0]:
        out.append(b ^ x1 ^ x2)
        out.append(b ^ x2)
        x1, x2 = b, x1
    return out


def viterbi(coded):
    """Hard decision Viterbi for conv_encode(); returns (bits without the 2 tail bits, path metric)."""
    inf = 1 << 30
    metric = [0, inf, inf, inf]  # state = (x1 << 1) | x2
    paths = [[], [], [], []]
    for k in range(0, len(coded), 2):
        r0, r1 = coded[k], coded[k + 1]
        nm = [inf] * 4
        np_ = [None] * 4
        for s in range(4):
            if metric[s] >= inf:
                continue
            x1, x2 = s >> 1, s & 1
            for b in (0, 1):
                d = ((b ^ x1 ^ x2) != r0) + ((b ^ x2) != r1)
                t = (b << 1) | x1
                if metric[s] + d < nm[t]:
                    nm[t] = metric[s] + d
                    np_[t] = paths[s] + [b]
        metric, paths = nm, np_
    return paths[0][:-2], metric[0]


def interleave(coded):
    """Coded bit k sits in column k // 24, row k % 24; rows are sent one after another (Ap2.2 table)."""
    return [coded[c * 24 + r] for r in range(24) for c in range(28) if c * 24 + r < HEADER_CODED]


def deinterleave(air):
    order = [c * 24 + r for r in range(24) for c in range(28) if c * 24 + r < HEADER_CODED]
    out = [0] * HEADER_CODED
    for i, k in enumerate(order):
        out[k] = air[i]
    return out


def header_encode(h41):
    return scramble(interleave(conv_encode(bytes_to_bits(h41))))


def header_decode(air660):
    bits, errors = viterbi(deinterleave(scramble(air660)))
    h = bits_to_bytes(bits)
    return h, errors, header_ok(h)


def make_header(my1="N0CALL", my2="", ur="CQCQCQ", rpt1="DIRECT", rpt2="DIRECT", flags=(0, 0, 0)):
    f = lambda s, n: s.upper().ljust(n)[:n].encode()
    return header_with_fcs(bytes(flags) + f(rpt2, 8) + f(rpt1, 8) + f(ur, 8) + f(my1, 8) + f(my2, 4))


def header_fields(h41):
    s = lambda a, b: h41[a:b].decode("ascii", "replace")
    return {"flags": h41[0:3].hex(), "rpt2": s(3, 11), "rpt1": s(11, 19), "ur": s(19, 27),
            "my1": s(27, 35), "my2": s(35, 39)}


# --- a whole transmission ----------------------------------------------------------------------------------------

def slow_data_air(three, n):
    """Frame n's slow data (3 bytes, plain) as sent: frame 0 of every 21 is the sync, the others scrambled."""
    if n % 21 == 0:
        return DATA_SYNC
    return bytes_to_bits(bytes(a ^ b for a, b in zip(three, SLOW_DATA_PN)))


def transmission(h41, ambe_frames, preamble=64, slow=None):
    """Air bits: bit sync, frame sync, header, voice frames (9 bytes each) with slow data, end pattern."""
    bits = [1, 0] * (preamble // 2) + FRAME_SYNC + header_encode(h41)
    for n, a in enumerate(ambe_frames):
        bits += bytes_to_bits(a)
        bits += slow_data_air(slow(n) if slow else b"\x66\x66\x66", n)
    return bits + END_PATTERN


def _self_test():
    # the slow data scrambling bytes everyone uses are the first 24 bits of the Ap1 PN sequence
    assert SLOW_DATA_PN == bytes([0x70, 0x4F, 0x93]), SLOW_DATA_PN.hex()
    h = make_header("BG8AM", "DM32", "CQCQCQ")
    assert header_ok(h) and len(h) == 41
    air = header_encode(h)
    assert len(air) == HEADER_CODED
    d, e, ok = header_decode(air)
    assert d == h and e == 0 and ok
    for k in range(0, 660, 37):  # one error in 18 places: still corrected
        a = list(air)
        a[k] ^= 1
        assert header_decode(a)[0] == h
    print("self-test ok; header", header_fields(h), "fcs", h[39:].hex())


if __name__ == "__main__":
    _self_test()
