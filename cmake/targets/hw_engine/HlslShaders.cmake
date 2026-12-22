include_guard(GLOBAL)
get_filename_component(_CSE_HLSL_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

# Checks when the target builds that the generated headers match the HLSL. Arguments are passed on to the tool.
function(_cse_check_hlsl_shaders target)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(tool "${_CSE_HLSL_ROOT}/tools/compile_hlsl_shaders.py")
    set(shaders "${_CSE_HLSL_ROOT}/src/engine/render/native/shaders")
    file(GLOB inputs CONFIGURE_DEPENDS "${shaders}/hlsl/*" "${shaders}/shared/*" "${shaders}/generated/*")
    set(stamp "${CMAKE_CURRENT_BINARY_DIR}/hlsl-shaders/${target}.stamp")
    add_custom_command(OUTPUT "${stamp}"
        COMMAND "${Python3_EXECUTABLE}" "${tool}" --check --stamp "${stamp}" ${ARGN}
        DEPENDS ${inputs} "${tool}"
        COMMENT "Checking the generated GPU shaders"
        VERBATIM)
    target_sources(${target} PRIVATE "${stamp}")
endfunction()

# For a target that does not embed the generated headers but compiles the shared headers they are made from. An
# edit there makes them stale, which only warns, because regenerating needs Windows.
function(cse_warn_stale_hlsl_shaders target)
    _cse_check_hlsl_shaders(${target} --warn)
endfunction()

# Embeds the committed DXBC and SPIR-V shaders in a target that compiles gpu_shader_catalog.cpp:
#   cse_add_hlsl_shaders(<target> [DXBC] [SPIRV])
# Without formats, Windows gets both. Other platforms get SPIR-V, which only tests use there.
#
# The build checks that the generated headers match the HLSL, and needs no shader compiler for that.
# tools/compile_hlsl_shaders.py explains how to regenerate them.
function(cse_add_hlsl_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "DXBC;SPIRV" "" "")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "cse_add_hlsl_shaders: unknown arguments ${arg_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT arg_DXBC AND NOT arg_SPIRV)
        set(arg_SPIRV TRUE)
        if(WIN32)
            set(arg_DXBC TRUE)
        endif()
    endif()

    set(formats "")
    foreach(format DXBC SPIRV)
        if(arg_${format})
            string(TOLOWER "${format}" name)
            list(APPEND formats --format "${name}")
            # gpu_shader_catalog.cpp serves only the formats whose shaders the target embeds.
            target_compile_definitions(${target} PRIVATE "CSE_GPU_SHADERS_${format}=1")
        endif()
    endforeach()

    _cse_check_hlsl_shaders(${target} ${formats})
    target_include_directories(${target} PRIVATE
        "${_CSE_HLSL_ROOT}/src/engine/render/native/shaders/generated")
endfunction()
