/*
 * What a scanned code says, and what this device can honestly do about it.
 *
 * One screen for every payload type, because they differ in their fields and
 * their actions and not in their shape. Nothing is ever executed on arrival: a
 * code describes something, and what happens next is always an explicit tap.
 * That is not only a safety position -- there is no browser here, so a URL
 * could not be opened even if we wanted to.
 */
#ifndef OS_CODEINFO_H
#define OS_CODEINFO_H

#ifdef __cplusplus
extern "C" {
#endif

/* Push the information view for a decoded payload. */
void os_codeinfo_show(const char *payload);

/* A channel invitation from Settings. The callback runs after a successful
 * import and after the preview closes, so its caller can refresh the list. */
void os_codeinfo_show_mesh(const char *payload, void (*applied)(void));

/* How many of these the OS knows how to describe, for a caller that wants to
 * label a button before opening anything. Returns a short type name in the
 * current language, or NULL when the format is not recognised -- which is the
 * common case in the wild and is shown as raw text rather than guessed at. */
const char *os_codeinfo_kind(const char *payload);

#ifdef __cplusplus
}
#endif

#endif
