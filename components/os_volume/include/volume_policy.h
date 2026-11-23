#pragma once
#include <stdbool.h>
#include <stdint.h>
/* LILYGO's firmware: 20 ms poll, 40 ms debounce, 320/40 ms repeat, 2 percent. */
#define VOLUME_POLL_MS         20u
#define VOLUME_DEBOUNCE_MS     40u
#define VOLUME_REPEAT_DELAY_MS 320u
#define VOLUME_REPEAT_MS       40u
#define VOLUME_STEP            2
#define VOLUME_SAVE_DELAY_MS   5000u
typedef struct {
    bool initialized, raw, stable, ignore, repeating;
    uint32_t changed_at, pressed_at, repeated_at;
} volume_button_t;
bool volume_button_poll(volume_button_t *button, bool pressed, uint32_t now);
int volume_buttons_poll(
    volume_button_t *up, volume_button_t *down, bool up_pressed, bool down_pressed, uint32_t now);
bool volume_save_due(uint32_t now, uint32_t changed_at);
