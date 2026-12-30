# Languages

Aether speaks English, Spanish, French, German, Italian and Portuguese. An app in the
Store has its texts in all six.

## The texts

One file for each language, with the names in alphabetical order:

```json
{
  "T_DEVICES": "Devices",
  "T_FOUND": "%d sensors",
  "T_NONE": "No sensors yet"
}
```

```
i18n/T/en.json
i18n/T/es.json
i18n/T/fr.json …
```

English is the list of names, and what is shown when another language lacks one. The
build refuses a `%d` that is a `%s` in another language, and a name that English does
not have.

## Using them

The build turns the folder `i18n/T` into `<id>_i18n_T.inc`, with a number for each
name and the table of texts:

```c
#include "os_i18n.h"
#include "garden_i18n_T.inc"

static const char *T(int id)
{
    const char *text = T_STR[os_i18n_lang()][id];
    return text ? text : T_STR[OS_LANG_EN][id];
}

os_label(page, T(T_NONE), &aether_font_26, OS_C_TEXT);
```

The device restarts when its language changes, so an app never has to change its
texts while it is open.

## What is already translated

- The common words: *Cancel*, *Save*, *No microSD card*… Use [`os_word()`](../design/words.md#words-that-are-shared).
- Figures, units and ages. Use [`os_fmt`](../components/figures.md).

## Guidelines

- Write whole sentences. Two halves put together do not work in German.
- Leave room: German and French are up to 40 % longer.
- Look at every screen in German before you finish. [Testing](test.md) says how.
