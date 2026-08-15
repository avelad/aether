#pragma once
/* The simulator has no rails to drop. `--shot power` needs the power menu to
 * build and draw; what it must NOT do is take the process down, so this is the
 * one call the host deliberately does not make. */
void esp_deep_sleep_start(void);
