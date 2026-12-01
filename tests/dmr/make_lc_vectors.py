"""The literal vectors of tests/dmr/lc_test.c, made here without the firmware: a group voice call's Voice LC header and
Terminator with LC as whole bursts (ETSI TS 102 361-1). Run it to see them; the C test has them pasted in.

  python tests/dmr/make_lc_vectors.py

- Full LC (B.3.10 / 7.1.1 of TS 102 361-2): FLCO 0 (group voice), FID 0, service options 0, destination, source.
- RS (12,9) over GF(2^8), x^8 + x^4 + x^3 + x^2 + 1, generator (x - a)(x - a^2)(x - a^3); checked here against two rows
  of Table B.18 (the rows dmr_soft/c/l2_test.c also uses). Parity masked by 96 96 96 (header), 99 99 99 (terminator).
- BPTC (196,96) (B.1.1): R(3) .. R(0) and the 96 bits in a 13 x 15 matrix after its first bit, Hamming (15,11,3) rows
  and (13,9,3) columns, interleaved to (a * 181) mod 196.
- Slot Type: colour code and data type with Golay (20,8) parity from MMDVMHost's ENCODING_TABLE_2087 (read, not run).
- The burst: info bits 0 - 97, Slot Type 10 bits, SYNC 48 bits (BS sourced data DFF57D75DF5D), Slot Type 10 bits,
  info bits 98 - 195.
"""

PRIM = 0x11D


def gf_tables():
    exp, log = [0] * 512, [0] * 256
    x = 1
    for i in range(255):
        exp[i], log[x] = x, i
        x <<= 1
        if x & 0x100:
            x ^= PRIM
    for i in range(255, 512):
        exp[i] = exp[i - 255]
    return exp, log


EXP, LOG = gf_tables()


def gf_mul(a, b):
    return 0 if (a == 0 or b == 0) else EXP[LOG[a] + LOG[b]]


def rs129_parity(msg):
    g = [1]  # (x - a)(x - a^2)(x - a^3), highest degree first
    for r in (1, 2, 3):
        g = [a ^ gf_mul(b, EXP[r]) for a, b in zip(g + [0], [0] + g)]
    rem = list(msg) + [0, 0, 0]
    for i in range(len(msg)):
        c = rem[i]
        if c:
            for j in range(1, 4):
                rem[i + j] ^= gf_mul(g[j], c)
    return rem[-3:]


assert rs129_parity([1, 0, 0, 0, 0, 0, 0, 0, 0]) == [0x1C, 0xBC, 0xFD], 'Table B.18, row 1'
assert rs129_parity([0, 0, 0, 0, 0, 0, 0, 0, 1]) == [0x0E, 0x38, 0x40], 'Table B.18, row 9'


def bits_of(data, n=8):
    return [(b >> (n - 1 - i)) & 1 for b in data for i in range(n)]


def bptc196(info12):
    d = bits_of(info12)
    m = [0] * 196
    pos = 0
    for lo, hi in ((4, 11), (16, 26), (31, 41), (46, 56), (61, 71), (76, 86), (91, 101), (106, 116), (121, 131)):
        for a in range(lo, hi + 1):
            m[a], pos = d[pos], pos + 1
    for r in range(9):  # Hamming (15,11,3) on the rows
        x = m[r * 15 + 1:r * 15 + 16]
        x[11] = x[0] ^ x[1] ^ x[2] ^ x[3] ^ x[5] ^ x[7] ^ x[8]
        x[12] = x[1] ^ x[2] ^ x[3] ^ x[4] ^ x[6] ^ x[8] ^ x[9]
        x[13] = x[2] ^ x[3] ^ x[4] ^ x[5] ^ x[7] ^ x[9] ^ x[10]
        x[14] = x[0] ^ x[1] ^ x[2] ^ x[4] ^ x[6] ^ x[7] ^ x[10]
        m[r * 15 + 1:r * 15 + 16] = x
    for c in range(15):  # Hamming (13,9,3) on the columns
        x = [m[c + 1 + 15 * a] for a in range(13)]
        x[9] = x[0] ^ x[1] ^ x[3] ^ x[5] ^ x[6]
        x[10] = x[0] ^ x[1] ^ x[2] ^ x[4] ^ x[6] ^ x[7]
        x[11] = x[0] ^ x[1] ^ x[2] ^ x[3] ^ x[5] ^ x[7] ^ x[8]
        x[12] = x[0] ^ x[2] ^ x[4] ^ x[5] ^ x[8]
        for a in range(13):
            m[c + 1 + 15 * a] = x[a]
    raw = [0] * 196
    for a in range(196):
        raw[(a * 181) % 196] = m[a]
    return raw


GOLAY_2087 = {0x11: 0xC0B8, 0x12: 0x90A5}  # MMDVMHost ENCODING_TABLE_2087[cc << 4 | data type], cc 1
SYNC_BS_DATA = 0xDFF57D75DF5D


def slot_type_bits(cc, dt):
    v = (cc << 4) | dt
    ck = GOLAY_2087[v]
    return bits_of([v, ck & 0xFF, (ck >> 8) & 0xF0])[:20]


def burst(info12, cc, dt):
    raw, st = bptc196(info12), slot_type_bits(cc, dt)
    sync = [(SYNC_BS_DATA >> (47 - i)) & 1 for i in range(48)]
    b = raw[:98] + st[:10] + sync + st[10:] + raw[98:]
    return bytes(int(''.join(map(str, b[i:i + 8])), 2) for i in range(0, 264, 8))


def full_lc(dst, src, mask):
    lc = [0, 0, 0, (dst >> 16) & 0xFF, (dst >> 8) & 0xFF, dst & 0xFF, (src >> 16) & 0xFF, (src >> 8) & 0xFF, src & 0xFF]
    return lc + [p ^ mask for p in rs129_parity(lc)]


if __name__ == '__main__':
    for name, dt, mask in (('Voice LC header', 1, 0x96), ('Terminator with LC', 2, 0x99)):
        lc = full_lc(9, 2345678, mask)
        print('%s, TG 9 from 2345678, CC 1, BS data SYNC' % name)
        print('  Full LC  ', ' '.join('%02X' % x for x in lc))
        print('  burst    ', ', '.join('0x%02X' % x for x in burst(lc, 1, dt)))
