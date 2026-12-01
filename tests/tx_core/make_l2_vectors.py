"""The literal vectors of tests/tx_core/dmr_l2_more_test.c, made here without the firmware (ETSI TS 102 361-1). Run it
to see them; the C test has them pasted in.

  python tests/tx_core/make_l2_vectors.py

- EMB (9.1.2, B.3.2): CC(3..0), PI, LCSS(1..0) and the QR (16,7,6) parity; the parity of each data bit from MMDVMHost's
  ENCODING_TABLE_1676 (its entries 64, 32, .., 1: 0x804F, 0x411E, 0x21B7, 0x11E2, 0x09C9, 0x04E5, 0x0273).
- TACT (9.1.4, B.3.5): AT, TC, LS(1), LS(0) with Hamming (7,4,3) H(2) = AT ^ TC ^ LS(1), H(1) = TC ^ LS(1) ^ LS(0),
  H(0) = AT ^ TC ^ LS(0), at CACH bits TX(23), TX(19), TX(15), TX(11), TX(9), TX(5), TX(1) (B.9; TX(23) sent first).
- Embedded LC (7.1.3, B.2.1): LC(71..0) into rows 0 - 6 of a 8 x 16 matrix (11 bits in rows 0 and 1, 10 in rows 2 - 6),
  the 5-bit checksum (B.3.11: the 9 octets summed, mod 31) in column 10 of rows 2 (CS(4)) - 6 (CS(0)), each row's
  Hamming (16,11,4) parity as MMDVMHost's Hamming::encode16114(), row 7 the columns' parity; sent column by column.
- CRC-CCITT (B.3.8): x^16 + x^12 + x^5 + 1, from 0, inverted, big endian; then the data type's mask (B.3.12): CSBK
  0xA5A5, data header 0xCCCC.
- CRC-32 (B.3.9): x^32 + ... (0x04C11DB7), from 0, not inverted, over the octets taken in pairs, the second of each pair
  first (an odd count padded with 0).
"""

QR_ROWS = [0x04F, 0x11E, 0x1B7, 0x1E2, 0x1C9, 0x0E5, 0x073]  # ENCODING_TABLE_1676[64 >> i] & 0x1FF


def emb(cc, pi, lcss):
    d = (cc << 3) | (pi << 2) | lcss
    p = 0
    for i in range(7):
        if (d >> (6 - i)) & 1:
            p ^= QR_ROWS[i]
    return (d << 9) | p


def cach(at, tc, lcss):
    ls1, ls0 = lcss >> 1, lcss & 1
    bits = [at, tc, ls1, ls0, at ^ tc ^ ls1, tc ^ ls1 ^ ls0, at ^ tc ^ ls0]
    w = 0
    for b, pos in zip(bits, (23, 19, 15, 11, 9, 5, 1)):
        w |= b << pos
    return w


def hamming16114(d):
    p11 = d[0] ^ d[1] ^ d[2] ^ d[3] ^ d[5] ^ d[7] ^ d[8]
    p12 = d[1] ^ d[2] ^ d[3] ^ d[4] ^ d[6] ^ d[8] ^ d[9]
    p13 = d[2] ^ d[3] ^ d[4] ^ d[5] ^ d[7] ^ d[9] ^ d[10]
    p14 = d[0] ^ d[1] ^ d[2] ^ d[4] ^ d[6] ^ d[7] ^ d[10]
    p15 = d[0] ^ d[2] ^ d[5] ^ d[6] ^ d[8] ^ d[9] ^ d[10]
    return [p11, p12, p13, p14, p15]


def emb_lc(lc, checksum=None):
    bits = [(lc[i // 8] >> (7 - i % 8)) & 1 for i in range(72)]
    cs = (sum(lc) % 31) if checksum is None else checksum
    m = [[0] * 16 for _ in range(8)]
    k = 0
    for r in range(7):
        for c in range(11 if r < 2 else 10):
            m[r][c] = bits[k]
            k += 1
        if r >= 2:
            m[r][10] = (cs >> (6 - r)) & 1
        m[r][11:16] = hamming16114(m[r][:11])
    for c in range(16):
        m[7][c] = 0
        for r in range(7):
            m[7][c] ^= m[r][c]
    frags = [0] * 4
    for t in range(128):
        if m[t % 8][t // 8]:
            frags[t // 32] |= 1 << (31 - t % 32)
    return frags


def crc_ccitt(data, mask):
    crc = 0
    for octet in data:
        crc ^= octet << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return (crc ^ 0xFFFF) ^ mask


def crc32_dmr(data):
    padded = list(data) + ([0] if len(data) % 2 else [])
    crc = 0
    for i in range(len(padded)):
        crc ^= padded[i ^ 1] << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) if crc & 0x80000000 else (crc << 1)
            crc &= 0xFFFFFFFF
    return crc


def lc(flco, options, dst, src):
    return [flco, 0, options, dst >> 16, (dst >> 8) & 0xFF, dst & 0xFF, src >> 16, (src >> 8) & 0xFF, src & 0xFF]


LCS = [lc(0, 0, 91, 3101234), lc(3, 0x20, 3101234, 2350001), lc(0, 0, 0xFFFFFF, 0xFFFFFF), lc(0, 0, 0, 0)]
CSBKS = [[0xBD, 0x00, 0x80, 0x00, 0x2F, 0x51, 0x32, 0x00, 0x00, 0x5B], [0] * 10, [0xFF] * 10]
CRC32_DATA = [[0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08], [0x48, 0x65, 0x6C, 0x6C, 0x6F], [0x5A], [0xFF, 0x00, 0x7E]]

if __name__ == '__main__':
    print('// EMB: cc, pi, lcss, codeword')
    for cc, pi, lcss in ((0, 0, 0), (1, 0, 1), (15, 1, 3), (7, 0, 2), (10, 1, 0)):
        print('    {%d, %d, %d, 0x%04X},' % (cc, pi, lcss, emb(cc, pi, lcss)))
    print('// CACH of TACT at, tc, lcss = i >> 3, (i >> 2) & 1, i & 3')
    print('    ' + ', '.join('0x%06X' % cach(i >> 3, (i >> 2) & 1, i & 3) for i in range(16)))
    print('// embedded LC: lc, fragments; then the first with a wrong checksum')
    for v in LCS:
        print('    {{%s}, {%s}},' % (', '.join('0x%02X' % x for x in v), ', '.join('0x%08X' % f for f in emb_lc(v))))
    print('    bad checksum: {%s}' % ', '.join('0x%08X' % f for f in emb_lc(LCS[0], (sum(LCS[0]) + 1) % 31)))
    print('// CRC-CCITT: data, CSBK, data header')
    for d in CSBKS:
        print('    {{%s}, 0x%04X, 0x%04X},' % (', '.join('0x%02X' % x for x in d), crc_ccitt(d, 0xA5A5),
                                             crc_ccitt(d, 0xCCCC)))
    print('// CRC-32')
    for d in CRC32_DATA:
        print('    {%d, {%s}, 0x%08X},' % (len(d), ', '.join('0x%02X' % x for x in d) or '0', crc32_dmr(d)))
