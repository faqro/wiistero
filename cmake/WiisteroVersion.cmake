# Parses the release version in the VERSION file: <trystero-version><stage><N>[-p<K>], for example 0.27.0r5 or 0.27.0a3.
#
#   WIISTERO_VERSION_STRING     0.27.0a4         the full string
#   WIISTERO_PROTOCOL_VERSION   0.27.0           the Trystero wire protocol this release speaks (also project(VERSION))
#   WIISTERO_STAGE              a | b | rc | r   (r = stable)
#   WIISTERO_REVISION           4                the Nth Wiistero release for that protocol version
#   WIISTERO_PLATFORM_PATCH     0                the -p<K> suffix (platform-only rebuilds), 0 when absent
#
# The grammar is the single source of truth shared with scripts/wiistero_version.py (docs/reference/versioning.md).

function(wiistero_parse_version version_file)
    file(STRINGS "${version_file}" version_string LIMIT_COUNT 1)
    string(STRIP "${version_string}" version_string)
    if(NOT version_string MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)(a|b|rc|r)([0-9]+)(-p([0-9]+))?$")
        message(FATAL_ERROR "${version_file}: '${version_string}' is not <trystero-version><stage><N>[-p<K>] "
                            "(for example 0.27.0r5 or 0.27.0a3)")
    endif()
    set(WIISTERO_VERSION_STRING "${version_string}" PARENT_SCOPE)
    set(WIISTERO_PROTOCOL_VERSION "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(WIISTERO_STAGE "${CMAKE_MATCH_2}" PARENT_SCOPE)
    set(WIISTERO_REVISION "${CMAKE_MATCH_3}" PARENT_SCOPE)
    if(CMAKE_MATCH_5)
        set(WIISTERO_PLATFORM_PATCH "${CMAKE_MATCH_5}" PARENT_SCOPE)
    else()
        set(WIISTERO_PLATFORM_PATCH 0 PARENT_SCOPE)
    endif()
endfunction()
