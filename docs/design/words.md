# Words

Aether speaks English, Spanish, French, German, Italian and Portuguese. Short,
plain sentences are easier to read, and to translate.

## Guidelines

| Do | Instead of |
| --- | --- |
| *Save* | *OK* |
| *Delete this note?* | *Are you sure?* |
| *The card is full. Delete something and try again.* | *Write error 28* |
| *5 min ago* | *Last update timestamp: 12:04:33* |
| *No sensors yet* | *0 results* |

- A button is a verb.
- An answer names what one gets: *Signal*, not *Sort by signal*.
- Only the first word has a capital: *Add a sensor*.
- No full stop after a title or a button. A sentence has one.
- The ellipsis is one character (`…`) and the apostrophe is the straight one (`'`).
- Say *you* only when it is needed, and never blame.

## Words that are shared

The common ones are already translated. An app does not translate them again:

```c
#include "os_words.h"

os_button(row, os_word(OS_W_CANCEL), close_cb, NULL);
```

[os_words.h](../../components/os_words/include/os_words.h)

The project keeps one translation of each frequent term in
[glossary.json](../../tools/ci/glossary.json). *Save* is *Speichern* everywhere,
never *Sichern*.

## Figures

Numbers, units and ages are written by [`os_fmt`](../components/figures.md): the
decimal mark is a comma in five of the six languages.

An app's own texts are explained in [Languages](../sdk/languages.md).
