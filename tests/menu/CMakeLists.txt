# Headless unit tests for src/modules/menu.
#
# Standalone project: it reuses only the portable core translation units (no
# SQLite, no Endstone SDK) so the menu module can be tested before a full plugin
# build is available. Use tests/run-menu.ps1, which injects the clang-cl
# toolchain first.

cmake_minimum_required(VERSION 3.29)

project(edi_menu_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

get_filename_component(XXHH_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

set(EDI_CORE_TEST_SOURCES
    "${XXHH_REPO_ROOT}/src/core/types.cpp"
    "${XXHH_REPO_ROOT}/src/core/util.cpp"
    "${XXHH_REPO_ROOT}/src/core/toml.cpp"
    "${XXHH_REPO_ROOT}/src/core/config.cpp"
    "${XXHH_REPO_ROOT}/src/core/messaging.cpp"
    "${XXHH_REPO_ROOT}/src/core/lang_builtin.cpp"
    "${XXHH_REPO_ROOT}/src/core/clock.cpp"
    "${XXHH_REPO_ROOT}/src/core/cooldowns.cpp"
    "${XXHH_REPO_ROOT}/src/core/command_registry.cpp"
    "${XXHH_REPO_ROOT}/src/core/menu.cpp"
    "${XXHH_REPO_ROOT}/src/core/events.cpp"
    "${XXHH_REPO_ROOT}/src/core/module_catalog.cpp"
)

file(GLOB EDI_MENU_SOURCES CONFIGURE_DEPENDS "${XXHH_REPO_ROOT}/src/modules/menu/*.cpp")
file(GLOB EDI_MENU_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(edi_menu_tests
    ${EDI_MENU_TEST_SOURCES}
    ${EDI_MENU_SOURCES}
    ${EDI_CORE_TEST_SOURCES}
)

target_include_directories(edi_menu_tests PRIVATE
    "${XXHH_REPO_ROOT}/include"
    "${XXHH_REPO_ROOT}/src/modules/menu"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(MSVC)
    target_compile_definitions(edi_menu_tests PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN _ITERATOR_DEBUG_LEVEL=0)
    target_compile_options(edi_menu_tests PRIVATE /W4 /EHsc /utf-8)
endif()

set_target_properties(edi_menu_tests PROPERTIES OUTPUT_NAME "edi_menu_tests")