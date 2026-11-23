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
#include <stdlib.h>
#include <string.h>

/* Deeper than one write, shallow enough that stopping is not a long fade. At
 * 16 kHz stereo this is about a fifth of a second. */
#define PLAY_QUEUE_MAX_BYTES 16384

static SDL_AudioDeviceID s_out, s_in;

/* Shutting down, and how many streaming threads are inside SDL right now.
 *
 * Something has to take the speaker down when the process ends. An app's
 * playback task is a detached thread that streams until the file runs out, so
 * exit finds it mid-write with CoreAudio running, and the process sits there
 * instead of ending -- a "hung" simulator, with no clue on stdout because main
 * has already printed its last line and returned.
 *
 * Order matters: raise the flag first so the writers walk out of the
 * back-pressure loop by themselves, wait a bounded moment for them to leave,
 * and only then close the device. Closing under a writer is the deadlock. */
static volatile bool s_closing;
static volatile int s_in_sdl;

static void audio_shutdown(void)
{
    s_closing = true;
    /* Bounded on purpose: a shutdown path that can wait forever is the
     * problem, not a fix for it. 200 ms is far longer than a write takes. */
    for (int i = 0; i < 100 && s_in_sdl > 0; i++) {
        SDL_Delay(2);
    }

    /* And that is all. Closing the devices here, or quitting the subsystem,
     * segfaults: this links sdl2-compat on top of SDL3, where each queued
     * device owns an SDL_AudioStream, and SDL's own teardown then destroys what
     * we already destroyed. SDL closes them perfectly well by itself -- what it
     * could not do was close them while a detached playback thread was still
     * inside SDL_QueueAudio, which is what left the process unable to exit.
     * Getting the writers out is the whole job. */
}

static bool ensure_subsystem(void)
{
    if (SDL_WasInit(SDL_INIT_AUDIO)) {
        return true;
    }
    if (s_closing) {
        return false;
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        atexit(audio_shutdown);
        return true;
    }
    printf("I sim: no audio subsystem (%s) — speaker and microphone stay absent\n", SDL_GetError());
    return false;
}

static SDL_AudioDeviceID open_dev(uint32_t rate, bool capture)
{
    SDL_AudioSpec want, got;
    SDL_zero(want);
    want.freq = (int)rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;                 /* the board's format, unchanged */
    want.samples = 1024;
    want.callback = NULL;              /* queue-driven, like an I2S ring */

    /* Let SDL resample rather than refusing a rate the host dislikes: the app
     * asked for 16 kHz because that is what the codec wants, and the host's
     * opinion about 44.1 is not the app's problem. */
    SDL_AudioDeviceID d =
        SDL_OpenAudioDevice(NULL, capture ? 1 : 0, &want, &got, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (d == 0) {
        printf("I sim: no %s device (%s)\n", capture ? "capture" : "playback", SDL_GetError());
        return 0;
    }
    if (got.freq != want.freq) {
        printf("I sim: %s runs at %d Hz, app asked for %d — SDL resamples\n",
            capture ? "microphone" : "speaker", got.freq, want.freq);
    }
    return d;
}

/* --- the codec's presence ---
 *
 * True only once something has actually opened, so an app that asks before
 * starting gets the same answer the board would give with no ES8311 fitted. */
bool board_audio_ready(void)
{
    const char *available = getenv("AETHER_SIM_AUDIO");
    return (!available || strcmp(available, "0")) && ensure_subsystem();
}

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
    if (cached >= 0) {
        return cached != 0;
    }
    cached = 0;
    if (ensure_subsystem()) {
        cached = SDL_GetNumAudioDevices(1) > 0;
    }
    printf("I sim: microphone %s\n", cached ? "found" : "not present");
    return cached != 0;
}

/* --- playback --- */

/* THE HOST HAS THE SAME ONE-DEVICE PROBLEM the board has, and it is worth
 * reproducing rather than papering over: opening playback here closes whatever
 * was open, exactly as the board retunes the codec under whoever had it. */
bool board_audio_play_open(void)
{
    return s_out != 0;
}

bool board_audio_play_start(uint32_t sample_rate)
{
    if (s_out) {
        board_audio_play_stop();
    }
    if (!ensure_subsystem()) {
        return false;
    }
    s_out = open_dev(sample_rate, false);
    if (!s_out) {
        return false;
    }
    SDL_PauseAudioDevice(s_out, 0);
    return true;
}

/* AETHER_PCM_DUMP=<path> writes every byte the app hands the codec.
 *
 * The decoder was cleared by comparing it against ffmpeg in isolation, which
 * says nothing about what the APP does with what it decodes -- the ID3 skip,
 * the chunking, the stereo upmix, the seek path. This taps the exact bytes
 * that would reach the speaker, so those can be compared against the same
 * reference instead of against a memory of the sound. */
static FILE *pcm_dump(void)
{
    static FILE *f;
    static bool tried;
    if (!tried) {
        tried = true;
        const char *p = getenv("AETHER_PCM_DUMP");
        if (p && *p) {
            f = fopen(p, "wb");
        }
    }
    return f;
}

size_t board_audio_play_write(const void *pcm, size_t bytes)
{
    FILE *d = pcm_dump();
    if (d && pcm && bytes) {
        fwrite(pcm, 1, bytes, d);
        fflush(d);
    }
    if (!s_out || !pcm || !bytes || s_closing) {
        return 0;
    }
    __atomic_add_fetch(&s_in_sdl, 1, __ATOMIC_SEQ_CST);
    size_t wrote = 0;
    /* The board's write blocks until the DMA ring has room. Waiting for the
     * queue to drain reproduces that back-pressure, so a caller that streams a
     * file does not run ahead of the speaker and buffer the whole thing. The
     * s_closing test is what lets a streaming task leave when the process is
     * going down; without it the wait outlives the program. */
    while (!s_closing && SDL_GetQueuedAudioSize(s_out) > PLAY_QUEUE_MAX_BYTES) {
        SDL_Delay(2);
    }
    if (!s_closing && SDL_QueueAudio(s_out, pcm, (Uint32)bytes) == 0) {
        wrote = bytes;
    }
    __atomic_sub_fetch(&s_in_sdl, 1, __ATOMIC_SEQ_CST);
    return wrote;
}

void board_audio_play_stop(void)
{
    if (!s_out) {
        return;
    }
    SDL_ClearQueuedAudio(s_out);
    SDL_CloseAudioDevice(s_out);
    s_out = 0;
}

/* --- capture --- */

bool board_audio_rec_start(uint32_t sample_rate)
{
    if (s_in) {
        board_audio_rec_stop();
    }
    if (!ensure_subsystem()) {
        return false;
    }
    /* macOS asks the user for microphone access the first time this runs, and
     * refuses silently if the app is not allowed. A refusal is a device that
     * does not open, which is the absent case — no special path needed. */
    s_in = open_dev(sample_rate, true);
    if (!s_in) {
        return false;
    }
    SDL_PauseAudioDevice(s_in, 0);
    return true;
}

size_t board_audio_rec_read(void *pcm, size_t bytes)
{
    if (!s_in || !pcm || !bytes || s_closing) {
        return 0;
    }
    __atomic_add_fetch(&s_in_sdl, 1, __ATOMIC_SEQ_CST);
    size_t got = s_closing ? 0 : SDL_DequeueAudio(s_in, pcm, (Uint32)bytes);
    __atomic_sub_fetch(&s_in_sdl, 1, __ATOMIC_SEQ_CST);
    return got;
}

void board_audio_rec_stop(void)
{
    if (!s_in) {
        return;
    }
    SDL_CloseAudioDevice(s_in);
    s_in = 0;
}
