/*
 * os_sort — the order a list was left in, across openings and restarts.
 *
 * What an app remembers and what it does not: docs/components/filter-sort.md.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* The remembered choice of `app` (its id), or 0 when there is none or it is
 * not below `count`. */
int os_sort_load(const char *app, int count);
void os_sort_save(const char *app, int by);

#ifdef __cplusplus
}
#endif
