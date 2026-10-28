/* Calendar — years, year and month views, event editing and import. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void app_calendar_register(void);

/* Open Calendar on its editor, filled in from a scanned code (an iCalendar
 * VEVENT, bare or inside a VCALENDAR). Nothing is saved until the person
 * presses Save: a code only describes an event. Returns false, and opens
 * nothing, when the payload holds no event with a start date. */
#include <stdbool.h>
bool app_calendar_create_from(const char *payload);

#ifdef __cplusplus
}
#endif
