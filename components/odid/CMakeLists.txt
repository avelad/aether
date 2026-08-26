idf_component_register(
    SRCS "libopendroneid/opendroneid.c" "odid_container.c"
    INCLUDE_DIRS "libopendroneid" "include"
)

# libopendroneid is vendored Apache-2.0 source, kept byte-identical to upstream
# so it can be updated by copying over it. Its printf debug dumps use %u for
# uint32_t — correct where uint32_t is `unsigned int`, wrong on riscv32 where it
# is `long unsigned int`. IDF builds with -Werror=format, so the FIRMWARE DID
# NOT COMPILE AT ALL from the moment this was vendored; the simulator, which is
# a different toolchain, never noticed. Downgrading the warning for this one
# file is the fix that does not fork the dependency.
#
# Only the printf helpers are affected, and nothing here calls them. The
# encoders and decoders we actually use are untouched.
#
# stringop-truncation joins it for the same reason, and only appears at -O2:
# GCC can see the string lengths once it inlines. The three sites it flags copy
# exactly 20, 23 and 20 bytes into fields of the same size, which is what ASTM
# F3411 asks for -- those are fixed-width ASCII fields that are NOT terminated,
# and a NUL in the last byte would be a protocol error, not a fix.
set_source_files_properties(libopendroneid/opendroneid.c
    PROPERTIES COMPILE_OPTIONS
    "-Wno-error=format;-Wno-format;-Wno-error=stringop-truncation;-Wno-stringop-truncation")
