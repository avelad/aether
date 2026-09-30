#pragma once

/* Register the Contacts app. Call once, from the shell. */
void app_contacts_register(void);

/* How many contacts are stored, whether or not the app has ever been opened.
 * Counted off the file rather than the in-memory book, because Settings asks
 * this from a screen that never opened Contacts. */
int app_contacts_count(void);

/* Open Contacts on its editor, filled in from a scanned code (MECARD or vCard).
 * Nothing is saved until the person presses Save: a code only describes a
 * contact. Returns false, and opens nothing, when the payload names nobody. */
#include <stdbool.h>
bool app_contacts_create_from(const char *payload);
