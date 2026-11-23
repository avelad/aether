#include "os_ctrl.h"
#include "nvs.h"
#include "os_notify.h"
#include <string.h>

/* v1: version, nine IDs, little-endian visibility mask, block mask. No C ABI
 * padding is stored. Invalid records leave the complete default layout. */
#define LAYOUT_BYTES (OS_CTRL_COUNT + 4)
static os_ctrl_layout_t s_layout;
static bool s_loaded;

static os_ctrl_layout_t defaults(void)
{
    os_ctrl_layout_t layout = {
        .order = {OS_CTRL_SOUND, OS_CTRL_AIRPLANE, OS_CTRL_TRAFFIC, OS_CTRL_WIFI, OS_CTRL_BT, OS_CTRL_MESH,
            OS_CTRL_GNSS, OS_CTRL_SCREENSHOT, OS_CTRL_ROTATE},
        .visible = ((1u << OS_CTRL_COUNT) - 1) & ~(1u << OS_CTRL_SCREENSHOT),
        .blocks = 7,
    };
    return layout;
}

const os_ctrl_layout_t *os_ctrl_layout(void)
{
    if (s_loaded) {
        return &s_layout;
    }
    s_loaded = true;
    s_layout = defaults();
    uint8_t bytes[LAYOUT_BYTES];
    size_t length = sizeof bytes;
    nvs_handle_t handle;
    if (nvs_open("control", NVS_READONLY, &handle) != ESP_OK) {
        return &s_layout;
    }
    esp_err_t error = nvs_get_blob(handle, "layout", bytes, &length);
    nvs_close(handle);
    if (error != ESP_OK || length != sizeof bytes || bytes[0] != 1) {
        return &s_layout;
    }
    uint16_t seen = 0;
    for (int i = 0; i < OS_CTRL_COUNT; ++i) {
        unsigned id = bytes[i + 1];
        if (id >= OS_CTRL_COUNT || (seen & (1u << id))) {
            return &s_layout;
        }
        seen |= (uint16_t)(1u << id);
    }
    const uint16_t visible = bytes[OS_CTRL_COUNT + 1] | (bytes[OS_CTRL_COUNT + 2] << 8);
    const uint8_t blocks = bytes[OS_CTRL_COUNT + 3];
    if ((visible & ~((1u << OS_CTRL_COUNT) - 1)) || (blocks & ~7u)) {
        return &s_layout;
    }
    /* An uncustomized v1 seed follows the shipped defaults. Explicit layouts
     * retain their saved order, visibility and optional blocks. */
    static const uint8_t seed[] = {1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 0x3f, 0, 7};
    if (!memcmp(bytes, seed, sizeof seed)) {
        return &s_layout;
    }
    memcpy(s_layout.order, bytes + 1, OS_CTRL_COUNT);
    s_layout.visible = visible;
    s_layout.blocks = blocks;
    return &s_layout;
}

static bool save(const os_ctrl_layout_t *layout)
{
    uint8_t bytes[LAYOUT_BYTES] = {1};
    memcpy(bytes + 1, layout->order, OS_CTRL_COUNT);
    bytes[OS_CTRL_COUNT + 1] = (uint8_t)layout->visible;
    bytes[OS_CTRL_COUNT + 2] = (uint8_t)(layout->visible >> 8);
    bytes[OS_CTRL_COUNT + 3] = layout->blocks;
    nvs_handle_t handle;
    if (nvs_open("control", NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t error = nvs_set_blob(handle, "layout", bytes, sizeof bytes);
    if (error == ESP_OK) {
        error = nvs_commit(handle);
    }
    nvs_close(handle);
    if (error != ESP_OK) {
        return false;
    }
    s_layout = *layout;
    s_loaded = true;
    os_notify_reflow_shade();
    return true;
}

bool os_ctrl_set_visible(os_ctrl_item_t item, bool visible)
{
    if ((unsigned)item >= OS_CTRL_COUNT) {
        return false;
    }
    os_ctrl_layout_t layout = *os_ctrl_layout();
    if (visible) {
        layout.visible |= (uint16_t)(1u << item);
    } else {
        layout.visible &= (uint16_t)~(1u << item);
    }
    return save(&layout);
}

bool os_ctrl_move(os_ctrl_item_t item, int position)
{
    if ((unsigned)item >= OS_CTRL_COUNT || position < 0 || position >= OS_CTRL_COUNT) {
        return false;
    }
    os_ctrl_layout_t layout = *os_ctrl_layout();
    int from = 0;
    while (layout.order[from] != item) {
        ++from;
    }
    if (from < position) {
        memmove(layout.order + from, layout.order + from + 1, (size_t)(position - from));
    } else {
        memmove(layout.order + position + 1, layout.order + position, (size_t)(from - position));
    }
    layout.order[position] = (uint8_t)item;
    return save(&layout);
}

bool os_ctrl_set_block(os_ctrl_block_t block, bool visible)
{
    if ((unsigned)block >= OS_CTRL_BLOCK_COUNT) {
        return false;
    }
    os_ctrl_layout_t layout = *os_ctrl_layout();
    if (visible) {
        layout.blocks |= (uint8_t)(1u << block);
    } else {
        layout.blocks &= (uint8_t)~(1u << block);
    }
    return save(&layout);
}

bool os_ctrl_reset_layout(void)
{
    os_ctrl_layout_t layout = defaults();
    return save(&layout);
}
