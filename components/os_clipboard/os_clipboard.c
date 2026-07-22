#include "os_clipboard.h"

#include <string.h>

static char s_buf[OS_CLIPBOARD_MAX];

void os_clipboard_set(const char *text)
{
    if (!text) { s_buf[0] = '\0'; return; }
    strlcpy(s_buf, text, sizeof s_buf);
}

const char *os_clipboard_get(void) { return s_buf; }
bool os_clipboard_has(void) { return s_buf[0] != '\0'; }
void os_clipboard_clear(void) { s_buf[0] = '\0'; }
