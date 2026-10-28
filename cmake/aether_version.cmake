# The version an image carries in esp_app_desc_t.version (PROJECT_VER).
#
# The NUMBER is the project's version.txt, MAJOR.MINOR.PATCH, written by
# release-please in its release pull request -- never by hand (docs/RELEASES.md).
#
# A RELEASE BUILD (AETHER_RELEASE=1 in the environment, which only the release
# workflow sets) carries the bare number: "1.0.0". Everything else is a
# development build and says which source it was built from, as semver build
# metadata: "1.0.0+g1a2b3c4d", the last commit that touched the image's inputs,
# plus ".<hash>" of the uncommitted changes to them when there are any.
#
# Why the co-processor cares: the P4 pushes the co-processor it carries when the
# running one is a different build (os_update.c, COPROCESSOR §4.2). Between two
# releases the number does not move, so the commit is what tells two
# development builds apart -- and naming only the co-processor's own inputs
# keeps a P4-only change from pushing an unchanged co-processor again.
#
#   aether_version(<version.txt> <input path>...)
#
# The input paths are relative to the repository root.
function(aether_version version_file)
    file(STRINGS "${version_file}" base LIMIT_COUNT 1)
    string(STRIP "${base}" base)
    if(NOT base MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "${version_file} must hold MAJOR.MINOR.PATCH, not \"${base}\"")
    endif()

    if("$ENV{AETHER_RELEASE}" STREQUAL "1")
        set(PROJECT_VER "${base}" PARENT_SCOPE)
        return()
    endif()

    get_filename_component(dir "${version_file}" DIRECTORY)
    find_package(Git QUIET)
    set(id "local")
    if(GIT_FOUND)
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --show-toplevel
                        WORKING_DIRECTORY "${dir}" OUTPUT_VARIABLE top
                        OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE rc ERROR_QUIET)
        if(rc EQUAL 0)
            execute_process(COMMAND "${GIT_EXECUTABLE}" log -1 --format=%h --abbrev=8 -- ${ARGN}
                            WORKING_DIRECTORY "${top}" OUTPUT_VARIABLE commit
                            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(commit)
                set(id "g${commit}")
            endif()
            # Tracked edits and untracked files both change the image.
            execute_process(COMMAND "${GIT_EXECUTABLE}" diff HEAD --no-ext-diff -- ${ARGN}
                            WORKING_DIRECTORY "${top}" OUTPUT_VARIABLE diff ERROR_QUIET)
            execute_process(COMMAND "${GIT_EXECUTABLE}" ls-files --others --exclude-standard -- ${ARGN}
                            WORKING_DIRECTORY "${top}" OUTPUT_VARIABLE untracked ERROR_QUIET)
            if(diff OR untracked)
                string(SHA1 dirty "${diff}${untracked}")
                string(SUBSTRING "${dirty}" 0 6 dirty)
                set(id "${id}.${dirty}")
            endif()
        endif()
    endif()
    # esp_app_desc_t.version holds 31 characters; this is at most 22.
    set(PROJECT_VER "${base}+${id}" PARENT_SCOPE)
endfunction()
