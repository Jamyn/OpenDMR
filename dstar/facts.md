# D-STAR DV: the air interface

From JARL's D-STAR standard, **STD 7.0** (Japanese, `data/spec/STD7_0.pdf`, from <https://www.jarl.com/d-star/STD7_0.pdf>;
pages given as "p."). Everything here was checked against a real transmission (the hotspot's MMDVM modem, which codes
the header itself) or real AMBE frames (ircDDBGateway's announcement files) — see "Verified" at each part. DSD's
`dstar_header.c` is GPL (from ON1ARF) and was not used; its `dstar.c` / `dstar_const.h` are ISC.

## Modulation (p. 22, 83)

- GMSK, 4800 bit/s, BT 0.5. A 1 is a positive frequency deviation (Ap1.5).
- Each byte is sent LSB first (Ap1.4). The bit sync and frame sync are written in the standard in the order sent.
- Verified: the hotspot's transmission through our discriminator, polarity +1 (a 1 above the mean).

## Frames (p. 22 – 25)

| Part | Bits | Content |
|---|---|---|
| Bit sync | 64 (standard) | `1010…` (GMSK) |
| Frame sync | 15 | `111011001010000` |
| Radio header | 660 | 41 bytes coded (below) |
| Voice frames | 96 each, 20 ms | 72 bits AMBE + 24 bits slow data ("data frame") |
| End | 48 | bit sync 32 bits + `000100110101111` + `0` |

- The data sync replaces the slow data of the first voice frame and then every 21st:
  `101010101011010001101000` (10 bits of bit sync + the 7-bit M-sequence `1101000` twice; p. 25). As bytes received LSB
  first: `55 2D 16`.
- 21 frames = a superframe, 420 ms.

## Radio header (p. 22 – 24, 84 – 85)

41 bytes: flag 1, flag 2, flag 3, RPT2 (8, the destination repeater), RPT1 (8, the departure repeater), YOUR (8), MY1
(8), MY2 (4), P_FCS (2). Callsigns in ASCII, space padded; simplex: RPT1 = RPT2 = `DIRECT`.

- Flag 1: bit 7 data / voice, bit 6 via a repeater, bit 5 interruption, bit 4 control, bit 3 urgent, bits 2 – 0 the
  control codes (111 repeater control, 110 auto reply, 100 resend request, 011 ACK, 010 no reply, 001 relay
  unavailable, 000 NULL).
- **P_FCS**: CRC-CCITT `x^16 + x^12 + x^5 + 1`, bits LSB first (reflected, 0x8408), start `FFFF`, result inverted,
  low byte first: the X.25 / AX.25 CRC (`CRC16_AX25` in `src/services/crc.c`).
- **Convolutional code** (Ap2.1, the figure on p. 84): rate 1/2, constraint length 3, G1 = 1 + D + D², G2 = 1 + D²,
  G1's bit first. Registers zero at the start, the 41 bytes in LSB first, then 2 zero bits: (328 + 2) × 2 = 660.
  (The text's "generator 0x8408" is the CRC's, a mistake in the standard; the figure is right.)
- **Interleave** (Ap2.2, the table on p. 85): coded bit k is in row k mod 24, column k div 24 (28 columns; rows 0 – 11
  have 28 bits, rows 12 – 23 have 27); the rows are sent one after another.
- **Scrambler** (Ap1.1, 1.3): `x^7 + x^4 + 1`, all ones at the start, over the 660 bits after the interleave; the bit
  sync and frame sync are not scrambled.
- Verified: the MMDVM-coded header from the hotspot: 0 bits wrong for the Viterbi, P_FCS right, all fields.

## Voice (p. 25)

- 72 bits a frame, "AMBE-2020 (with FEC) or a compatible mode": AMBE 3600x2400 (2400 bit/s of speech, 1200 of FEC).
  The 72 bits are the vocoder's own frame: Golay(24,12) on C0, Golay(23,12) on C1 (XOR a PN sequence seeded by C0's
  data), C2 11 and C3 14 bits unprotected; the order of the 72 bits is dsd's `dW` / `dX` on the bits as received
  (each byte LSB first). The air interface adds nothing (no scrambling of the voice).
- Silence (p. 62, 67): `9E 8D 32 88 26 1A 3F 61 E8`.
- Verified: ircDDBGateway's `en_GB.ambe` (2444 frames): 0 Golay corrections with mbelib and with ours; the hotspot's
  frames received as sent.

## Slow data (p. 59 – 68)

- The 24 bits of each frame except the sync frames, **scrambled** with the first 24 bits of the Ap1 sequence:
  bytes `70 4F 93` (verified: those are the PN's first 24 bits LSB first).
- Two frames (1 + 2, 3 + 4, … 19 + 20 after the sync) make a 6-byte block; its first byte is the **mini header**:
  `3x` simple data (x bytes, 1 – 5; D-PRS / GPS), `4x` the message, part x (0 – 3, 5 characters each: 20 characters),
  `5x` the header resent (x bytes), `66` no data, `8x` / `9x` fast data, `Cx` code squelch.
- The header resent: the 41 bytes (no FEC) over the blocks after the sync, every 420 ms.
- Packet loss on a gateway (p. 67): silence frames and slow data `E7 84 76`.

## Not used yet

Fast data (chapter 7), D-PRS (chapter 6.7), code squelch, the data packet frame (TCP/IP), the gateway protocol.
