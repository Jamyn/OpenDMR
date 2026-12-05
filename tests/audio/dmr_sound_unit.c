// src/dmr/dmr_sound.c with its modem registers as variables of dmr_sound_test.c (fixed addresses on the radio); its
// interrupts are reached through irq_register()
#include "hw.h"
#include "dmr_compat.h"

extern volatile uint32_t reg_audio_control, reg_interp_clear, reg_work_mode;
extern volatile uint8_t reg_soundbuf_rx[WAV_BUFFER_SIZE];
extern volatile uint32_t reg_soundbuf_tx[WAV_BUFFER_SIZE / 4];

#undef AUDIO_CONTROL
#define AUDIO_CONTROL (&reg_audio_control)
#undef INTERP_CLEAR
#define INTERP_CLEAR (&reg_interp_clear)
#undef WORK_MODE
#define WORK_MODE (&reg_work_mode)
#undef SOUNDBUFRX
#define SOUNDBUFRX (reg_soundbuf_rx)
#undef SOUNDBUFTX
#define SOUNDBUFTX (reg_soundbuf_tx)
#undef RAM_CODE
#define RAM_CODE

#include "../../src/dmr/dmr_sound.c"
