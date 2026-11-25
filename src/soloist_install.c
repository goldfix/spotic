/** @file soloist_install.c
 *  @brief Soloist binary provisioning (see soloist_install.h).
 */

#include "soloist_install.h"

#include "exit_codes.h"
#include "platform.h"

#include <stdio.h>
#include <string.h>

#define SOLOIST_CDN "https://soloist-builds.spotifycdn.com/"

#define SOLOIST_VERSION_TIMEOUT_MS 3000U
#define SOLOIST_DOWNLOAD_TIMEOUT_MS 130000U /* curl --max-time 120 plus slack */
#define SOLOIST_EXTRACT_TIMEOUT_MS 60000U
#define SOLOIST_KEY_SETUP_TIMEOUT_MS 5000U
#define SOLOIST_EXIT_BUILD_EXPIRED 10

/* ----------------------------------------------------------- platform asset */

#if defined(__linux__) && defined(__aarch64__)
#define SOLOIST_ASSET_FILE "soloist_release_arm64.tar.gz"
#define SOLOIST_ASSET_BINARY "soloist"
#define SOLOIST_ASSET_ZIP false
#elif defined(__linux__) && defined(__arm__)
#define SOLOIST_ASSET_FILE "soloist_release_arm32.tar.gz"
#define SOLOIST_ASSET_BINARY "soloist"
#define SOLOIST_ASSET_ZIP false
#elif defined(__linux__) && defined(__x86_64__)
#define SOLOIST_ASSET_FILE "soloist_release_x86_64.tar.gz"
#define SOLOIST_ASSET_BINARY "soloist"
#define SOLOIST_ASSET_ZIP false
#elif defined(__APPLE__) && defined(__aarch64__)
#define SOLOIST_ASSET_FILE "soloist_release_osx_arm64.tar.gz"
#define SOLOIST_ASSET_BINARY "soloist"
#define SOLOIST_ASSET_ZIP false
#elif defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
#define SOLOIST_ASSET_FILE "soloist_release_windows_x86_64.zip"
#define SOLOIST_ASSET_BINARY "soloist.exe"
#define SOLOIST_ASSET_ZIP true
#endif

int soloist_get_platform_asset(soloist_asset_info_t *out_asset)
{
    if (out_asset == NULL) {
        return -1;
    }
    memset(out_asset, 0, sizeof(*out_asset));
#if defined(SOLOIST_ASSET_FILE)
    out_asset->url = SOLOIST_CDN SOLOIST_ASSET_FILE;
    out_asset->archive_name = SOLOIST_ASSET_FILE;
    out_asset->binary_name = SOLOIST_ASSET_BINARY;
    out_asset->is_zip = SOLOIST_ASSET_ZIP;
    return 0;
#else
    return -1; /* Windows ARM, FreeBSD, ...: Spotify ships no build */
#endif
}

/* ------------------------------------------------------------------ helpers */

/** Replaces control characters (newline excepted) by '?' so tool output cannot drive the terminal. */
static void soloist_sanitize(char *text)
{
    size_t i;

    for (i = 0U; text[i] != '\0'; ++i) {
        const unsigned char c = (unsigned char)text[i];

        if ((c < 0x20U && c != '\n') || c == 0x7FU) {
            text[i] = '?';
        }
    }
}

/** Truncates `text` at the first line break and trims trailing blanks. */
static void soloist_first_line(char *text)
{
    size_t len;

    text[strcspn(text, "\r\n")] = '\0';
    len = strlen(text);
    while (len > 0U && (text[len - 1U] == ' ' || text[len - 1U] == '\t')) {
        text[--len] = '\0';
    }
}

int soloist_get_binary_path(const char *spotic_dir, char *out_path, size_t out_cap)
{
    soloist_asset_info_t asset;

    if (spotic_dir == NULL || out_path == NULL) {
        return -1;
    }
    /* The name is fixed per platform; on unsupported hosts fall back to the POSIX name. */
    if (soloist_get_platform_asset(&asset) == 0) {
        return platform_path_join(out_path, out_cap, spotic_dir, asset.binary_name);
    }
#if defined(_WIN32)
    return platform_path_join(out_path, out_cap, spotic_dir, "soloist.exe");
#else
    return platform_path_join(out_path, out_cap, spotic_dir, "soloist");
#endif
}

int soloist_validate_download_url(const char *url)
{
    static const char *const allowed_prefixes[] = {"https://", "http://127.0.0.1:",
                                                   "http://localhost:"};
    size_t i;
    bool prefix_ok = false;

    if (url == NULL || url[0] == '\0') {
        return -1;
    }
    for (i = 0U; i < sizeof(allowed_prefixes) / sizeof(allowed_prefixes[0]); ++i) {
        if (strncmp(url, allowed_prefixes[i], strlen(allowed_prefixes[i])) == 0) {
            prefix_ok = true;
        }
    }
    if (!prefix_ok || strlen(url) > 2048U) {
        return -1;
    }
    for (i = 0U; url[i] != '\0'; ++i) {
        const unsigned char c = (unsigned char)url[i];

        if (c <= 0x20U || c == 0x7FU || c == '"' || c == '\\') {
            return -1;
        }
    }
    return 0;
}

soloist_bin_status_t soloist_check_binary(const char *spotic_dir, char *version_buf,
                                          size_t version_cap)
{
    char path[SPOTIC_PATH_CAP];
    char output[256];
    const char *argv[3];
    int exit_code = 0;

    if (version_buf != NULL && version_cap > 0U) {
        version_buf[0] = '\0';
    }
    if (soloist_get_binary_path(spotic_dir, path, sizeof(path)) != 0 ||
        !platform_file_exists(path)) {
        return SOLOIST_BIN_MISSING;
    }
    argv[0] = path;
    argv[1] = "--version";
    argv[2] = NULL;
    if (platform_exec_sync(argv, NULL, SOLOIST_VERSION_TIMEOUT_MS, &exit_code, output,
                           sizeof(output)) != 0) {
        return SOLOIST_BIN_INVALID;
    }
    if (exit_code == SOLOIST_EXIT_BUILD_EXPIRED) {
        return SOLOIST_BIN_EXPIRED;
    }
    if (exit_code != 0) {
        return SOLOIST_BIN_INVALID;
    }
    if (version_buf != NULL && version_cap > 0U) {
        soloist_first_line(output);
        soloist_sanitize(output);
        (void)snprintf(version_buf, version_cap, "%s", (output[0] != '\0') ? output : "unknown");
    }
    return SOLOIST_BIN_OK;
}

int soloist_require_binary(const char *spotic_dir, char *version_buf, size_t version_cap)
{
    switch (soloist_check_binary(spotic_dir, version_buf, version_cap)) {
    case SOLOIST_BIN_OK:
        return SPOTIC_EXIT_OK;
    case SOLOIST_BIN_MISSING:
        fprintf(stderr,
                "spotic: Soloist binary not found in %s. Run 'spotic soloist-download' first.\n",
                spotic_dir);
        return SPOTIC_EXIT_NETWORK;
    case SOLOIST_BIN_EXPIRED:
        fputs("spotic: Soloist binary has expired (90-day build limit reached). "
              "Run 'spotic soloist-download' to update.\n",
              stderr);
        return SPOTIC_EXIT_EXPIRED;
    case SOLOIST_BIN_INVALID:
    default:
        fputs("spotic: the installed Soloist binary cannot be executed. "
              "Run 'spotic soloist-download --force' to reinstall it.\n",
              stderr);
        return SPOTIC_EXIT_PROTOCOL;
    }
}

/* ----------------------------------------------------------------- download */

typedef struct {
    char subdir[SPOTIC_PATH_CAP];
    bool found;
} soloist_subdir_search_t;

/* Remembers the first sub-directory of the extract folder containing the binary. */
static int soloist_visit_extract_entry(const char *name, platform_entry_kind_t kind, void *ctx)
{
    soloist_subdir_search_t *search = (soloist_subdir_search_t *)ctx;

    if (kind == PLATFORM_ENTRY_DIR && !search->found && strlen(name) < sizeof(search->subdir)) {
        memcpy(search->subdir, name, strlen(name) + 1U);
        search->found = true;
    }
    return 0;
}

/**
 * Looks for `<extract>/<name>`, then one directory level deeper (some releases
 * wrap the binary in a folder). Only the hard-coded file name is ever used.
 */
static bool soloist_find_extracted(const char *extract_dir, const char *name, char *out,
                                   size_t cap)
{
    soloist_subdir_search_t search;
    char candidate[SPOTIC_PATH_CAP];
    char subdir_path[SPOTIC_PATH_CAP];

    if (platform_path_join(candidate, sizeof(candidate), extract_dir, name) == 0 &&
        platform_file_exists(candidate)) {
        return platform_path_join(out, cap, extract_dir, name) == 0;
    }
    memset(&search, 0, sizeof(search));
    if (platform_list_dir(extract_dir, soloist_visit_extract_entry, &search) != 0) {
        return false;
    }
    /* Only the first sub-directory is inspected: archives hold a single folder. */
    if (!search.found || platform_path_join(subdir_path, sizeof(subdir_path), extract_dir,
                                            search.subdir) != 0 ||
        platform_path_join(candidate, sizeof(candidate), subdir_path, name) != 0 ||
        !platform_file_exists(candidate)) {
        return false;
    }
    return platform_path_join(out, cap, subdir_path, name) == 0;
}

/** Prints the tail of a tool's output (sanitized) to help diagnosing failures. */
static void soloist_print_tool_output(const char *tool, const char *output)
{
    char text[256];

    (void)snprintf(text, sizeof(text), "%s", output);
    soloist_sanitize(text);
    if (text[0] != '\0') {
        fprintf(stderr, "spotic: %s: %s\n", tool, text);
    }
}

int soloist_cmd_download(const char *spotic_dir, bool force, const char *override_url)
{
    soloist_asset_info_t asset;
    char version[SOLOIST_VERSION_CAP];
    char tmp_dir[SPOTIC_PATH_CAP];
    char extract_dir[SPOTIC_PATH_CAP];
    char archive_path[SPOTIC_PATH_CAP];
    char found_path[SPOTIC_PATH_CAP];
    char target_path[SPOTIC_PATH_CAP];
    char curl_path[SPOTIC_PATH_CAP];
    char tar_path[SPOTIC_PATH_CAP];
    char output[512];
    const char *url = NULL;
    const char *proto = "=https";
    const char *curl_argv[16];
    const char *tar_argv[8];
    soloist_bin_status_t status;
    int exit_code = 0;
    int result = SPOTIC_EXIT_NETWORK;

    if (spotic_dir == NULL || spotic_dir[0] == '\0') {
        return SPOTIC_EXIT_USAGE;
    }
    if (soloist_get_platform_asset(&asset) != 0) {
        fputs("spotic: unsupported platform: no official Soloist build for this OS/architecture\n",
              stderr);
        return SPOTIC_EXIT_USAGE;
    }
    url = asset.url;
    if (override_url != NULL) {
        if (soloist_validate_download_url(override_url) != 0) {
            fputs("spotic: invalid SPOTIC_SOLOIST_DOWNLOAD_URL "
                  "(expected https://, http://127.0.0.1: or http://localhost:)\n",
                  stderr);
            return SPOTIC_EXIT_USAGE;
        }
        url = override_url;
        if (strncmp(url, "https://", 8U) != 0) {
            proto = "=http"; /* loopback test server */
        }
    }

    status = soloist_check_binary(spotic_dir, version, sizeof(version));
    if (status == SOLOIST_BIN_OK && !force) {
        printf("Soloist is already installed (%s) and valid. Use --force to re-download.\n",
               version);
        return SPOTIC_EXIT_OK;
    }

    if (platform_path_join(tmp_dir, sizeof(tmp_dir), spotic_dir, "tmp") != 0 ||
        platform_path_join(extract_dir, sizeof(extract_dir), tmp_dir, "extract") != 0 ||
        platform_path_join(archive_path, sizeof(archive_path), tmp_dir, asset.archive_name) != 0 ||
        soloist_get_binary_path(spotic_dir, target_path, sizeof(target_path)) != 0 ||
        platform_system_tool_path("curl", curl_path, sizeof(curl_path)) != 0 ||
        platform_system_tool_path("tar", tar_path, sizeof(tar_path)) != 0) {
        fputs("spotic: the spotic directory path is too long\n", stderr);
        return SPOTIC_EXIT_USAGE;
    }

    /* A previous interrupted run may have left files behind. */
    if (platform_remove_dir_recursive(tmp_dir) != 0 || platform_ensure_dir(extract_dir) != 0) {
        fprintf(stderr, "spotic: cannot prepare the staging directory %s\n", tmp_dir);
        goto cleanup;
    }

    printf("Downloading %s ...\n", url);
    (void)fflush(stdout);
    curl_argv[0] = curl_path;
    curl_argv[1] = "-fsSL";
    curl_argv[2] = "--connect-timeout";
    curl_argv[3] = "15";
    curl_argv[4] = "--max-time";
    curl_argv[5] = "120";
    curl_argv[6] = "--proto"; /* never follow a redirect into another scheme */
    curl_argv[7] = proto;
    curl_argv[8] = "-o";
    curl_argv[9] = archive_path;
    curl_argv[10] = url;
    curl_argv[11] = NULL;
    if (platform_exec_sync(curl_argv, NULL, SOLOIST_DOWNLOAD_TIMEOUT_MS, &exit_code, output,
                           sizeof(output)) != 0) {
        fputs("spotic: cannot run curl (is it installed?) or the download timed out\n", stderr);
        goto cleanup;
    }
    if (exit_code != 0) {
        fprintf(stderr, "spotic: download failed (curl exit code %d)\n", exit_code);
        soloist_print_tool_output("curl", output);
        goto cleanup;
    }

    tar_argv[0] = tar_path;
    tar_argv[1] = asset.is_zip ? "-xf" : "-xzf";
    tar_argv[2] = archive_path;
    tar_argv[3] = "-C";
    tar_argv[4] = extract_dir;
    tar_argv[5] = NULL;
    if (platform_exec_sync(tar_argv, NULL, SOLOIST_EXTRACT_TIMEOUT_MS, &exit_code, output,
                           sizeof(output)) != 0 ||
        exit_code != 0) {
        fputs("spotic: cannot extract the downloaded archive\n", stderr);
        soloist_print_tool_output("tar", output);
        goto cleanup;
    }

    if (!soloist_find_extracted(extract_dir, asset.binary_name, found_path, sizeof(found_path))) {
        fprintf(stderr, "spotic: %s not found in the downloaded archive\n", asset.binary_name);
        goto cleanup;
    }
    if (platform_ensure_dir(spotic_dir) != 0 ||
        platform_install_executable(found_path, target_path) != 0) {
        fprintf(stderr,
                "spotic: cannot install %s (is the Soloist daemon running? "
                "Run 'spotic soloist-stop' first)\n",
                target_path);
        goto cleanup;
    }

    status = soloist_check_binary(spotic_dir, version, sizeof(version));
    if (status == SOLOIST_BIN_OK) {
        printf("Soloist installed: %s\n", version);
        result = SPOTIC_EXIT_OK;
    } else if (status == SOLOIST_BIN_EXPIRED) {
        fputs("spotic: the downloaded Soloist build is already expired (90-day limit)\n", stderr);
        result = SPOTIC_EXIT_EXPIRED;
    } else {
        fputs("spotic: the downloaded Soloist binary does not run\n", stderr);
    }

cleanup:
    if (platform_remove_dir_recursive(tmp_dir) != 0) {
        fprintf(stderr, "spotic: warning: cannot remove %s\n", tmp_dir);
    }
    return result;
}

/* ------------------------------------------------------------------ API key */

static bool soloist_key_is_valid(const char *key)
{
    size_t i;
    const size_t len = strlen(key);

    if (len == 0U || len > SOLOIST_API_KEY_MAX) {
        return false;
    }
    for (i = 0U; i < len; ++i) {
        const unsigned char c = (unsigned char)key[i];

        if (c <= 0x20U || c >= 0x7FU) { /* no whitespace, control or non-ASCII bytes */
            return false;
        }
    }
    return true;
}

int soloist_cmd_setup_key(const char *spotic_dir, const char *data_dir, bool force_stdin)
{
    char key[SOLOIST_API_KEY_MAX + 2U];
    char payload[SOLOIST_API_KEY_MAX + 4U];
    char binary[SPOTIC_PATH_CAP];
    char output[512];
    const char *argv[5];
    int exit_code = 0;
    int exec_rc;
    int result;

    if (spotic_dir == NULL || data_dir == NULL) {
        return SPOTIC_EXIT_USAGE;
    }
    result = soloist_require_binary(spotic_dir, NULL, 0U);
    if (result != 0) {
        return result;
    }
    if (soloist_get_binary_path(spotic_dir, binary, sizeof(binary)) != 0) {
        return SPOTIC_EXIT_USAGE;
    }

    fputs("=== Spotify Soloist API Key Setup ===\n"
          "1. Open https://developer.spotify.com/dashboard/soloist in your browser.\n"
          "2. Log in with your Spotify Premium account and generate a Soloist API key.\n"
          "3. Paste the API key below (input is hidden) and press Enter:\n",
          stdout);
    (void)fflush(stdout);

    key[0] = '\0';
    payload[0] = '\0';
    if (platform_read_secret_line(key, sizeof(key), force_stdin) != 0 || !soloist_key_is_valid(key)) {
        fputs("spotic: no valid API key received (empty, too long, or containing "
              "whitespace/control characters)\n",
              stderr);
        platform_secure_zero(key, sizeof(key));
        return SPOTIC_EXIT_USAGE;
    }
    if (platform_ensure_dir(data_dir) != 0) {
        fprintf(stderr, "spotic: cannot create %s\n", data_dir);
        platform_secure_zero(key, sizeof(key));
        return SPOTIC_EXIT_NETWORK;
    }

    /* The key travels over stdin only: argv is readable by other local users. */
    (void)snprintf(payload, sizeof(payload), "%s\n", key);
    argv[0] = binary;
    argv[1] = "setup-api-key";
    argv[2] = "--data-dir";
    argv[3] = data_dir;
    argv[4] = NULL;
    output[0] = '\0';
    exec_rc = platform_exec_sync(argv, payload, SOLOIST_KEY_SETUP_TIMEOUT_MS, &exit_code, output,
                                 sizeof(output));
    platform_secure_zero(payload, sizeof(payload));

    if (exec_rc != 0) {
        fputs("spotic: 'soloist setup-api-key' did not complete\n", stderr);
        result = SPOTIC_EXIT_PROTOCOL;
    } else if (exit_code != 0) {
        fprintf(stderr, "spotic: 'soloist setup-api-key' failed (exit code %d)\n", exit_code);
        /* Defensive: never forward output that echoes the secret. */
        if (strstr(output, key) == NULL) {
            soloist_print_tool_output("soloist", output);
        }
        result = SPOTIC_EXIT_PROTOCOL;
    } else {
        fputs("Soloist API key configured successfully.\n", stdout);
        result = SPOTIC_EXIT_OK;
    }
    platform_secure_zero(key, sizeof(key));
    platform_secure_zero(output, sizeof(output));
    return result;
}
