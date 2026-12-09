/* OpenJPEG's opj_config_private.h, written by hand for libraries/openjpeg
 * v2.5.4. No MUTEX_* is defined, so thread.c builds its single-threaded
 * stubs; ESP-IDF's heap and the host libc both provide posix_memalign. */
#define OPJ_PACKAGE_VERSION "2.5.4"
#define OPJ_HAVE_POSIX_MEMALIGN 1
#if !defined(_POSIX_C_SOURCE) && !defined(__APPLE__)
#define _POSIX_C_SOURCE 200112L
#endif
