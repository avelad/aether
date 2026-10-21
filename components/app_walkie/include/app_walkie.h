#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* A PMR446 walkie talkie on the LR2021: 16 analogue FM channels with CTCSS,
 * talking to ordinary hand-helds. Hidden on boards without that radio.
 * docs/apps/WALKIE.md. */
void app_walkie_register(void);

#ifdef __cplusplus
}
#endif
