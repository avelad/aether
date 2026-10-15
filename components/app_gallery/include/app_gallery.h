#pragma once
#ifdef __cplusplus
extern "C" {
#endif

/* Register the Gallery app (view JPEG/PNG on the microSD) with os_core. */
void app_gallery_register(void);

/* Open the Gallery straight onto `path` (used by the Camera thumbnail).
 * Falls back to the plain list if the file isn't in the library. */
void app_gallery_show(const char *path);
/* The optional UI callback replaces Back from this externally opened viewer. */
void app_gallery_show_from(const char *path, void (*on_return)(void));

#ifdef __cplusplus
}
#endif
