# xxhh_edi - Endstone 0.11.13 plugin for BDS 1.26.52.3.
#
# Build constraints (see docs/architecture.md section 8):
#   * Windows + clang-cl (MSVC frontend) + Ninja + CMake >= 3.29, Release only
#   * lld-link, _ITERATOR_DEBUG_LEVEL=0 (BDS ships a Release CRT)
#   * Endstone is consumed through FetchContent but always points at a local
#     source tree (FETCHCONTENT_SOURCE_DIR_ENDSTONE) so configure never needs
#     the network.
#   * SQLite is vendored as an amalgamation and linked statically.

cmake_minimum_required(VERSION 3.29)

project(xxhh_edi VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

if(WIN32)
    if(NOT (CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC"))
        message(FATAL_ERROR
            "xxhh_edi requires clang-cl on Windows (detected ${CMAKE_CXX_COMPILER_ID}, frontend "
            "${CMAKE_CXX_COMPILER_FRONTEND_VARIANT}).")
    endif()
    set(CMAKE_LINKER_TYPE LLD)
    set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _ITERATOR_DEBUG_LEVEL=0)
endif()

if(NOT CMAKE_GENERATOR MATCHES "^Ninja")
    message(FATAL_ERROR "xxhh_edi requires the Ninja generator (detected '${CMAKE_GENERATOR}').")
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
if(NOT CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
    message(FATAL_ERROR "xxhh_edi only supports Release / RelWithDebInfo builds (got '${CMAKE_BUILD_TYPE}').")
endif()

# ---------------------------------------------------------------------------
# Local dependency locations (override with -D...=... for another machine)
# ---------------------------------------------------------------------------

set(XXHH_ENDSTONE_SOURCE_DIR "D:/C++/deps/endstone-0.11.13"
    CACHE PATH "Local Endstone v0.11.13 source tree")
set(XXHH_EXPECTED_LITE_SOURCE_DIR "D:/C++/deps/expected-lite"
    CACHE PATH "Local expected-lite v0.8.0 source tree (Endstone dependency)")
set(XXHH_SQLITE3_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite3"
    CACHE PATH "Directory containing the SQLite3 amalgamation (sqlite3.c/sqlite3.h)")

foreach(dep IN ITEMS XXHH_ENDSTONE_SOURCE_DIR XXHH_EXPECTED_LITE_SOURCE_DIR XXHH_SQLITE3_SOURCE_DIR)
    if(NOT EXISTS "${${dep}}")
        message(FATAL_ERROR "xxhh_edi dependency not found: ${dep}=${${dep}}")
    endif()
endforeach()

include(FetchContent)

set(FETCHCONTENT_SOURCE_DIR_ENDSTONE "${XXHH_ENDSTONE_SOURCE_DIR}" CACHE PATH "" FORCE)
set(FETCHCONTENT_SOURCE_DIR_EXPECTED-LITE "${XXHH_EXPECTED_LITE_SOURCE_DIR}" CACHE PATH "" FORCE)

FetchContent_Declare(
    endstone
    GIT_REPOSITORY https://github.com/EndstoneMC/endstone.git
    GIT_TAG v0.11.13
)
FetchContent_MakeAvailable(endstone)

# ---------------------------------------------------------------------------
# SQLite3 amalgamation (C target, statically linked into the plugin DLL)
# ---------------------------------------------------------------------------

add_library(edi_sqlite3 STATIC "${XXHH_SQLITE3_SOURCE_DIR}/sqlite3.c")
target_include_directories(edi_sqlite3 PUBLIC "${XXHH_SQLITE3_SOURCE_DIR}")
set_target_properties(edi_sqlite3 PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
)
if(MSVC)
    target_compile_options(edi_sqlite3 PRIVATE /W0)
    target_compile_definitions(edi_sqlite3 PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# ---------------------------------------------------------------------------
# Core framework sources
# ---------------------------------------------------------------------------

# Portable units: no Endstone SDK header, reused by the unit-test binary.
set(EDI_PORTABLE_SOURCES
    src/core/types.cpp
    src/core/util.cpp
    src/core/toml.cpp
    src/core/config.cpp
    src/core/database.cpp
    src/core/messaging.cpp
    src/core/lang_builtin.cpp
    src/core/clock.cpp
    src/core/cooldowns.cpp
    src/core/command_registry.cpp
    src/core/menu.cpp
    src/core/events.cpp
    src/core/module_catalog.cpp
)

# Endstone-bound adapters: SDK headers allowed only here and in plugin.cpp.
set(EDI_ENDSTONE_SOURCES
    src/core/scheduler.cpp
    src/core/world.cpp
    src/core/forms.cpp
    src/core/event_bus.cpp
    src/core/registration.cpp
)

# Feature modules are picked up automatically so the composition root needs no
# edit when a module lands (self-registration via EDI_REGISTER_MODULE).
file(GLOB_RECURSE EDI_MODULE_SOURCES CONFIGURE_DEPENDS "src/modules/*.cpp")

# ---------------------------------------------------------------------------
# Plugin DLL: build/endstone_xxhh_edi.dll
# ---------------------------------------------------------------------------

endstone_add_plugin(xxhh_edi
    src/plugin.cpp
    ${EDI_PORTABLE_SOURCES}
    ${EDI_ENDSTONE_SOURCES}
    ${EDI_MODULE_SOURCES}
)

target_include_directories(xxhh_edi PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(xxhh_edi PRIVATE edi_sqlite3)
if(MSVC)
    target_compile_options(xxhh_edi PRIVATE /W4 /EHsc /utf-8)
endif()

# ---------------------------------------------------------------------------
# Core unit tests (headless; no BDS runtime needed)
# ---------------------------------------------------------------------------

option(EDI_BUILD_TESTS "Build the core unit-test executable" ON)

if(EDI_BUILD_TESTS)
    file(GLOB EDI_TEST_SOURCES CONFIGURE_DEPENDS "tests/core/*.cpp")
    if(NOT EDI_TEST_SOURCES)
        message(WARNING "EDI_BUILD_TESTS is ON but tests/core has no sources")
    else()
        add_executable(edi_core_tests
            ${EDI_TEST_SOURCES}
            ${EDI_PORTABLE_SOURCES}
            src/core/registration.cpp
        )
        target_include_directories(edi_core_tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
        )
        target_link_libraries(edi_core_tests PRIVATE edi_sqlite3 endstone::endstone)
        if(MSVC)
            target_compile_options(edi_core_tests PRIVATE /W4 /EHsc /utf-8)
        endif()
        set_target_properties(edi_core_tests PROPERTIES OUTPUT_NAME "edi_core_tests")
    endif()
endif()