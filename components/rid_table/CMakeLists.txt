idf_component_register(
    SRCS "rid_table.c"
    INCLUDE_DIRS "include"
    # rid_link is required from HERE and not from main so the device toolchain
    # actually compiles it: a component nothing reaches is silently left out of
    # the build, and then its first real compile is the day the co-processor
    # lands. rid_table is the right owner -- the link is how this table gets
    # fed. The linker drops the unused code from the image either way.
    REQUIRES odid rid_link
)
