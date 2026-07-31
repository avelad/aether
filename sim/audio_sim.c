/*
 * Speaker and microphone for the simulator, through SDL2 — the host's own
 * output and input, not a fake.
 *
 * The board's contract (board.h) is I2S against an ES8311: 16-bit stereo
 * interleaved, a write that blocks until queued, and one channel shared between
 * playback and capture. SDL gives the same shape, so nothing above this has to
 * know which it is talking to.
 *
 * IT DEGRADES HONESTLY. A machine with no output device, or no microphone, or
 * one whose owner has not granted microphone access, gets exactly what it got
 * before: start() returns false and the app says it has no hardware. That is
 * the rule this simulator was built to — a fake that flatters the real thing is
 * worse than one that admits what it is — and it is why this can be wired at
 * all without lying on somebody else's Mac.
 */
#include "board.h"

#include <SDL.h>
#include <stdio.h>
#include <string.h>

/* Deeper than one write, shallow enough that stopping is not a long fade. At
 * 16 kHz stereo this is about a fifth of a second. */
#define PLAY_QUEUE_MAX_BYTES 16384

static SDL_AudioDeviceID s_out, s_in;

static bool ensure_subsystem(void)
{
    if (SDL_WasInit(SDL_INIT_AUDIO)) return true;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) return true;
    printf("I sim: no audio subsystem (%s) — speaker and microphone stay absent\n",
           SDL_GetError());
    return false;
}

static SDL_AudioDeviceID open_dev(uint32_t rate, bool capture)
{
    SDL_AudioSpec want, got;
    SDL_zero(want);
    want.freq     = (int)rate;
    want.format   = AUDIO_S16SYS;
    want.channels = 2;                 /* the board's format, unchanged */
    want.samples  = 1024;
    want.callback = NULL;              /* queue-driven, like an I2S ring */

    /* Let SDL resample rather than refusing a rate the host dislikes: the app
     * asked for 16 kHz because that is what the codec wants, and the host's
     * opinion about 44.1 is not the app's problem. */
    SDL_AudioDeviceID d = SDL_OpenAudioDevice(NULL, capture ? 1 : 0, &want, &got,
                                              SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (d == 0) {
        printf("I sim: no %s device (%s)\n", capture ? "capture" : "playback",
               SDL_GetError());
        return 0;
    }
    if (got.freq != want.freq)
        printf("I sim: %s runs at %d Hz, app asked for %d — SDL resamples\n",
               capture ? "microphone" : "speaker", got.freq, want.freq);
    return d;
}

/* --- the codec's presence ---
 *
 * True only once something has actually opened, so an app that asks before
 * starting gets the same answer the board would give with no ES8311 fitted. */
bool board_audio_ready(void) { return ensure_subsystem(); }

esp_err_t board_set_volume(uint8_t percent)
{
    /* The system mixer owns the volume here. Changing the host's output level
     * from a simulator would be rude, and the slider in the control centre is
     * already doing its real job — os_audio stores the value. */
    (void)percent;
    return ESP_OK;
}

/* Whether this machine has an input device at all, for board_info()->has_mic.
 * Asked once: enumerating devices opens CoreAudio, and the answer does not
 * change while the app runs. */
bool sim_audio_has_mic(void)
{
    static int cached = -1;
    if (cached >= 0) return cached != 0;
    cached = 0;
    if (ensure_subsystem()) cached = SDL_GetNumAudioDevices(1) > 0;
    printf("I sim: microphone %s\n", cached ? "found" : "not present");
    return cached != 0;
}

/* --- playback --- */

bool board_audio_play_start(uint32_t sample_rate)
{
    if (s_out) board_audio_play_stop();
    if (!ensure_subsystem()) return false;
    s_out = open_dev(sample_rate, false);
    if (!s_out) return false;
    SDL_PauseAudioDevice(s_out, 0);
    return true;
}

size_t board_audio_play_write(const void *pcm, size_t bytes)
{
    if (!s_out || !pcm || !bytes) return 0;
    /* The board's write blocks until the DMA ring has room. Waiting for the
     * queue to drain reproduces that back-pressure, so a caller that streams a
     * file does not run ahead of the speaker and buffer the whole thing. */
    while (SDL_GetQueuedAudioSize(s_out) > PLAY_QUEUE_MAX_BYTES) SDL_Delay(2);
    if (SDL_QueueAudio(s_out, pcm, (Uint32)bytes) != 0) return 0;
    return bytes;
}

void board_audio_play_stop(void)
{
    if (!s_out) return;
    SDL_ClearQueuedAudio(s_out);
    SDL_CloseAudioDevice(s_out);
    s_out = 0;
}

/* --- capture --- */

bool board_audio_rec_start(uint32_t sample_rate)
{
    if (s_in) board_audio_rec_stop();
    if (!ensure_subsystem()) return false;
    /* macOS asks the user for microphone access the first time this runs, and
     * refuses silently if the app is not allowed. A refusal is a device that
     * does not open, which is the absent case — no special path needed. */
    s_in = open_dev(sample_rate, true);
    if (!s_in) return false;
    SDL_PauseAudioDevice(s_in, 0);
    return true;
}

size_t board_audio_rec_read(void *pcm, size_t bytes)
{
    if (!s_in || !pcm || !bytes) return 0;
    return SDL_DequeueAudio(s_in, pcm, (Uint32)bytes);
}

void board_audio_rec_stop(void)
{
    if (!s_in) return;
    SDL_CloseAudioDevice(s_in);
    s_in = 0;
}
