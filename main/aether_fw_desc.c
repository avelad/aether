/* The descriptor that tells the Updates app what an image of this system is.
 *
 * ESP-IDF places anything in .rodata_custom_desc immediately after
 * esp_app_desc_t, so it sits at a fixed offset in every image (fw_image.h) and
 * can be read out of a file on the card without running it. It answers the one
 * question the three P4 builds cannot answer about each other on their own --
 * same chip, same project name, and NOT interchangeable -- and names the
 * co-processor image this system carries, which is what makes a system image
 * the combined update.
 *
 * The co-processor fields are generated at configure time from the very blob
 * EMBED_FILES links in (main/CMakeLists.txt), so they cannot describe another.
 * `-u aether_fw_desc` keeps the linker from dropping it: nothing calls it; the
 * running copy is read back through esp_app_get_description() (os_update.c). */
#include "fw_image.h"
#include "sdkconfig.h"
#include "aether_fw_desc_gen.h"

#if CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR
#define AETHER_BOARD FW_BOARD_AIR
#elif CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2
#define AETHER_BOARD FW_BOARD_V2
#else
#define AETHER_BOARD FW_BOARD_V1
#endif

const __attribute__((section(".rodata_custom_desc"), used)) aether_fw_desc_t aether_fw_desc = {
    .magic          = AETHER_FW_DESC_MAGIC,
    .format         = AETHER_FW_DESC_FORMAT,
    .board          = AETHER_BOARD,
    .coproc_chip    = AETHER_CP_CHIP,
    .coproc_version = AETHER_CP_VERSION,
    .coproc_elf_sha = AETHER_CP_SHA,
    .coproc_size    = AETHER_CP_SIZE,
};
