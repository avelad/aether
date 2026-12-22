/*
 * Flipper's lib/subghz blocks and Manchester decoder, as the vendored Weather
 * Station protocols use them: the files of libraries/flipper-subghz, verbatim,
 * compiled into the app (an app links nothing of the firmware's port).
 */
// NOLINTBEGIN(bugprone-suspicious-include): verbatim files, as the comment above says
#include "../../../libraries/flipper-subghz/lib/subghz/blocks/decoder.c"
#include "../../../libraries/flipper-subghz/lib/subghz/blocks/math.c"
#include "../../../libraries/flipper-subghz/lib/toolbox/manchester_decoder.c"
// NOLINTEND(bugprone-suspicious-include)
