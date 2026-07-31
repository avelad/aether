# Generate a component's string tables from its i18n/<PREFIX>/<lang>.json.
#
# Regenerated on every build, so a translation cannot be edited and forgotten —
# the failure mode of a checked-in generated file is silent, because the old
# string simply stays. The generated .inc is not versioned for the same reason,
# and because a 570-line diff for one new string hides the one line that
# actually changed.
function(aether_i18n_generate target)
    file(GLOB dirs LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/i18n/*")
    foreach(dir ${dirs})
        if(IS_DIRECTORY "${dir}")
            get_filename_component(prefix "${dir}" NAME)
            get_filename_component(comp "${CMAKE_CURRENT_SOURCE_DIR}" NAME)
            set(out "${CMAKE_CURRENT_BINARY_DIR}/${comp}_i18n_${prefix}.inc")
            file(GLOB srcs "${dir}/*")
            add_custom_command(
                OUTPUT "${out}"
                COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/gen-i18n.py" "${dir}" "${prefix}" "${out}"
                DEPENDS ${srcs} "${CMAKE_SOURCE_DIR}/tools/gen-i18n.py"
                COMMENT "i18n: ${prefix} for ${target}"
                VERBATIM)
            string(MAKE_C_IDENTIFIER "${target}_i18n_${prefix}" tname)
            add_custom_target(${tname} DEPENDS "${out}")
            add_dependencies(${target} ${tname})
            target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
        endif()
    endforeach()
endfunction()
