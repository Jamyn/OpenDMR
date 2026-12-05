"""Makes tests/codec2/data: an input for the Codec 2 3200 encoder (src/services/c2enc.c), frames for the decoder
(src/services/c2dec.c), and what the reference implementation (libcodec2, the codec2 package's c2enc / c2dec) makes of
them. The tests compare the firmware's codec with these files and never run libcodec2 themselves.

  python3 tests/codec2/make_codec2_cases.py   (needs numpy and codec2 on the PATH; made with codec2 1.2.0)

Rerun it only to change the cases; then commit the files it writes and say in the commit which codec2 it used.

  speech.raw      8 kHz 16 bit: a synthetic talker (vowels from a pulse train through formant resonators, a fricative,
                  near silence, all zeros, a DC offset, a loud vowel near full scale, a 1 kHz tone, full scale noise,
                  noise with little above 1 kHz)
  speech.bin      c2enc 3200 speech.raw speech.bin
  speech_ref.raw  c2dec 3200 speech.bin speech_ref.raw
  onset.raw       60 ms of zeros, then a vowel: the encoder's first frames (sound from its own start)
  onset.bin       c2enc 3200 onset.raw onset.bin
  pitch_start.raw one frame for the pitch tracker's first decision: two pulses, then a 60 Hz sine
  pitch_start.bin c2enc 3200 pitch_start.raw pitch_start.bin
  loud_ref.raw    c2dec 3200 of speech.bin's frames from LOUD_FROM on: the decoder's first frame a loud one
  random.bin      100 random frames (what bit errors make of a frame)
  extremes.bin    EXTREMES, each frame 3 times: the fields' lowest and highest indices (LSPs bunched at 25 Hz steps,
                  or past 4 kHz at 800 Hz steps), voiced and not
  random_ref.raw  c2dec 3200 random.bin random_ref.raw
  extremes_ref.raw c2dec 3200 extremes.bin extremes_ref.raw
  extremes_model.raw  m17/py/c2_3200_model.py extremes.bin extremes_model.raw (our float decoder, written from the
                  documentation: a second opinion where the firmware and the reference differ)
  tone_ref.raw    c2dec 3200 of the first 50 frames of m17/data/tone1k.c2 (a 1 kHz tone found for the hotspot tests)
"""
import importlib.util
import pathlib
import subprocess
import sys

if importlib.util.find_spec('numpy') is not None:  # test_codec2.py reads SEGMENTS without it
    import numpy as np

FS = 8000
HERE = pathlib.Path(__file__).resolve().parent
DATA = HERE / 'data'
ROOT = HERE.parent.parent

# the segments of speech.raw, in 20 ms frames: name, first frame, frames (test_codec2.py reads the same table)
SEGMENTS = (('quiet', 0, 10), ('male /a/', 10, 30), ('/s/', 40, 8), ('female /i/', 48, 25), ('quiet', 73, 10),
            ('zeros', 83, 5), ('DC', 88, 5), ('loud /o/', 93, 15), ('tone', 108, 10), ('full scale noise', 118, 5),
            ('quiet', 123, 7), ('low noise', 130, 12))
LOUD_FROM, LOUD_TO = 96, 108  # loud_ref.raw: frames of the loud vowel

# extremes.bin's frames: v0, v1, Wo, E, the 10 LSP indices
_MID = [7, 8] * 5
EXTREMES = tuple((1, 1, wo, e, lsp) for wo in (0, 127) for e in (0, 31)
                 for lsp in ([0] * 10, [31] * 10, [31] + _MID[1:], _MID[:9] + [31])) + \
    ((0, 0, 64, 31, [31] + _MID[1:]), (0, 0, 64, 31, [0] * 10), (1, 1, 64, 20, _MID))


def pack(v0, v1, wo, e, lsp):
    """a frame from its field indices (Gray coded as sent)"""
    word = 0
    for v, width in zip([v0, v1, wo, e] + list(lsp), [1, 1, 7, 5] + [5] * 10):
        word = (word << width) | (v ^ (v >> 1))
    return word.to_bytes(8, 'big')


def resonate(x, f, bw):
    r = np.exp(-np.pi * bw / FS)
    c = 2 * r * np.cos(2 * np.pi * f / FS)
    y = np.zeros_like(x)
    y1 = y2 = 0.0
    for i, v in enumerate(x):
        y0 = v + c * y1 - r * r * y2
        y[i] = y0
        y2, y1 = y1, y0
    return y


def vowel(frames, f0a, f0b, formants, peak):
    n = frames * 160
    ph = np.cumsum(np.linspace(f0a, f0b, n) / FS)
    x = np.zeros(n)
    x[np.nonzero(np.diff(np.floor(ph), prepend=0))] = 1.0
    for f, bw in formants:
        x = resonate(x, f, bw)
    x *= np.minimum(1, np.minimum(np.arange(n), n - np.arange(n)) / (0.03 * FS))
    return x / np.max(np.abs(x)) * peak


def noise(rng, frames, rms, high_pass, low_pass=0):
    x = rng.standard_normal(frames * 160)
    if high_pass:
        x = np.diff(x, prepend=0)
    if low_pass:  # two one-pole filters at low_pass Hz
        a = np.exp(-2 * np.pi * low_pass / FS)
        for _ in range(2):
            p, y = 0.0, np.zeros_like(x)
            for i, v in enumerate(x):
                p = a * p + (1 - a) * v
                y[i] = p
            x = y
    return x / np.sqrt(np.mean(x ** 2)) * rms


def speech():
    rng = np.random.default_rng(3200)
    parts = {
        'quiet': lambda n: noise(rng, n, 30, False),
        'male /a/': lambda n: vowel(n, 110, 140, [(730, 80), (1090, 90), (2440, 120)], 12000),
        '/s/': lambda n: noise(rng, n, 2500, True),
        'female /i/': lambda n: vowel(n, 230, 190, [(270, 60), (2290, 100), (3010, 120)], 9000),
        'zeros': lambda n: np.zeros(n * 160),
        'DC': lambda n: np.full(n * 160, 2000.0),
        'loud /o/': lambda n: vowel(n, 150, 150, [(500, 70), (1500, 90), (2500, 120)], 32000),
        'tone': lambda n: 10000 * np.sin(2 * np.pi * 1000 * np.arange(n * 160) / FS),
        'full scale noise': lambda n: np.clip(noise(rng, n, 20000, False), -32768, 32767),
        'low noise': lambda n: noise(rng, n, 3000, False, 900),  # unvoiced by its harmonics, voiced by its tilt
    }
    x = np.concatenate([parts[name](n) for name, _, n in SEGMENTS])
    return np.clip(np.round(x), -32768, 32767).astype('<i2')


def onset():
    x = np.concatenate([np.zeros(3 * 160), vowel(10, 110, 120, [(730, 80), (1090, 90), (2440, 120)], 12000)])
    return np.clip(np.round(x), -32768, 32767).astype('<i2')


def pitch_start():
    x = np.zeros(160)
    x[47:59] = -22500
    x[71] = 31500
    x[80:160] = np.round(23500 * np.sin(2 * np.pi * 60 * np.arange(80) / FS))
    return x.astype('<i2')


def codec2(*args):
    subprocess.run(['c2' + args[0], '3200', *[str(a) for a in args[1:]]], check=True, capture_output=True)


def main():
    DATA.mkdir(exist_ok=True)
    speech().tofile(DATA / 'speech.raw')
    codec2('enc', DATA / 'speech.raw', DATA / 'speech.bin')  # .bin: no header (a .c2 name gets one)
    codec2('dec', DATA / 'speech.bin', DATA / 'speech_ref.raw')
    onset().tofile(DATA / 'onset.raw')
    codec2('enc', DATA / 'onset.raw', DATA / 'onset.bin')
    pitch_start().tofile(DATA / 'pitch_start.raw')
    codec2('enc', DATA / 'pitch_start.raw', DATA / 'pitch_start.bin')
    loud = DATA / 'loud.bin'
    loud.write_bytes((DATA / 'speech.bin').read_bytes()[LOUD_FROM * 8:LOUD_TO * 8])
    codec2('dec', loud, DATA / 'loud_ref.raw')
    loud.unlink()
    np.random.default_rng(64).integers(0, 256, size=100 * 8, dtype=np.uint8).tofile(DATA / 'random.bin')
    codec2('dec', DATA / 'random.bin', DATA / 'random_ref.raw')
    (DATA / 'extremes.bin').write_bytes(b''.join(pack(*f) * 3 for f in EXTREMES))
    codec2('dec', DATA / 'extremes.bin', DATA / 'extremes_ref.raw')
    subprocess.run([sys.executable, str(ROOT / 'm17/py/c2_3200_model.py'), str(DATA / 'extremes.bin'),
                    str(DATA / 'extremes_model.raw')], check=True)
    tone = DATA / 'tone50.bin'
    tone.write_bytes((ROOT / 'm17/data/tone1k.c2').read_bytes()[:50 * 8])
    codec2('dec', tone, DATA / 'tone_ref.raw')
    tone.unlink()
    for f in sorted(DATA.iterdir()):
        print('%-16s %6d bytes' % (f.name, f.stat().st_size))


if __name__ == '__main__':
    main()
