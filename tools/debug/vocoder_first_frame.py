#!/usr/bin/env python3
"""The first AMBE frame of a transmission, on the radio over the cable. Nothing is transmitted.

  python3 tools/debug/vocoder_first_frame.py PORT TREE           silence, or the last transmission's frame? 5 trials
  python3 tools/debug/vocoder_first_frame.py PORT TREE exact     vocoder/py/vocoder_bench.py exact
  python3 tools/debug/vocoder_first_frame.py PORT TREE time      vocoder/py/vocoder_bench.py time

TREE: the OpenDMR checkout the image on the radio was built in (make DEBUG=vocoder, submodules there): its ELF gives
the addresses, so another build's would hang the radio. The radio is idle on an FM channel. The first form calls
vocoderEncodeFrame() as a transmission does: a reset, 5 frames of speech into one buffer, a reset, the next speech into
the same buffer; exit status 1 when a first frame is not the silence frame. The other two run the vocoder's bench, whose
own cable commands the firmware no longer has, over the text ones (docs/cli.md); exact needs bin/ambe_cli, in
TREE/vocoder: mkdir -p bin && gcc -O2 -o bin/ambe_cli -Ic/ambe c/test/ambe_cli.c c/ambe/*.c -lm
"""
import os
import sys

if len(sys.argv) < 3:
    sys.exit(__doc__)
port, tree = sys.argv[1], os.path.abspath(sys.argv[2])
what = sys.argv[3] if len(sys.argv) > 3 else 'first'
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)), os.path.join(tree, 'vocoder', 'py')]
import dm32dbg  # noqa: E402
import elf  # noqa: E402
import radio_link  # noqa: E402

SILENCE = 'b9e881526173002a6b'
TRIALS = 5
os.makedirs(os.path.join(tree, 'vocoder', 'out'), exist_ok=True)  # the speech file's (zh6_input.py)
table = elf.symbols(os.path.join(tree, 'src', 'build', 'opendmr.elf'))


class Cable(dm32dbg.Radio):
    def __init__(self, p):  # a port already open
        self.p = p


def call(self, addr, *args):
    line = 'call 0x%x %s' % (addr, ' '.join('0x%x' % (a & 0xFFFFFFFF) for a in args))
    reply = Cable(self.p).cli(line, timeout=20, retries=1).decode()
    return int(dict(x.split('=', 1) for x in reply.split())['r0'], 16)


radio_link.symbols = lambda names: {n: table[n] for n in names}
radio_link.Link.write = lambda self, addr, data: Cable(self.p).mem_write_bytes(addr, bytes(data))
radio_link.Link.read = lambda self, addr, n: Cable(self.p).mem_read(addr, n)
radio_link.Link.call = call


def first():
    import zh6_input

    link = radio_link.Link(port, ('vocoder_sync', 'vocoderEncodeFrame', 'encoder_ready'))
    link.call(link.s['vocoder_sync'])
    pcm, out = link.scratch, link.scratch + 0x200
    speech = zh6_input.load()[160 * 100:].astype('<i2').tobytes()
    good = 0
    for t in range(TRIALS):
        link.write(out, b'\xa5' * 9)
        got = []
        for k in range(6):
            if k in (0, 5):
                link.write(link.s['encoder_ready'], b'\0')  # as vocoderReset()
            at = 320 * (7 * t + k)
            link.write(pcm, speech[at:at + 320])
            link.big_stack_call(link.s['vocoderEncodeFrame'], pcm, out)
            got.append(link.read(out, 9).hex())
        good += got[0] == SILENCE and got[5] == SILENCE
        print('%d: buffer filled with a5, 1st transmission starts %s, ends %s; 2nd starts %s%s'
              % (t, got[0], got[4], got[5], " = the 1st one's last" if got[5] == got[4] else ''))
    print('first frames silence: %d/%d' % (good, TRIALS))
    return good == TRIALS


r = dm32dbg.Radio(port)
print(r.cli('version').decode().replace('\n', ' '), 'rf_chip', r.values('state').get('rf_chip'), flush=True)
r.p.close()
if what == 'first':
    sys.exit(0 if first() else 1)
import vocoder_bench  # noqa: E402

vocoder_bench.port, vocoder_bench.symbols = port, radio_link.symbols
if what == 'exact':
    sys.exit(0 if vocoder_bench.exact() else 1)
vocoder_bench.time_it()
