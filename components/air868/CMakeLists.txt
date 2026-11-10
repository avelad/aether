# Pure C, no ESP-IDF dependency: the host test builds it as it is.
idf_component_register(
    SRCS "air868.c"
    INCLUDE_DIRS "include"
)
