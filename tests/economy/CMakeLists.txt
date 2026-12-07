# xxhh_edi economy/shop unit tests - a standalone headless CMake project.
#
# It compiles only the portable core units, the economy/shop modules and the
# vendored SQLite amalgamation, so the test binary needs no Endstone runtime.
# Usage (from tests/run-economy.ps1):
#   cmake -S tests/economy -B build/economy -G Ninja ...

cmake_minimum_required(VERSION 3.29)

project(edi_economy_tests LANGUAGES C CXX)

get_filename_component(XXHH_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

if(WIN32)
    if(NOT (CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
        message(FATAL_ERROR
            "edi_economy_tests requires clang-cl on Windows (detected ${CMAKE_CXX_COMPILER_ID}, frontend "
            "${CMAKE_CXX_COMPILER_FRONTEND_VARIANT}).")
    endif()
    set(CMAKE_LINKER_TYPE LLD)
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _ITERATOR_DEBUG_LEVEL=0)
endif()

if(NOT CMAKE_GENERATOR MATCHES "^Ninja")
    message(FATAL_ERROR "edi_economy_tests requires the Ninja generator.")
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
if(NOT CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
    message(FATAL_ERROR "edi_economy_tests only supports Release / RelWithDebInfo builds.")
endif()

# ---------------------------------------------------------------------------
# Vendored SQLite3 (C target)
# ---------------------------------------------------------------------------

add_library(edi_sqlite3 STATIC "${XXHH_ROOT}/third_party/sqlite3/sqlite3.c")
target_include_directories(edi_sqlite3 PUBLIC "${XXHH_ROOT}/third_party/sqlite3")
set_target_properties(edi_sqlite3 PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
)
if(MSVC)
    target_compile_options(edi_sqlite3 PRIVATE /W0)
    target_compile_definitions(edi_sqlite3 PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# ---------------------------------------------------------------------------
# Portable core units (no Endstone SDK headers)
# ---------------------------------------------------------------------------

set(EDI_PORTABLE_SOURCES
    "${XXHH_ROOT}/src/core/types.cpp"
    "${XXHH_ROOT}/src/core/util.cpp"
    "${XXHH_ROOT}/src/core/toml.cpp"
    "${XXHH_ROOT}/src/core/config.cpp"
    "${XXHH_ROOT}/src/core/database.cpp"
    "${XXHH_ROOT}/src/core/messaging.cpp"
    "${XXHH_ROOT}/src/core/lang_builtin.cpp"
    "${XXHH_ROOT}/src/core/clock.cpp"
    "${XXHH_ROOT}/src/core/cooldowns.cpp"
    "${XXHH_ROOT}/src/core/command_registry.cpp"
    "${XXHH_ROOT}/src/core/menu.cpp"
    "${XXHH_ROOT}/src/core/events.cpp"
    "${XXHH_ROOT}/src/core/module_catalog.cpp"
)

# ---------------------------------------------------------------------------
# Economy / shop modules under test
# ---------------------------------------------------------------------------

set(EDI_MODULE_SOURCES
    "${XXHH_ROOT}/src/modules/economy/economy_service.cpp"
    "${XXHH_ROOT}/src/modules/economy/economy_module.cpp"
    "${XXHH_ROOT}/src/modules/shop/shop_service.cpp"
    "${XXHH_ROOT}/src/modules/shop/shop_module.cpp"
)

file(GLOB EDI_ECONOMY_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(edi_economy_tests
    ${EDI_ECONOMY_TEST_SOURCES}
    "${XXHH_ROOT}/tests/core/test_main.cpp"
    ${EDI_PORTABLE_SOURCES}
    ${EDI_MODULE_SOURCES}
)

target_include_directories(edi_economy_tests PRIVATE
    "${XXHH_ROOT}/include"
    "${XXHH_ROOT}/src"
    "${XXHH_ROOT}/tests/core"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(edi_economy_tests PRIVATE edi_sqlite3)

if(MSVC)
    target_compile_options(edi_economy_tests PRIVATE /W4 /EHsc /utf-8)
endif()

set_target_properties(edi_economy_tests PROPERTIES OUTPUT_NAME "edi_economy_tests")