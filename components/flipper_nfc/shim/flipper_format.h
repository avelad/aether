/* The NFC tree spells this flat; upstream's sub-GHz tree spells it
 * <lib/flipper_format/flipper_format.h>. Same file, two include paths, because
 * the two trees were vendored from different depths. Forwarding here keeps both
 * verbatim and leaves exactly one implementation, built in flipper_core. */
#pragma once
#include <lib/flipper_format/flipper_format.h>
