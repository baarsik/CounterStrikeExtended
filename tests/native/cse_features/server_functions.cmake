# Copies functions of the engine from files that are too large to compile whole.
function(extract_functions output)
    set(text "")
    foreach(entry IN LISTS ARGN)
        string(REGEX MATCH "^([^|]+)[|](.+)$" matched "${entry}")
        set(path "${CSE_SRC}/engine/${CMAKE_MATCH_1}")
        set(signature "\n${CMAKE_MATCH_2}\n{\n")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
        file(READ "${path}" source)
        string(FIND "${source}" "${signature}" begin)
        if(begin EQUAL -1)
            message(FATAL_ERROR "${path} has no ${CMAKE_MATCH_2}")
        endif()
        string(SUBSTRING "${source}" ${begin} -1 source)
        string(FIND "${source}" "\n}\n" end)
        math(EXPR end "${end} + 3")
        string(SUBSTRING "${source}" 0 ${end} source)
        string(APPEND text "${source}")
    endforeach()
    file(WRITE "${output}" "${text}")
endfunction()

extract_functions("${CMAKE_CURRENT_BINARY_DIR}/engine/server_functions.inc"
    "common.cpp|const char* COM_Parse( const char* data )"
    "sv_main.cpp|void SetCStrikeFlags()"
    "sv_main.cpp|void SV_New_f()"
    "sv_main.cpp|void SV_ActivateServer( int runPhysics )")
file(READ "${CSE_SRC}/engine/sv_main.cpp" source)
# The list puts the semicolons back between them.
string(REGEX MATCHALL "\nconstexpr (int|double) SERVER_[A-Z_]+ = [0-9.]+" constants "${source}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/engine/server_constants.inc" "${constants};\n")
