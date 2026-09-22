/* Upstream's core/common_defines.h, reduced to what the vendored trees include
 * it for: the small macros (UNUSED, MIN, MAX, COUNT_OF) and the check family.
 * All of those already live in our <furi.h>, so this header exists to satisfy
 * the spelling the vendored sources use rather than to add anything. */
#pragma once

#include "furi.h"
#include "core/check.h"
