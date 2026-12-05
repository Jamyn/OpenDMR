"""The firmware's Codec 2 3200 (src/services/c2enc.c, c2dec.c) against the reference implementation, libcodec2: the
files in tests/codec2/data are its encoding and decoding of the same input (make_codec2_cases.py made them; the tests
never run libcodec2). The encoder's frames field by field; the decoder's samples as waveform and level. The C side is
tests/codec2/c2_harness.c; it also runs the codec at its extremes for the sanitizers."""
import hashlib
import importlib.util
import pathlib
import sys

import pytest

from testlib import need_module
from testlib.cc import BuildError, CProgram, build_c, build_failed, run_c
from testlib.known_fault import KnownFault

if importlib.util.find_spec('numpy') is not None:
    import numpy as np  # (missing, the codec fixture's need_module says so at each test)

HERE = str(pathlib.Path(__file__).resolve().parent)
if HERE not in sys.path:
    sys.path.insert(0, HERE)
from make_codec2_cases import DATA, EXTREMES, LOUD_FROM, LOUD_TO, ROOT, SEGMENTS  # noqa: E402

HARNESS = CProgram('c2_harness',
                   sources=('tests/codec2/c2_harness.c', 'src/services/c2enc.c', 'src/services/c2dec.c'),
                   includes=('src/services',),
                   # the encoder shifts negative 64 bit sums left (two's complement, as GCC defines it)
                   flags=('-fno-sanitize=shift-base',))

FRAME = 160
QUIET = 300  # rms below which a frame is near silence: its pitch and voicing are anyone's guess


def fields(frame):
    """v0, v1, Wo, E, lsp0..9: the 3200 frame's field indices (sent Gray coded, m17/codec2-3200.md)"""
    word, pos, out = int.from_bytes(frame, 'big'), 0, []
    for width in (1, 1, 7, 5) + (5,) * 10:
        g = (word >> (64 - pos - width)) & ((1 << width) - 1)
        pos += width
        v = 0
        while g:
            v ^= g
            g >>= 1
        out.append(v)
    return out


def frames_of(data):
    assert len(data) % 8 == 0
    return [fields(data[k:k + 8]) for k in range(0, len(data), 8)]


def pcm(path):
    return np.fromfile(path, '<i2').astype(float).reshape(-1, FRAME)


def rms(x):
    return float(np.sqrt(np.mean(np.square(x))))


def db(a, b):
    """the level of rms a over rms b, dB"""
    return 20 * np.log10((a + 1) / (b + 1))


def diff_db(out, ref):
    """the difference's power over the reference's, dB (-120 for the same samples)"""
    return 10 * np.log10(max(np.mean((out - ref) ** 2), 1e-12 * max(np.mean(ref ** 2), 1)) / max(np.mean(ref ** 2), 1))


def segment(name):
    hits = [(first, first + n) for s, first, n in SEGMENTS if s == name]
    assert hits, name
    return hits


def in_segments(k, *names):
    return any(a <= k < b for name in names for a, b in segment(name))


@pytest.fixture(scope='module')
def codec(compiler, tmp_path_factory):
    need_module('numpy')
    out = tmp_path_factory.mktemp('codec2')
    try:
        exe = build_c(compiler, HARNESS, out)
    except BuildError as e:
        build_failed(e, HARNESS.name)

    def run(*args):
        r = run_c(compiler, exe, args=[str(a) for a in args])
        assert r.returncode == 0, r.stdout + r.stderr
        return r.stdout

    class Codec:
        def check(self, scenario):
            assert run(scenario).splitlines()[-1] == 'END 0'

        def encode(self, raw):
            path = out / 'enc.bin'
            run('enc', raw, path)
            return path.read_bytes()

        def decode(self, frames, boost):
            src, dst = out / 'dec_in.bin', out / 'dec_out.raw'
            src.write_bytes(frames)
            run('dec', src, dst, boost)
            assert dst.stat().st_size == len(frames) // 8 * FRAME * 2
            samples = pcm(dst)
            assert len(samples) * 8 == len(frames)  # a frame of samples for each frame
            return samples

        def phases(self, frames):
            src = out / 'phases.bin'
            src.write_bytes(frames)
            return [int(v) for v in run('phases', src).split()]
    return Codec()


@pytest.fixture(scope='module')
def ours(codec):
    """the input encoded by the firmware, and its frames beside the reference's"""
    data = codec.encode(DATA / 'speech.raw')
    return data, frames_of(data), frames_of((DATA / 'speech.bin').read_bytes()), pcm(DATA / 'speech.raw')


# --- the encoder ---

def test_encoder_frame_count(ours):
    data, mine, ref, x = ours
    assert len(mine) == len(ref) == len(x) == sum(n for _, _, n in SEGMENTS)


def test_encoder_matches_reference(ours):
    """Speech, the fricative, the loud vowel, the noises and the DC offset's first frame as the reference sends them:
    the voicing and pitch the same (both integer here), the energy to a step and the LSPs to 2 (the encoder's LPC is
    floating point, as the reference's, in another order), and nearly every frame bit for bit the same"""
    _, mine, ref, x = ours
    (dc, _), = segment('DC')
    checked = same = 0
    for k, (a, b) in enumerate(zip(mine, ref)):
        if rms(x[k]) < QUIET or in_segments(k, 'tone') or (in_segments(k, 'DC') and k != dc):
            continue
        checked += 1
        same += a == b
        assert a[:3] == b[:3], 'frame %d voicing, Wo %s, the reference %s' % (k, a[:3], b[:3])
        assert abs(a[3] - b[3]) <= 1, 'frame %d energy %d, the reference %d' % (k, a[3], b[3])
        assert max(abs(p - q) for p, q in zip(a[4:], b[4:])) <= 2, 'frame %d LSPs %s, the reference %s' % (k, a, b)
    assert checked >= 90
    assert same >= 0.95 * checked, '%d of %d frames as the reference sends them' % (same, checked)


def test_encoder_onset(codec):
    """From the encoder's own start (its history of ones, as the reference's): 60 ms of zeros, then a vowel. Every
    frame's voicing, pitch and energy as the reference sends them, its LSPs at most 2 steps apart"""
    mine, ref = frames_of(codec.encode(DATA / 'onset.raw')), frames_of((DATA / 'onset.bin').read_bytes())
    assert len(mine) == len(ref) == 13
    for k, (a, b) in enumerate(zip(mine, ref)):
        assert a[:3] == b[:3] and abs(a[3] - b[3]) <= 1, 'frame %d: %s, the reference %s' % (k, a[:4], b[:4])
        assert max(abs(p - q) for p, q in zip(a[4:], b[4:])) <= 2, 'frame %d LSPs %s, the reference %s' % (k, a, b)


def test_encoder_pitch_start(codec):
    """The pitch tracker's first decision, from where c2enc_init starts it (50 Hz, as the reference): one frame whose
    first half's voicing turns on it, as the reference sends it"""
    mine, ref = frames_of(codec.encode(DATA / 'pitch_start.raw')), frames_of((DATA / 'pitch_start.bin').read_bytes())
    assert len(mine) == len(ref) == 1
    assert mine[0][:4] == ref[0][:4]
    assert max(abs(p - q) for p, q in zip(mine[0][4:], ref[0][4:])) <= 2


def test_encoder_energy_everywhere(ours):
    """The energy is what the listener hears loudest: the same as the reference's to a step in every frame, near
    silence and the tone included (the DC offset's steady frames apart)"""
    _, mine, ref, _ = ours
    (dc, _), = segment('DC')
    for k, (a, b) in enumerate(zip(mine, ref)):
        if not in_segments(k, 'DC') or k == dc:
            assert abs(a[3] - b[3]) <= 1, 'frame %d energy %d, the reference %d' % (k, a[3], b[3])


def test_encoder_dc_is_quiet(ours):
    """A steady DC offset (as a microphone input can have) is sent as near silence: the reference's lowest energy, ours
    a few steps above (its 16 bit autocorrelation's floor), both far below speech"""
    _, mine, ref, x = ours
    (a, b), = segment('DC')
    speech = min(mine[k][3] for k in range(*segment('male /a/')[0]) if rms(x[k]) >= 3000)
    for k in range(a + 1, b):
        assert mine[k][3] <= 8 and ref[k][3] <= 8, 'frame %d energy %d (the reference %d)' % (k, mine[k][3], ref[k][3])
        assert mine[k][3] <= speech - 12


def test_encoder_dc_decoded_quiet(codec, ours):
    """The steady DC frames sent by our encoder and played as shipped stay near silence (a few hundred RMS at most;
    161 today): the energy alone does not ensure it, a wrong spectrum (the LSPs) can make them loud"""
    data, _, _, _ = ours
    out = codec.decode(data, '-')
    (a, b), = segment('DC')
    for k in range(a + 1, b):
        level = rms(out[k])
        assert level < 300, 'DC frame %d played at %.0f RMS' % (k, level)


def test_encoder_tone(codec, ours):
    """A 1 kHz tone lies above the highest pitch (400 Hz). Voicing and energy as the reference's; the reference sends
    400 Hz and its decoder plays no 1 kHz, ours picks 333 Hz, whose third harmonic is the tone: played back, the tone
    is there and little else, at the level its energy (the reference's, the lowest: a sine's prediction error) gives"""
    data, mine, ref, _ = ours
    (a, b), = segment('tone')
    for k in range(a, b):
        assert mine[k][:2] == ref[k][:2] and mine[k][3] == ref[k][3], 'frame %d %s, the reference %s' % (
            k, mine[k][:4], ref[k][:4])
    out = codec.decode(data, 1)[a + 2:b].ravel()
    spec = np.abs(np.fft.rfft(out * np.hanning(len(out)))) ** 2
    hz = np.fft.rfftfreq(len(out), 1 / 8000)
    assert hz[spec.argmax()] == pytest.approx(1000, abs=10)
    assert spec[(hz > 950) & (hz < 1050)].sum() >= 0.9 * spec.sum()
    assert 600 <= rms(out) <= 2000


# --- the decoder ---

def steady_voiced(frames):
    """frames voiced in both halves after a voiced frame: no onset to interpolate"""
    out, prev = [], 0
    for k, f in enumerate(frames):
        if f[0] and f[1] and prev:
            out.append(k)
        prev = f[1]
    return out


@pytest.fixture(scope='module')
def decoded(codec):
    data = (DATA / 'speech.bin').read_bytes()
    return frames_of(data), codec.decode(data, 1), codec.decode(data, 0), pcm(DATA / 'speech_ref.raw')


def test_decoder_waveform(decoded):
    """With the reference's bass boost (c2dec_bass_boost 1) a steady voiced frame comes out as the reference's samples
    to within -15 dB, the speech's mostly to within -34 dB (the decoder's fixed point against the reference's float;
    its harmonics under the background level take random phases, from another generator than the reference's). The
    low noise (voiced by its tilt, its pitch jumping from frame to frame) only to the -15 dB. The decoder has no
    floating point: its samples are the same on every computer, and the bounds close"""
    frames, out, _, ref = decoded
    steady = [k for k in steady_voiced(frames) if rms(ref[k]) >= QUIET]
    diffs = {k: diff_db(out[k], ref[k]) for k in steady}
    speech = [d for k, d in diffs.items() if not in_segments(k, 'low noise')]
    assert len(speech) >= 70 and len(diffs) > len(speech)
    assert max(diffs.values()) <= -15, diffs
    assert np.median(speech) <= -46
    assert np.percentile(speech, 90) <= -34


def test_decoder_background_phases(codec, decoded):
    """The reference's post filter: a voiced frame's harmonics under the background level + 6 dB take random phases.
    They are too weak to move the waveform comparison, so here: the decoder draws random numbers in steady voiced
    frames (and only there can it be this rule), in about half the speech's"""
    frames = decoded[0]
    drew = codec.phases((DATA / 'speech.bin').read_bytes())
    assert len(drew) == len(frames)
    steady = steady_voiced(frames)
    assert 30 <= sum(drew[k] for k in steady) <= 60, [k for k in steady if drew[k]]


def test_decoder_background_phases_played(codec):
    """...and plays them. No reference has these phases (the reference's generator is its own), so the samples of a
    vowel whose frames draw them (speech.bin's frames 10-39, as the radio ships) are pinned as this decoder makes them,
    which has no floating point. A change here that is meant: check the comparisons above still pass, then pin anew"""
    data = (DATA / 'speech.bin').read_bytes()[10 * 8:40 * 8]
    assert sum(codec.phases(data)) >= 20
    out = codec.decode(data, '-')
    assert hashlib.sha256(out.astype('<i2').tobytes()).hexdigest() == \
        '8d42c199b1c8cbb91abb19152882dd2f2609275be7bbee5105b24efa41ccc73c'


def test_decoder_from_loud(codec):
    """The decoder's first frame a loud one: its first half interpolated from the state c2dec_init leaves (the
    reference's), so the same samples as the reference's from the start"""
    out = codec.decode((DATA / 'speech.bin').read_bytes()[LOUD_FROM * 8:LOUD_TO * 8], 1)
    ref = pcm(DATA / 'loud_ref.raw')
    assert len(out) == len(ref) == LOUD_TO - LOUD_FROM
    diffs = [diff_db(out[k], ref[k]) for k in range(len(ref))]
    assert diffs[0] <= -48, diffs[0]
    assert max(diffs) <= -30, diffs


def test_decoder_level(decoded):
    """Each frame as loud as the reference's to 2 dB, each segment to 0.5 dB; near silence (whose random phases differ
    from the reference's, so only its level is compared) each frame to 3.5 dB, each segment to 3"""
    _, out, _, ref = decoded
    for k in range(len(ref)):
        assert abs(db(rms(out[k]), rms(ref[k]))) <= (2 if rms(ref[k]) >= QUIET else 3.5), 'frame %d' % k
    for name, a, n in SEGMENTS:
        r, o = rms(ref[a:a + n]), rms(out[a:a + n])
        assert abs(db(o, r)) <= (0.5 if r >= QUIET else 3), '%s: %.0f, the reference %.0f' % (name, o, r)


def band(x, lo, hi):
    spec = np.abs(np.fft.rfft(x.ravel())) ** 2
    hz = np.fft.rfftfreq(x.size, 1 / 8000)
    return spec[(hz >= lo) & (hz < hi)].sum()


def test_decoder_without_bass_boost(codec, decoded):
    """As the radio ships (c2dec_bass_boost left as c2dec.c sets it: 0): the reference's sound with its +3 dB under
    1 kHz given to every frequency instead, so the same below 1 kHz and about 3 dB louder above it"""
    _, boosted, plain, _ = decoded
    shipped = codec.decode((DATA / 'speech.bin').read_bytes(), '-')
    assert np.array_equal(shipped, plain)
    ratio = lambda lo, hi: 10 * np.log10(band(plain, lo, hi) / band(boosted, lo, hi))
    assert abs(ratio(100, 800)) <= 0.5, ratio(100, 800)
    for lo, hi in ((1000, 1500), (1500, 3500), (3500, 4000)):
        assert 2.2 <= ratio(lo, hi) <= 3.0, (lo, hi, ratio(lo, hi))
    (a, b), = segment('female /i/')  # a higher pitch: its harmonics fall in other bins
    female = 10 * np.log10(band(plain[a + 3:b - 3], 2000, 2500) / band(boosted[a + 3:b - 3], 2000, 2500))
    assert 2.0 <= female <= 3.2, female


def test_decoder_tone(codec):
    """A tone a hotspot sent (m17/data/tone1k.c2) as the reference plays it"""
    frames = (ROOT / 'm17/data/tone1k.c2').read_bytes()[:50 * 8]
    out, ref = codec.decode(frames, 1).ravel(), pcm(DATA / 'tone_ref.raw').ravel()
    assert diff_db(out, ref) <= -52


# Random frames the decoder plays louder than the reference's (RMS, dB, as measured against libcodec2 1.2.0) where
# m17/py/c2_3200_model.py, a float decoder written from the documentation, plays them as loud as the reference does
# (RMS level to 1.5 dB): the firmware's own fault
KNOWN_LOUD = {13: 7.3, 22: 12.1, 23: 10.2, 65: 8.2}
# steady voiced random frames with a half the reference plays otherwise (the float model too; on 82 also otherwise than
# ours): only the other half (0 the first, 1 the second) is compared
HALF = {73: 1, 82: 0}
LOUDER = 6.5  # dB: the most another frame is louder than the reference's (frames 24, 63 and 73 the model's too)


@pytest.fixture(scope='module')
def random_frames(codec):
    data = (DATA / 'random.bin').read_bytes()
    return frames_of(data), codec.decode(data, 1), pcm(DATA / 'random_ref.raw'), codec.decode(data, '-')


def test_decoder_random_frames(random_frames):
    """Frames of random bits (what bit errors leave): LSPs past 4 kHz, sudden voicing and pitch changes. Each steady voiced
    frame as the reference's samples to -10 dB (two only in one half, the known loud ones apart); each frame's level to -6 .. +6.5 dB of the
    reference's (near silence to 8 dB), the known loud ones apart"""
    frames, out, ref, _ = random_frames
    assert len(frames) == len(ref) == 100
    steady = [k for k in steady_voiced(frames) if rms(ref[k]) >= QUIET]
    assert len(steady) >= 12
    for k in steady:
        if k in HALF:
            half = slice(80 * HALF[k], 80 * HALF[k] + 80)
            assert diff_db(out[k][half], ref[k][half]) <= -25, 'frame %d half %d' % (k, HALF[k])
        elif k not in KNOWN_LOUD:
            assert diff_db(out[k], ref[k]) <= -10, 'frame %d' % k
    for k, h in ((13, 0), (23, 1)):  # known loud, but this half as the reference's
        assert diff_db(out[k][80 * h:80 * h + 80], ref[k][80 * h:80 * h + 80]) <= -25, 'frame %d half %d' % (k, h)
    for k in range(len(ref)):
        if k not in KNOWN_LOUD:
            level = db(rms(out[k]), rms(ref[k]))
            assert (-6 <= level <= LOUDER) if rms(ref[k]) >= QUIET else (abs(level) <= 8), 'frame %d %.2f dB' % (k, level)


def test_decoder_full_scale(random_frames):
    """Frame 75 reaches the negative rail in the reference's samples and in ours, with the bass boost and as shipped:
    held there, not wrapped round; ours (bass boost) also near it at sample 159, where the limiter has turned the frame
    down"""
    _, out, ref, shipped = random_frames
    peaks = ref[75] <= -30000
    assert peaks.sum() >= 2 and ref[75][2] == -32767
    assert (out[75][peaks] <= -30000).all() and out[75][2] == -32767 and out[75][159] <= -30000, out[75][peaks]
    assert shipped[75][2] == -32767
    for x in (out, shipped):
        assert x.min() >= -32767 and x.max() <= 32767


def test_decoder_limiter_as_shipped(random_frames, extremes):
    """As shipped there is no reference (the reference's bass boost is the other), so on frames the limiter acts on
    (2 dB down for each dB a subframe's positive peak is over 30000) its outcome is pinned as this decoder makes it:
    random
    frame 75's sample 120 and frame 63's level, extremes frame 22's sample 135 held at the negative rail"""
    shipped = random_frames[3]
    assert 22000 <= shipped[75][120] <= 24000  # 22972
    assert 2900 <= rms(shipped[63]) <= 3200  # 3039
    assert extremes[4][22][135] == -32767


@pytest.mark.parametrize('frame', sorted(KNOWN_LOUD))
@pytest.mark.xfail(strict=True, raises=KnownFault, reason=(
    "c2dec.c: some frames of random bits (a frame bit errors broke) play 7-12 dB louder than libcodec2 1.2.0 (RMS; "
    "frame 23 clips, as measured); m17/py/c2_3200_model.py's float decoder plays them about as loud as libcodec2"))
def test_decoder_random_frame_not_louder(random_frames, frame):
    _, out, ref, _ = random_frames
    level = db(rms(out[frame]), rms(ref[frame]))
    assert level <= KNOWN_LOUD[frame] + 1, 'frame %d now %.2f dB louder than the reference: worse' % (frame, level)
    if level > LOUDER:
        raise KnownFault('frame %d %.2f dB louder than the reference' % (frame, level))


# extremes.bin's frames the decoder plays louder than the reference's (frame: dB, as measured), where
# m17/py/c2_3200_model.py plays them about as loud as the reference (RMS level to 2 dB; 12's held copies 4 dB loud,
# 17's unvoiced 2-9 dB quiet): every LSP at its lowest index (25-250 Hz) at the highest energy (EXTREMES 4, 12, 17),
# the highest pitch and energy with the last LSP index 31 (15), and the frame after each, whose first half
# interpolates from it (and the one after 7, the loudest)
EXTREME_LOUD = {13: 20.0, 14: 20.0, 15: 11.4, 24: 3.3, 36: 11.3, 37: 30.2, 38: 30.2, 39: 15.5, 46: 3.8, 47: 3.7,
                51: 11.6, 52: 17.5, 53: 24.9, 54: 20.1}
EXTREME_OTHERWISE = {0, 8}  # every LSP at its lowest, the lowest energy: the float model differs from the reference too


@pytest.fixture(scope='module')
def extremes(codec):
    data = (DATA / 'extremes.bin').read_bytes()
    assert frames_of(data) == [[v0, v1, wo, e] + list(lsp) for v0, v1, wo, e, lsp in EXTREMES for _ in range(3)]
    for name in ('extremes_ref.raw', 'extremes_model.raw'):
        assert (DATA / name).stat().st_size == len(data) // 8 * FRAME * 2
    return (frames_of(data), codec.decode(data, 1), pcm(DATA / 'extremes_ref.raw'), pcm(DATA / 'extremes_model.raw'),
            codec.decode(data, '-'))


def test_decoder_extremes(extremes):
    """Each field at its lowest and highest index, the first LSP index 31 among them, each frame 3 times: every frame
    as loud as the reference's to 1.5 dB (not voiced: random phases, to 4 dB), and the held copies' samples, voiced and
    not near silence, as the reference's to -15 dB (two as the float model's: the reference differs from both); the
    known loud ones apart"""
    frames, out, ref, model, _ = extremes
    for k, f in enumerate(frames):
        if k in EXTREME_LOUD:
            continue
        assert abs(db(rms(out[k]), rms(ref[k]))) <= (1.5 if f[0] else 4), 'frame %d %s' % (k, f[:4])
        if k % 3 and f[0] and rms(ref[k]) >= QUIET:
            other = model if k // 3 in EXTREME_OTHERWISE else ref
            assert diff_db(out[k], other[k]) <= -15, 'frame %d %s' % (k, f[:4])


@pytest.mark.parametrize('frame', sorted(EXTREME_LOUD))
@pytest.mark.xfail(strict=True, raises=KnownFault, reason=(
    "c2dec.c: frames with every LSP at its lowest index (25-250 Hz) at the highest energy play 11-30 dB louder than "
    "libcodec2 1.2.0 (RMS), the frames after them too, and some others 3-4 dB; m17/py/c2_3200_model.py's float decoder "
    "is within 2 dB of libcodec2 on most of them (EXTREME_LOUD's comment has the exceptions)"))
def test_decoder_extreme_not_louder(extremes, frame):
    frames, out, ref, _, _ = extremes
    level = db(rms(out[frame]), rms(ref[frame]))
    assert level <= EXTREME_LOUD[frame] + 1, 'frame %d now %.2f dB louder than the reference: worse' % (frame, level)
    if level > 3:
        raise KnownFault('frame %d %s %.2f dB louder than the reference' % (frame, frames[frame][:4], level))


# the decoder's samples as shipped (sha256), from no reference: the reference has the other bass boost and its own
# random phases. They change only with the decoder, which has no floating point (the same on every computer)
SHIPPED = {
    'speech.bin': '861ccba7a43c7b59d8c4446ec6f6cf54a8f8ae4f657c2579e9f76bf3723b0d92',
    'random.bin': '1d91f308d6eb88f7da6f1d2b4ef6af539fbee17acab1ff49a062dc910f988de3',
    'extremes.bin': '9233412a2a05f0fed233cd8ccfebef7a1c35905e445e25e301f43bd2daf33707',
}


@pytest.mark.parametrize('name', sorted(SHIPPED))
def test_decoder_as_shipped_pinned(codec, name):
    """Every sample as shipped, pinned: what the comparisons with the reference cannot see (the random phases'
    samples, the limiter and the rails as shipped, the known loud frames as they are now). A change here that is
    meant: check the comparisons above still pass, compare the old and new samples frame by frame (each frame's RMS,
    samples at the rails) and see that only the frames the change is for moved, then pin anew"""
    out = codec.decode((DATA / name).read_bytes(), '-')
    assert hashlib.sha256(out.astype('<i2').tobytes()).hexdigest() == SHIPPED[name]


# --- the C side's own checks ---

@pytest.mark.parametrize('scenario', ['reset', 'edge'])
def test_harness(codec, scenario):
    codec.check(scenario)
