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
    src/platform_thread.c
    src/platform_tui.c
    src/tui_screen.c
    src/tui_soloist.c
    src/tui_web.c
    src/tui_views.c
    src/tui_panels.c
    src/tui_modal.c
    src/tui_search.c
    src/tui_search_panel.c
    src/tui_quick.c
    src/tui_render.c
    src/tui_app.c
    src/tui_preflight.c
    src/crypto_util.c
    src/http_client.c
    src/spotify_common.c
    src/spotify_auth.c
    src/spotify_api.c
    src/spotify_browse.c
    src/library_store.c
    src/local_index.c
    src/web_cache.c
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
set(SPOTIC_CJSON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/source_app/cJSON)
if(NOT EXISTS ${SPOTIC_CJSON_DIR}/cJSON.c OR NOT EXISTS ${SPOTIC_CJSON_DIR}/cJSON.h)
    message(FATAL_ERROR
        "cJSON submodule not initialised. Run: git submodule update --init --recursive")
endif()

# Vendored third-party code is built as its own target so that first-party
# -Werror settings can stay untouched (no /W4 -> /W0 override warnings).
add_library(spotic_cjson STATIC ${SPOTIC_CJSON_DIR}/cJSON.c)
target_include_directories(spotic_cjson PUBLIC ${SPOTIC_CJSON_DIR})

# ---------------------------------------------------------------------------
# libcurl (HTTPS for the Spotify Web API). Windows builds the git submodule source_app/curl/ as a
# minimal static library on top of Schannel, so spotic.exe stays a single file with no DLLs.
# Linux/macOS use the system libcurl by default; -DSPOTIC_USE_SYSTEM_CURL=OFF builds the
# submodule everywhere. The submodule is never patched: every setting below is a documented
# curl CMake option.
# ---------------------------------------------------------------------------
if(WIN32)
    set(SPOTIC_USE_SYSTEM_CURL_DEFAULT OFF)
else()
    set(SPOTIC_USE_SYSTEM_CURL_DEFAULT ON)
endif()
option(SPOTIC_USE_SYSTEM_CURL "Use the system libcurl instead of the source_app/curl/ submodule" ${SPOTIC_USE_SYSTEM_CURL_DEFAULT})

if(SPOTIC_USE_SYSTEM_CURL)
    find_package(CURL REQUIRED)
    set(SPOTIC_CURL_INCLUDE_DIRS "")
else()
    set(SPOTIC_CURL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/source_app/curl)
    if(NOT EXISTS ${SPOTIC_CURL_DIR}/CMakeLists.txt)
        message(FATAL_ERROR
            "curl submodule not initialised. Run: git submodule update --init --recursive "
            "(or configure with -DSPOTIC_USE_SYSTEM_CURL=ON)")
    endif()
    if(CMAKE_VERSION VERSION_LESS 3.18)
        message(FATAL_ERROR
            "Building the source_app/curl/ submodule needs CMake >= 3.18 (found ${CMAKE_VERSION}); "
            "'uv sync' installs a recent one in .venv")
    endif()
    set(BUILD_CURL_EXE OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
    set(BUILD_MISC_DOCS OFF CACHE BOOL "" FORCE)
    set(ENABLE_CURL_MANUAL OFF CACHE BOOL "" FORCE)
    set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    set(CURL_ENABLE_SSL ON CACHE BOOL "" FORCE)
    if(WIN32)
        set(CURL_USE_SCHANNEL ON CACHE BOOL "" FORCE)
    endif()
    # Only HTTP(S) is needed. The old HTTP_ONLY switch no longer exists: switch the other
    # protocols and optional libraries off one by one.
    foreach(opt CURL_DISABLE_DICT CURL_DISABLE_FILE CURL_DISABLE_FTP CURL_DISABLE_GOPHER
                CURL_DISABLE_IMAP CURL_DISABLE_LDAP CURL_DISABLE_LDAPS CURL_DISABLE_MQTT
                CURL_DISABLE_POP3 CURL_DISABLE_RTSP CURL_DISABLE_SMTP CURL_DISABLE_TELNET
                CURL_DISABLE_TFTP CURL_DISABLE_WEBSOCKETS)
        set(${opt} ON CACHE BOOL "" FORCE)
    endforeach()
    foreach(opt CURL_USE_LIBPSL CURL_USE_LIBIDN2 CURL_USE_LIBSSH2 CURL_BROTLI CURL_ZSTD
                CURL_ZLIB USE_NGHTTP2)
        set(${opt} OFF CACHE BOOL "" FORCE)
    endforeach()
    add_subdirectory(${SPOTIC_CURL_DIR} EXCLUDE_FROM_ALL)
endif()

add_library(spotic_core STATIC ${SPOTIC_CORE_SOURCES})
target_include_directories(spotic_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${SPOTIC_CJSON_DIR}
)
target_link_libraries(spotic_core PUBLIC spotic_cjson CURL::libcurl)
# User-Agent of the Web API client; the version has a single source of truth (project()).
target_compile_definitions(spotic_core PRIVATE SPOTIC_BUILD_VERSION="${PROJECT_VERSION}")

if(WIN32)
    # Winsock2 for sockets, BCrypt for the CSPRNG used by the WS handshake.
    target_link_libraries(spotic_core PUBLIC ws2_32 bcrypt shell32)
else()
    # platform_thread.c uses pthreads (an empty target on macOS, -pthread on Linux/Termux).
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
    target_link_libraries(spotic_core PUBLIC Threads::Threads)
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
