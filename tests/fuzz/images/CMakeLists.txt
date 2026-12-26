cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzImages LANGUAGES C CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(source "${CSE_ROOT}/src")
set(CSE_SDK_DIR "${source}")
set(vgui "${source}/utils/vgui/lib-src/vgui")
set(bitmaps "${CSE_ROOT}/tests/native/bmp_records/extract_loaders.py")
set(images "${CMAKE_CURRENT_LIST_DIR}/extract_images.py")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${bitmaps}" "${images}"
    "${source}/engine/bitmap_win.cpp" "${source}/engine/vgui_int.cpp" "${source}/engine/gl_warp.cpp"
    "${source}/engine/image_consistency.cpp" "${source}/engine/gl_rmain.cpp"
    "${source}/engine/vgui_EngineSurfaceHW.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${bitmaps}" "${CSE_ROOT}" "${generated}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${images}" "${source}" "${generated}" COMMAND_ERROR_IS_FATAL ANY)

set(library "${vgui}/BitmapTGA.cpp" "${vgui}/Bitmap.cpp" "${vgui}/DataInputStream.cpp" "${vgui}/Image.cpp"
    "${vgui}/Color.cpp" "${vgui}/common/fileimage.cpp" "${vgui}/common/vfontdata.cpp" vgui_application.cpp)
# The library has its own copy of the headers that the client uses.
set_source_files_properties(${library} PROPERTIES INCLUDE_DIRECTORIES "${vgui}/include")
set(client client_pictures.cpp "${source}/game_shared/vgui_loadtga.cpp")
if(MSVC)
    # An exported class needs all its virtual functions, and those need the rest of the library. A copy of the
    # first header without the export comes before each file, and the include guard then skips the original.
    foreach(user IN ITEMS library client)
        set(header "${source}/utils/vgui/include/VGUI.h")
        if(user STREQUAL "library")
            set(header "${vgui}/include/VGUI.h")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}")
        file(READ "${header}" text)
        string(REGEX REPLACE "__declspec\\( *dll(export|import) *\\)" "" text "${text}")
        file(WRITE "${generated}/${user}_vgui.h" "${text}")
        set_property(SOURCE ${${user}} APPEND PROPERTY COMPILE_OPTIONS "/FI${generated}/${user}_vgui.h")
    endforeach()
endif()
cse_add_fuzzer(images_fuzzer 16000 images_fuzzer.cpp ${client} ${library} "${source}/common/image_codec.cpp")
target_include_directories(images_fuzzer PRIVATE "${generated}" "${source}/engine" "${source}/common"
    "${source}/public" "${source}/pm_shared" "${source}/cl_dll" "${source}/game_shared"
    "${source}/utils/vgui/include" "${vgui}/common")
include("${CSE_ROOT}/cmake/WebPDependency.cmake")
cse_link_webp(images_fuzzer)
