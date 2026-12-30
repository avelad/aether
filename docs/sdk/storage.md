# Keeping data

Each app has a folder of its own on the card, `/sdcard/appdata/<id>/`. It stays when
the app is updated, and the Store offers to delete it when the app is removed.

## Small files

`os_appdata_write()` replaces a whole file. If the power goes in the middle, the old
one or the new one is there, never half of it.

```c
#include "os_appdata.h"

typedef struct {
    uint8_t version;
    uint8_t band;
    uint8_t order;
} settings_t;

static settings_t s_set;

static void load(void)
{
    if (os_appdata_read("settings", &s_set, sizeof s_set) != sizeof s_set || s_set.version != 1) {
        s_set = (settings_t){.version = 1};   /* the first time */
    }
}

static void save(void)
{
    os_appdata_write("settings", &s_set, sizeof s_set);
}
```

- Put a version first, so that a later release can read the file or leave it.
- Write when something changes or the app closes, not all the time: it takes a few milliseconds.
- Names have lower-case letters, digits, `.`, `_` and `-`, and at most one folder: `logs/today`.

## Big files

For what does not fit in memory, ask for the path and use the C library:

```c
char path[128];
if (os_appdata_path("log.csv", path, sizeof path) > 0) {
    FILE *f = fopen(path, "a");
    if (f) {
        fprintf(f, "%lld,%.1f\n", (long long)os_time_now(), t);
        fclose(f);
    }
}
```

## Without a card

An app from the card has a card, but it can be pulled out. The functions then return
`false` or `-1`: say it with `os_word(OS_W_NO_CARD)`, and keep in memory what the
person made.

## Settings of the system

What an app remembers, and what it should not, is in
[Lists and navigation](../design/lists.md#what-an-app-remembers).

## API

[os_appdata.h](../../components/os_appload/include/os_appdata.h)
