/* morns: stand-in for <alsa/asoundlib.h> so ported matron headers compile on macOS.
 * ALSA does not exist on macOS; MIDI goes through CoreMIDI. Replaced when the real backend lands
 * (engine/platform). */
#pragma once
#include <sys/types.h>
typedef struct _snd_rawmidi snd_rawmidi_t;
