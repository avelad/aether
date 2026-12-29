#include "os_words.h"

#include "os_i18n.h"

#include "os_words_i18n_OS_W.inc"

const char *os_word(int id)
{
    if (id < OS_W_FIRST || id >= OS_W_END) {
        return "";
    }
    const char *t = OS_W_STR[os_i18n_lang()][id - OS_W_FIRST];
    return t ? t : OS_W_STR[OS_LANG_EN][id - OS_W_FIRST];
}
