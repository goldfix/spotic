cmake_minimum_required(VERSION 3.16)
project(spotic VERSION 0.2.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(SPOTIC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(SPOTIC_STATIC_MSVC_RUNTIME "Link the MSVC C runtime statically (no VC redist / ucrtbased.dll needed)" ON)

# Must be set before any target is created (CMP0091). Static CRT keeps the
# debug binary runnable outside a Visual Studio / MSVC environment, where
# ucrtbased.dll is not on PATH.
if(MSVC AND SPOTIC_STATIC_MSVC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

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
    src/platform_proc.c
    src/endpoint.c
    src/uri_parser.c
    src/ws_client.c
    src/soloist_proto.c
    src/soloist_install.c
    src/soloist_proc.c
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

# Tiny native stand-in for the `soloist` executable used by the integration tests: it runs
# tests/mock_soloist.py (see the file header). Not part of the product.
add_executable(mock_soloist_launcher tests/mock_soloist_launcher.c)

# ---------------------------------------------------------------------------
# Compiler flags (AGENTS.md section 5). Third-party sources are exempted from
# -Werror only where strictly necessary; first-party code stays warning-free.
# ---------------------------------------------------------------------------
if(MSVC)
    # _CRT_SECURE_NO_WARNINGS: getenv/fopen are used deliberately on small,
    # bounded, non-overlapping buffers (see platform.c / main.c).
    target_compile_definitions(spotic_core PUBLIC _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
    target_compile_definitions(spotic_cjson PRIVATE _CRT_SECURE_NO_WARNINGS)

    foreach(target spotic_core spotic test_c_units mock_soloist_launcher)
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
    # -Wnull-dereference is listed for both GCC and Clang in AGENTS.md; probe it
    # so an older Clang that lacks it cannot turn into a hard error under -Werror.
    include(CheckCCompilerFlag)
    check_c_compiler_flag(-Wnull-dereference SPOTIC_HAS_WNULL_DEREFERENCE)
    if(SPOTIC_HAS_WNULL_DEREFERENCE)
        list(APPEND SPOTIC_WARNING_FLAGS -Wnull-dereference)
    endif()
    if(SPOTIC_WARNINGS_AS_ERRORS)
        list(APPEND SPOTIC_WARNING_FLAGS -Werror)
    endif()
    foreach(target spotic_core spotic test_c_units mock_soloist_launcher)
        target_compile_options(${target} PRIVATE ${SPOTIC_WARNING_FLAGS})
    endforeach()

    target_compile_options(spotic_cjson PRIVATE -w)
endif()

# Sanitizers and release hardening (AGENTS.md section 5) are attached per target:
# add_compile_options() would silently skip every target created above it.
# MSVC hardening (/GS, /guard:cf) is already handled in the block above.
if(NOT MSVC)
    foreach(target spotic_cjson spotic_core spotic test_c_units mock_soloist_launcher)
        if(SPOTIC_ENABLE_SANITIZERS)
            target_compile_options(${target} PRIVATE -O1 -g3 -fno-omit-frame-pointer
                                   -fsanitize=address,undefined)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()

        # -U first: some distributions predefine _FORTIFY_SOURCE and a plain -D
        # would trigger a redefinition warning (fatal under -Werror).
        target_compile_options(${target} PRIVATE
            $<$<CONFIG:Release>:-O2>
            $<$<CONFIG:Release>:-DNDEBUG>
            $<$<CONFIG:Release>:-U_FORTIFY_SOURCE>
            $<$<CONFIG:Release>:-D_FORTIFY_SOURCE=2>
            $<$<CONFIG:Release>:-fstack-protector-strong>
            $<$<CONFIG:Release>:-fPIE>)
        if(APPLE)
            target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-pie>)
        elseif(UNIX)
            target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-pie>
                                $<$<CONFIG:Release>:-Wl,-z,relro,-z,now>)
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
add_test(NAME spotic_c_units COMMAND test_c_units)
# Scratch files used by the filesystem unit tests stay inside the build tree.
set_tests_properties(spotic_c_units PROPERTIES
    ENVIRONMENT "SPOTIC_TEST_TMPDIR=${CMAKE_BINARY_DIR}/unit-fs")
