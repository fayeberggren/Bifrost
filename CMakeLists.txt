cmake_minimum_required(VERSION 3.20)

project(bifrost
    VERSION 1.0.0
    LANGUAGES CXX
)

include(GNUInstallDirs)

find_package(Vulkan REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
pkg_check_modules(GDK_PIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)
pkg_check_modules(LIBRSVG REQUIRED IMPORTED_TARGET librsvg-2.0)

add_executable(bifrost
    src/app.cpp
    src/app_desktop.cpp
    src/app_input.cpp
    src/app_ui.cpp
    src/app_vulkan.cpp
    src/app_vulkan_texture.cpp
    src/app_wayland.cpp
    src/config.cpp
    src/desktop_entry.cpp
    src/icon_cache.cpp
    src/io.cpp
    src/layer_shell.cpp
    src/main.cpp
    src/texture_atlas.cpp
    src/ui.cpp
)

target_compile_features(bifrost PRIVATE cxx_std_23)
target_include_directories(bifrost PRIVATE include "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(
    bifrost
    PRIVATE
        Vulkan::Vulkan
        PkgConfig::WAYLAND_CLIENT
        PkgConfig::XKBCOMMON
        PkgConfig::FREETYPE
        PkgConfig::FONTCONFIG
        PkgConfig::GDK_PIXBUF
        PkgConfig::LIBRSVG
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
install(FILES LICENSE config.example.toml DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(DIRECTORY docs/ DESTINATION "${CMAKE_INSTALL_DOCDIR}")
