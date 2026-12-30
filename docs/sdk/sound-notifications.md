# Sound and notifications

## Notifications

A notification stays in the panel that opens from the top of the screen, and brings
the app back when it is tapped.

```c
#include "os_notify.h"

os_notify_post("garden", OS_NOTE_INFO, "Garden sensor", "It is freezing: -0.4 °C");
```

The first argument is the app's identifier. The system decides whether it sounds or
vibrates, as the person set it.

An app from the card only runs while it is open, so this is for what happens while
the screen is off or the person looks away.

## Playing sound

The speaker takes 16-bit stereo samples. Writing waits until there is room, so it
goes in a task:

```c
#include "board.h"

static void play(void *arg)
{
    if (!board_audio_play_open() && board_audio_play_start(16000)) {
        while (more(pcm)) {
            board_audio_play_write(pcm, sizeof pcm);
        }
        board_audio_play_stop();
    }
    vTaskDelete(NULL);
}
```

- There is one speaker. When `board_audio_play_open()` says that it is taken, tell the person.
- **An app does not set the volume**: the person does, in the control centre. `os_audio_volume()` reads it.

## Recording

The same with the microphone, and `mic` in the manifest. Recording and playing at
once is not possible.

```c
if (board_audio_rec_start(16000)) {
    size_t got = board_audio_rec_read(pcm, sizeof pcm);
    board_audio_rec_stop();
}
```

## Vibration

Taps vibrate by themselves. For what is not a tap, such as a reading that arrived:

```c
#include "os_haptic.h"

os_haptic_click();
```

## API

[os_notify.h](../../components/os_notify/include/os_notify.h): `os_note_level_t`, `os_notify_post`

[board.h](../../components/board/include/board.h): `board_audio_play_start`, `board_audio_play_write`, `board_audio_play_open`, `board_audio_play_stop`, `board_audio_rec_start`, `board_audio_rec_read`, `board_audio_rec_stop`
