"""Frame file for the hotspot's test transmitter (pistar-signal-gen, D-Star):

  DSTARH 41 <header>        the radio header, plain (the modem adds FEC, interleave, scrambling)
  DSTARD 12 <ambe + slow>   9 bytes AMBE + 3 bytes slow data as on air (sync every 21 frames, else scrambled)

Voice: ircDDBGateway's announcement file (data/en_GB.ambe: "AMBE" + 9-byte frames). Slow data: the 20-character
message (mini headers 0x40-0x43, 5 characters each), then 0x66 filler.

  python dstar/py/make_tx.py data/en_GB.ambe out.txt [--frames N] [--my1 N0CALL] [--text "..."]
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import dstar  # noqa: E402


def slow_blocks(text):
    """Plain 3-byte slow data halves after each sync: the message (4 blocks of 6 bytes), then filler."""
    t = text.ljust(20)[:20].encode("ascii")
    out = []
    for i in range(4):
        blk = bytes([0x40 | i]) + t[5 * i:5 * i + 5]
        out += [blk[:3], blk[3:]]
    return out


def resend_blocks(h):
    """The header resent (41 bytes: 8 blocks of 5 + 1 of 1, mini headers 0x55 / 0x51), 3-byte halves, 18 frames."""
    out = []
    for i in range(0, 41, 5):
        part = h[i:i + 5]
        blk = (bytes([0x50 | len(part)]) + part).ljust(6, b"\x66")
        out += [blk[:3], blk[3:]]
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ambe")
    ap.add_argument("out")
    ap.add_argument("--frames", type=int, default=0, help="voice frames (0: the whole file)")
    ap.add_argument("--my1", default="N0CALL")
    ap.add_argument("--my2", default="DM32")
    ap.add_argument("--text", default="OpenDMR D-STAR test")
    ap.add_argument("--late", type=int, default=0,
                    help="late entry: no header, the first LATE voice frames left out (the frames keep their places)")
    ap.add_argument("--resend", action="store_true",
                    help="the slow data resends the header in every superframe (instead of the message)")
    a = ap.parse_args()

    raw = open(a.ambe, "rb").read()
    assert raw[:4] == b"AMBE"
    voice = [raw[k:k + 9] for k in range(4, len(raw) - 8, 9)]
    if a.frames:
        voice = (voice * (a.frames // len(voice) + 1))[:a.frames]
    h = dstar.make_header(a.my1, a.my2)
    msg = resend_blocks(h) if a.resend else slow_blocks(a.text)
    with open(a.out, "w") as f:
        if not a.late:
            f.write("DSTARH 41 %s\n" % h.hex().upper())
        for n, v in enumerate(voice):
            if n < a.late:
                continue
            k = n % 21
            if k == 0:
                slow = dstar.bits_to_bytes(dstar.DATA_SYNC)
            else:
                plain = msg[k - 1] if k - 1 < len(msg) else b"\x66\x66\x66"
                slow = bytes(x ^ y for x, y in zip(plain, dstar.SLOW_DATA_PN))
            f.write("DSTARD 12 %s\n" % (v + slow).hex().upper())
    print("%s: header %s, %d voice frames (%.1f s)" % (a.out, dstar.header_fields(h), len(voice), len(voice) * 0.02))


if __name__ == "__main__":
    main()
