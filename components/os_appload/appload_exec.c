/*
 * Executable memory for app code, without lifting the PSRAM protection.
 *
 * With CONFIG_SPIRAM_PRE_CONFIGURE_MEMORY_PROTECTION the PMP makes the PSRAM
 * heap read/write and never executable, so code elf_loader copies there
 * faults on its first instruction. The PMP entries end where the heap ends:
 * the rest of the external-RAM window (SOC_EXTRAM_LOW..HIGH is 64 MB of
 * address space for 32 MB of chip) is matched by no locked entry, which in
 * machine mode means read, write and execute.
 *
 * So `.text` is allocated as whole MMU pages from the PSRAM heap and mapped a
 * second time, with esp_mmu_map, at a free address in that unprotected part
 * of the window. elf_loader copies and relocates the code through that alias
 * and runs it from there; the heap address of the same pages is never touched
 * again until they are freed. The app's data stays in the ordinary heap,
 * where it is not executable.
 *
 * elf_loader allocates through esp_elf_malloc/esp_elf_free, defined in a file
 * of its own, so the linker's --wrap reaches every call without editing the
 * vendored component (see this component's CMakeLists.txt).
 *
 * Caches: the P4's are addressed by virtual address, so the same physical
 * line can sit in the cache under both names. Before the alias is made, the
 * heap range is written back and invalidated, so no stale line of it can
 * land on the code later; before the alias is removed, the alias range is
 * written back and invalidated, so none of it can land on the heap's next
 * user. elf_loader's own flush (whole L1D+L2 write-back, I-cache invalidate)
 * makes the new code visible to instruction fetch.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mmu_map.h"
#include "esp_private/esp_psram_extram.h"
#include "soc/soc.h"
#include "soc/soc_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "appload_private.h"

static const char *TAG = "appload";

#define PAGE   CONFIG_MMU_PAGE_SIZE
#define ALIASES 4 /* one app at a time; elf_loader makes one text block per app */

typedef struct {
    void *alias; /* executable address handed to elf_loader */
    void *heap;  /* the heap allocation that owns the pages */
    size_t size; /* bytes mapped: whole pages */
} exec_block_t;

static exec_block_t s_blocks[ALIASES];
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

void *__real_esp_elf_malloc(uint32_t n, bool exec);
void __real_esp_elf_free(void *ptr);

void *appload_exec_alloc(size_t n)
{
    const size_t size = (n + PAGE - 1) & ~(size_t)(PAGE - 1);
    if (!size) {
        return NULL;
    }
    void *heap = heap_caps_aligned_alloc(PAGE, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!heap) {
        ESP_LOGE(TAG, "no %u bytes of page-aligned PSRAM for code", (unsigned)size);
        return NULL;
    }
    /* esp_mmu_map takes one physical run: the heap's pages must be contiguous. */
    esp_paddr_t first = 0;
    mmu_target_t target = 0;
    bool contiguous = esp_mmu_vaddr_to_paddr(heap, &first, &target) == ESP_OK && target == MMU_TARGET_PSRAM0;
    for (size_t off = PAGE; contiguous && off < size; off += PAGE) {
        esp_paddr_t p = 0;
        contiguous = esp_mmu_vaddr_to_paddr((uint8_t *)heap + off, &p, &target) == ESP_OK && p == first + off;
    }
    if (!contiguous) {
        ESP_LOGE(TAG, "code pages are not one physical run");
        heap_caps_free(heap);
        return NULL;
    }
    esp_cache_msync(heap, size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    void *alias = NULL;
    /* esp_mmu_map refuses EXEC with WRITE or 8BIT: the caps only choose the
     * address region, and an MMU entry carries no permission of its own. The
     * PMP decides, and it leaves this range read/write/execute, which is how
     * elf_loader can copy and relocate the code through the alias. */
    esp_err_t err = esp_mmu_map(first, size, MMU_TARGET_PSRAM0,
        MMU_MEM_CAP_EXEC | MMU_MEM_CAP_READ | MMU_MEM_CAP_32BIT, ESP_MMU_MMAP_FLAG_PADDR_SHARED, &alias);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_mmu_map: %s", esp_err_to_name(err));
        heap_caps_free(heap);
        return NULL;
    }
    if (!appload_exec_address_ok(alias, size)) {
        ESP_LOGE(TAG, "alias %p is inside the protected PSRAM range", alias);
        esp_mmu_unmap(alias);
        heap_caps_free(heap);
        return NULL;
    }
    bool stored = false;
    taskENTER_CRITICAL(&s_lock);
    for (int i = 0; i < ALIASES && !stored; i++) {
        if (!s_blocks[i].alias) {
            s_blocks[i] = (exec_block_t){.alias = alias, .heap = heap, .size = size};
            stored = true;
        }
    }
    taskEXIT_CRITICAL(&s_lock);
    if (!stored) {
        esp_mmu_unmap(alias);
        heap_caps_free(heap);
        return NULL;
    }
    return alias;
}

bool appload_exec_free(void *alias)
{
    exec_block_t block = {0};
    taskENTER_CRITICAL(&s_lock);
    for (int i = 0; i < ALIASES; i++) {
        if (alias && s_blocks[i].alias == alias) {
            block = s_blocks[i];
            s_blocks[i] = (exec_block_t){0};
            break;
        }
    }
    taskEXIT_CRITICAL(&s_lock);
    if (!block.alias) {
        return false;
    }
    esp_cache_msync(block.alias, block.size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    esp_mmu_unmap(block.alias);
    heap_caps_free(block.heap);
    return true;
}

/* The PMP's protected PSRAM range ends at the heap's end; the alias must lie
 * above it, or it would be as non-executable as the heap itself. */
bool appload_exec_address_ok(const void *p, size_t size)
{
    extern int _rodata_reserved_end;
    const uintptr_t a = (uintptr_t)p;
    const uintptr_t drom_end = ((uintptr_t)&_rodata_reserved_end + PAGE - 1) / PAGE * PAGE;
    const uintptr_t g = SOC_CPU_PMP_REGION_GRANULARITY;
    const uintptr_t protected_end = (drom_end + esp_psram_get_heap_size_to_protect() + g - 1) / g * g;
    return a >= protected_end && a + size <= SOC_EXTRAM_HIGH;
}

void *__wrap_esp_elf_malloc(uint32_t n, bool exec)
{
    return exec ? appload_exec_alloc(n) : __real_esp_elf_malloc(n, exec);
}

void __wrap_esp_elf_free(void *ptr)
{
    if (!appload_exec_free(ptr)) {
        __real_esp_elf_free(ptr);
    }
}
