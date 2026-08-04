/*
 * One screen that shows a payload as a QR, for anywhere in the OS that wants to
 * hand something to a phone.
 *
 * Sharing is the same act whether the thing being shared is a Wi-Fi network, a
 * note or a position, so it is one view taking a string rather than three that
 * each know how to draw a symbol. What differs -- the title, the line
 * underneath -- is what the caller passes.
 */
#ifndef OS_CODEVIEW_H
#define OS_CODEVIEW_H

#ifdef __cplusplus
extern "C" {
#endif

/* Push a view showing `payload` as a QR.
 *
 * `title` names it in the nav bar; `caption` is the human-readable line under
 * the symbol -- the network's name, the first words of the note -- so what is
 * on screen can be recognised without scanning it.
 *
 * A payload too long for the largest version this build draws gets a screen
 * that says so. It is not an error the caller has to handle: there is nothing
 * useful for it to do that this screen cannot say better.
 */
void os_codeview_show(const char *payload, const char *title, const char *caption);

#ifdef __cplusplus
}
#endif

#endif
