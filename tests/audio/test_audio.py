"""The radio's sounds on the PC: the prompt FIFO's writer (src/services/voice_play.c) mixing a receiver's voice and the
beeps, switching the path and the amplifiers in their order (#107), its receive AGC (#448); the beeps and melodies (src/services/sound.c);
the DMR call audio (src/dmr/dmr_sound.c): its buffers, playback, receive AGC and mic capture.
The C tests are tests/audio/*_test.c, one scenario a run."""
import pytest

from testlib.cc import CProgram
from testlib.known_fault import fault, plain, run as run_known

INCLUDES = ('tests/audio', 'tests/lib/c', 'src/services', 'src/drivers', 'src/hal', 'src/config', 'src/dmr', 'src/ui', 'src/ui/text',
            'src/freertos/include', 'src/freertos/portable/CK803')
# clang on arm64: the CPU's register asm in src/freertos/portable/CK803/portmacro.h, never called on the PC
FLAGS = ('-Wno-asm-operand-widths',)

VOICE_PLAY = CProgram('voice_play', sources=('tests/audio/voice_play_test.c', 'tests/lib/c/scenario.c',
                                             'src/services/voice_play.c'),
                      includes=INCLUDES, flags=FLAGS)

VP = ('vp_call', 'vp_threshold', 'vp_queue_full', 'vp_stop', 'vp_underrun', 'vp_beep', 'vp_beep_in_call', 'vp_mix',
      'vp_fifo_full', 'vp_held', 'vp_agc_levels', 'vp_agc_attack', 'vp_agc_kerchunk', 'vp_agc_reset')
VP_BUGS = (
    fault('vp_tail', "voice_play.c feed_task(): the amplifier (the voice's and a beep's) goes off as soon as the last "
          "block is written, its last blocks still in the prompt FIFO (4 blocks, 8 ms, in the test's model), unplayed",
          "the voice's last block played before its amplifier off", "the beep's last block played before its amplifier off"),
)


@pytest.mark.parametrize('scenario,checks', plain(VP) + list(VP_BUGS))
def test_voice_play(check_c, scenario, checks):
    run_known(check_c, VOICE_PLAY, scenario, checks)


SOUND = CProgram('sound', sources=('tests/audio/sound_test.c', 'tests/lib/c/scenario.c', 'src/services/sound.c'),
                 includes=INCLUDES, flags=FLAGS)

SOUNDS = ('s_melodies', 's_volume', 's_prompt_modes', 's_replace', 's_retry', 's_dtmf', 's_boot', 's_low_battery',
          's_tx_tones')
SOUND_BUGS = ()


@pytest.mark.parametrize('scenario,checks', plain(SOUNDS) + list(SOUND_BUGS))
def test_sound(check_c, scenario, checks):
    run_known(check_c, SOUND, scenario, checks)


# tests/dmr first: its hal.h without the C-SKY psr instructions; dmr_sound_unit.c puts the registers in variables
DMR_SOUND = CProgram('dmr_sound', sources=('tests/audio/dmr_sound_test.c', 'tests/lib/c/scenario.c',
                                           'tests/audio/dmr_sound_unit.c'),
                     includes=('tests/dmr',) + INCLUDES, flags=FLAGS)

DMR_SOUNDS = ('d_init', 'd_playback', 'd_modes', 'd_ring', 'd_agc', 'd_mic', 'd_mic_p25')
DMR_SOUND_BUGS = (
    fault('d_ring_full', "dmr_sound.c soundSetupBuffer() / soundStoreBuffer(): a buffer decoded into the full ring is "
          "written over the next one to play, which then plays the newest audio first and the oldest never",
          'the oldest queued played first, not written over by the next one decoded'),
)


@pytest.mark.parametrize('scenario,checks', plain(DMR_SOUNDS) + list(DMR_SOUND_BUGS))
def test_dmr_sound(check_c, scenario, checks):
    run_known(check_c, DMR_SOUND, scenario, checks)
