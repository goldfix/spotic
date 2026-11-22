cmake_minimum_required(VERSION 3.16)
project(spotic VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(SPOTIC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

# ASan/UBSan are enabled by default for Debug builds on GCC/Clang (MSVC has no
# equivalent sanitizer runtime here), and can always be overridden explicitly.
set(SPOTIC_ENABLE_SANITIZERS_DEFAULT OFF)
if(NOT MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(SPOTIC_ENABLE_SANITIZERS_DEFAULT ON)
endif()
option(SPOTIC_ENABLE_SANITIZERS "Enable ASan/UBSan (GCC/Clang only)" ${SPOTIC_ENABLE_SANITIZERS_DEFAULT})

# ---------------------------------------------------------------------------
# Core library: everything except the CLI entry point, so the unit test runner
# can link the same objects without a duplicate main().
# ---------------------------------------------------------------------------
set(SPOTIC_CORE_SOURCES
    src/platform.c
    src/uri_parser.c
    src/ws_client.c
    src/soloist_proto.c
)

# ---------------------------------------------------------------------------
# cJSON is a git submodule (see .gitmodules); vendoring was removed so there is
# exactly one upstream copy in the tree.
# ---------------------------------------------------------------------------
set(SPOTIC_CJSON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/cJSON)
if(NOT EXISTS ${SPOTIC_CJSON_DIR}/cJSON.c OR NOT EXISTS ${SPOTIC_CJSON_DIR}/cJSON.h)
    message(FATAL_ERROR
        "cJSON submodule not initialised. Run: git submodule update --init --recursive")
endif()

# Vendored third-party code is built as its own target so that first-party
# -Werror settings can stay untouched (no /W4 -> /W0 override warnings).
add_library(spotic_cjson STATIC ${SPOTIC_CJSON_DIR}/cJSON.c)
target_include_directories(spotic_cjson PUBLIC ${SPOTIC_CJSON_DIR})

add_library(spotic_core STATIC ${SPOTIC_CORE_SOURCES})
target_include_directories(spotic_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${SPOTIC_CJSON_DIR}
)
target_link_libraries(spotic_core PUBLIC spotic_cjson)

if(WIN32)
    # Winsock2 for sockets, BCrypt for the CSPRNG used by the WS handshake.
    target_link_libraries(spotic_core PUBLIC ws2_32 bcrypt)
endif()

add_executable(spotic src/main.c)
target_link_libraries(spotic PRIVATE spotic_core)

add_executable(test_c_units tests/test_c_units.c)
target_link_libraries(test_c_units PRIVATE spotic_core)

# ---------------------------------------------------------------------------
# Compiler flags (AGENTS.md section 5). Third-party sources are exempted from
# -Werror only where strictly necessary; first-party code stays warning-free.
# ---------------------------------------------------------------------------
if(MSVC)
    # _CRT_SECURE_NO_WARNINGS: getenv/fopen are used deliberately on small,
    # bounded, non-overlapping buffers (see platform.c / main.c).
    target_compile_definitions(spotic_core PUBLIC _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
    target_compile_definitions(spotic_cjson PRIVATE _CRT_SECURE_NO_WARNINGS)

    foreach(target spotic_core spotic test_c_units)
        target_compile_options(${target} PRIVATE /W4 /sdl /GS /guard:cf)
        if(SPOTIC_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    endforeach()
    target_link_options(spotic PRIVATE /guard:cf)
    target_link_options(test_c_units PRIVATE /guard:cf)

    # Vendored cJSON: warnings disabled, never part of the strict first-party build.
    target_compile_options(spotic_cjson PRIVATE /W0)
else()
    set(SPOTIC_WARNING_FLAGS
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wconversion
        -Wformat=2
        -Wformat-security
        -Wdouble-promotion
        -Wundef
        -Wstrict-prototypes
        -Wmissing-prototypes
    )
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        list(APPEND SPOTIC_WARNING_FLAGS -Wnull-dereference)
    endif()
    if(SPOTIC_WARNINGS_AS_ERRORS)
        list(APPEND SPOTIC_WARNING_FLAGS -Werror)
    endif()
    foreach(target spotic_core spotic test_c_units)
        target_compile_options(${target} PRIVATE ${SPOTIC_WARNING_FLAGS})
    endforeach()

    target_compile_options(spotic_cjson PRIVATE -w)
endif()

if(SPOTIC_ENABLE_SANITIZERS AND NOT MSVC)
    add_compile_options(-O1 -g3 -fno-omit-frame-pointer -fsanitize=address,undefined)
    add_link_options(-fsanitize=address,undefined)
endif()

# Release hardening (AGENTS.md section 5). MSVC hardening is handled above via
# /GS and /guard:cf; CMake already supplies /O2 for Release builds.
if(NOT MSVC AND CMAKE_BUILD_TYPE STREQUAL "Release")
    add_compile_options(-O2 -DNDEBUG -D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE)
    if(APPLE)
        add_link_options(-pie)
    elseif(UNIX)
        add_link_options(-pie -Wl,-z,relro,-z,now)
    endif()
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    add_test(NAME spotic_c_units COMMAND test_c_units)
endif()
