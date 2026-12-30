include_guard(GLOBAL)
get_filename_component(_CSE_METAL_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_METAL_COMPILER "" CACHE FILEPATH "Offline Metal compiler (xcrun --toolchain Metal --find metal)")
set(CSE_METAL_LINKER "" CACHE FILEPATH "Offline metallib linker")
# Default to the installed Metal toolchain; explicit values are kept. xcrun finds it only through an
# Xcode developer directory, so also try installed Xcode apps when xcode-select names the Command Line Tools.
if(APPLE AND (NOT CSE_METAL_COMPILER OR NOT CSE_METAL_LINKER))
    file(GLOB _cse_xcode_developer_dirs LIST_DIRECTORIES true "/Applications/Xcode*.app/Contents/Developer")
    foreach(_cse_developer_dir "" ${_cse_xcode_developer_dirs})
        set(_cse_xcrun xcrun)
        if(_cse_developer_dir)
            set(_cse_xcrun "${CMAKE_COMMAND}" -E env "DEVELOPER_DIR=${_cse_developer_dir}" xcrun)
        endif()
        execute_process(COMMAND ${_cse_xcrun} --toolchain Metal --find metal
            OUTPUT_VARIABLE _cse_metal_compiler ERROR_QUIET RESULT_VARIABLE _cse_metal_status
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        execute_process(COMMAND ${_cse_xcrun} --toolchain Metal --find metallib
            OUTPUT_VARIABLE _cse_metal_linker ERROR_QUIET RESULT_VARIABLE _cse_metallib_status
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(_cse_metal_status EQUAL 0 AND _cse_metallib_status EQUAL 0
                AND EXISTS "${_cse_metal_compiler}" AND EXISTS "${_cse_metal_linker}")
            if(NOT CSE_METAL_COMPILER)
                set(CSE_METAL_COMPILER "${_cse_metal_compiler}" CACHE FILEPATH "Offline Metal compiler" FORCE)
            endif()
            if(NOT CSE_METAL_LINKER)
                set(CSE_METAL_LINKER "${_cse_metal_linker}" CACHE FILEPATH "Offline metallib linker" FORCE)
            endif()
            break()
        endif()
    endforeach()
endif()
function(cse_add_metal_shaders target)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    if(NOT CSE_BUILD_INVENTORY AND
        (NOT EXISTS "${CSE_METAL_COMPILER}" OR NOT EXISTS "${CSE_METAL_LINKER}"))
        message(FATAL_ERROR "The offline Metal toolchain was not found. Install it with "
            "'xcodebuild -downloadComponent MetalToolchain', pass CSE_METAL_COMPILER and CSE_METAL_LINKER, "
            "or configure with -DCSE_ENABLE_GPU_RENDERER=OFF")
    endif()
    set(tool "${_CSE_METAL_ROOT}/tools/compile_metal_shaders.py")
    set(shaders "${_CSE_METAL_ROOT}/src/engine/render/native/shaders")
    # Any header can reach any library, so editing one rebuilds them all.
    file(GLOB headers CONFIGURE_DEPENDS "${shaders}/metal/*.h" "${shaders}/shared/*.h")
    # Exact arithmetic makes the many logarithms and exponentials of soft smoke more than twice as expensive. Ambient
    # occlusion has as many square roots, sines and cosines.
    set(fast_math_shaders soft_smoke ambient_occlusion)
    # gpu_shader_catalog.cpp includes these headers and uses these symbols.
    foreach(shader legacy_vertex:LegacyVertex legacy_fragment:LegacyFragment effect_vertex:EffectVertex
            radar_primitive:RadarPrimitive radar_mask:RadarMask radar_map:RadarMap blur:Blur
            night_vision:NightVision glass:Glass soft_smoke:SoftSmoke volumetric_fog:VolumetricFog
            ambient_occlusion:AmbientOcclusion)
        string(REPLACE ":" ";" shader "${shader}")
        list(GET shader 0 name)
        list(GET shader 1 symbol)
        set(output "${CMAKE_CURRENT_BINARY_DIR}/metal-shaders/$<CONFIG>/metal_${name}.h")
        set(source "${shaders}/metal/${name}.metal")
        set(math)
        if(name IN_LIST fast_math_shaders)
            set(math --fast-math)
        endif()
        add_custom_command(OUTPUT "${output}"
            COMMAND "${Python3_EXECUTABLE}" "${tool}"
                --source "${source}" --output "${output}" --symbol "kMetal${symbol}"
                --compiler "${CSE_METAL_COMPILER}" --linker "${CSE_METAL_LINKER}"
                --configuration "$<CONFIG>" --deployment-target 14.0 ${math}
            DEPENDS "${source}" ${headers} "${tool}"
            VERBATIM)
        target_sources(${target} PRIVATE "${output}")
    endforeach()
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/metal-shaders/$<CONFIG>")
    # gpu_shader_catalog.cpp serves only the formats whose shaders the target embeds.
    target_compile_definitions(${target} PRIVATE CSE_GPU_SHADERS_METAL=1)
endfunction()
