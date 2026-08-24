cmake_minimum_required(VERSION 3.28)

project(bifrost
    VERSION 1.0.0
    LANGUAGES C CXX
)

include(GNUInstallDirs)
include(FetchContent)

find_package(Vulkan REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)

set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    freetype
    URL https://gitlab.freedesktop.org/freetype/freetype/-/archive/VER-2-14-3/freetype-VER-2-14-3.tar.gz
    URL_HASH SHA256=dc49de6b01a266eef4876a4dd34d9842c475d3e28ff2eff63bd2fb760ab56261
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(freetype)
target_compile_options(freetype PRIVATE "-w")

add_executable(bifrost
    src/app.cpp
    src/app_desktop.cpp
    src/app_input.cpp
    src/app_ui.cpp
    src/app_vulkan.cpp
    src/app_vulkan_texture.cpp
    src/app_wayland.cpp
    src/clipboard.cpp
    src/config.cpp
    src/desktop_entry.cpp
    src/icon_cache.cpp
    src/image.cpp
    src/io.cpp
    src/layer_shell.cpp
    src/main.cpp
    src/texture_atlas.cpp
    src/ui.cpp
    third_party/image_implementation.cpp
)

set_source_files_properties(third_party/image_implementation.cpp PROPERTIES COMPILE_OPTIONS "-w")

target_compile_features(bifrost PRIVATE cxx_std_23)
target_include_directories(bifrost PRIVATE include third_party "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(
    bifrost
    PRIVATE
        Vulkan::Vulkan
        PkgConfig::WAYLAND_CLIENT
        PkgConfig::XKBCOMMON
        freetype
)

find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)

set(SHADER_SOURCES
    src/shaders/ui.vert
    src/shaders/ui.frag
)

set(SPIRV_SHADERS)
foreach(SHADER ${SHADER_SOURCES})
    get_filename_component(SHADER_NAME ${SHADER} NAME)
    set(SPIRV_SHADER "${CMAKE_CURRENT_BINARY_DIR}/shaders/${SHADER_NAME}.spv")
    add_custom_command(
        OUTPUT ${SPIRV_SHADER}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND ${GLSLANG_VALIDATOR} -V "${CMAKE_CURRENT_SOURCE_DIR}/${SHADER}" -o ${SPIRV_SHADER}
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${SHADER}"
        VERBATIM
    )
    list(APPEND SPIRV_SHADERS ${SPIRV_SHADER})
endforeach()

set(EMBEDDED_SHADER_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/bifrost/embedded_shaders.hpp")
add_custom_command(
    OUTPUT "${EMBEDDED_SHADER_HEADER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/bifrost"
    COMMAND
        ${CMAKE_COMMAND}
        -DVERT_SHADER=${CMAKE_CURRENT_BINARY_DIR}/shaders/ui.vert.spv
        -DFRAG_SHADER=${CMAKE_CURRENT_BINARY_DIR}/shaders/ui.frag.spv
        -DOUTPUT=${EMBEDDED_SHADER_HEADER}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedShaders.cmake"
    DEPENDS ${SPIRV_SHADERS} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedShaders.cmake"
    VERBATIM
)

add_custom_target(bifrost_embedded_shaders DEPENDS "${EMBEDDED_SHADER_HEADER}")
add_dependencies(bifrost bifrost_embedded_shaders)
target_sources(bifrost PRIVATE "${EMBEDDED_SHADER_HEADER}")

install(TARGETS bifrost RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES LICENSE config.example.toml docs/configuration.md DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(FILES third_party/README.md DESTINATION "${CMAKE_INSTALL_DOCDIR}" RENAME dependencies.md)
install(FILES third_party/stb/LICENSE DESTINATION "${CMAKE_INSTALL_DOCDIR}/licenses" RENAME stb.txt)
install(FILES third_party/nanosvg/LICENSE DESTINATION "${CMAKE_INSTALL_DOCDIR}/licenses" RENAME nanosvg.txt)
install(FILES "${freetype_SOURCE_DIR}/LICENSE.TXT" DESTINATION "${CMAKE_INSTALL_DOCDIR}/licenses" RENAME freetype-overview.txt)
install(FILES "${freetype_SOURCE_DIR}/docs/FTL.TXT" DESTINATION "${CMAKE_INSTALL_DOCDIR}/licenses" RENAME freetype.txt)
