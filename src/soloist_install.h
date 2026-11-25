#ifndef SPOTIC_SOLOIST_INSTALL_H
#define SPOTIC_SOLOIST_INSTALL_H

/**
 * @file soloist_install.h
 * @brief Soloist binary provisioning: detection, 90-day expiry, download, API key.
 *
 * The command functions print their own user-facing messages (stdout for
 * information, stderr for errors) and return a process exit code, so main()
 * only forwards it. Child programs are started through platform.h, never a shell.
 */

#include <stdbool.h>
#include <stddef.h>

/** Capacity of a version string returned by soloist_check_binary(). */
#define SOLOIST_VERSION_CAP 128U

/** Longest accepted API key (the real keys are far shorter). */
#define SOLOIST_API_KEY_MAX 512U

/** State of the installed Soloist executable. */
typedef enum {
    SOLOIST_BIN_OK = 0,
    SOLOIST_BIN_MISSING,
    SOLOIST_BIN_EXPIRED, /**< `--version` exited with code 10 (90-day build limit). */
    SOLOIST_BIN_INVALID  /**< Present but not runnable, or an unexpected exit code. */
} soloist_bin_status_t;

/** Official CDN artifact for the host platform. All strings are static. */
typedef struct {
    const char *url;
    const char *archive_name;
    const char *binary_name;
    bool is_zip;
} soloist_asset_info_t;

/**
 * @brief Resolves the official Soloist CDN artifact for the OS/architecture spotic was built for.
 * @param out_asset Receives static strings (never freed).
 * @return 0 on a supported platform, -1 otherwise (the content of `out_asset` is then zeroed).
 */
int soloist_get_platform_asset(soloist_asset_info_t *out_asset);

/**
 * @brief Builds `<spotic_dir>/soloist` (`soloist.exe` on Windows) with the native separator.
 * @param spotic_dir Base directory.
 * @param out_path Destination buffer.
 * @param out_cap Capacity of `out_path`.
 * @return 0 on success, -1 on invalid arguments or when the path does not fit.
 */
int soloist_get_binary_path(const char *spotic_dir, char *out_path, size_t out_cap);

/**
 * @brief Accepts a download URL override: `https://`, `http://127.0.0.1:` or `http://localhost:`.
 *
 * Whitespace and control characters are rejected as well, since the URL becomes
 * a program argument.
 *
 * @param url Untrusted text.
 * @return 0 when acceptable, -1 otherwise.
 */
int soloist_validate_download_url(const char *url);

/**
 * @brief Checks existence, runnability, version and 90-day expiry of the installed binary.
 *
 * Runs `<spotic_dir>/soloist --version` (3 s timeout, no shell). Exit code 0 is
 * OK, exit code 10 is EXPIRED, anything else (or a spawn failure) INVALID.
 *
 * @param spotic_dir Base directory.
 * @param version_buf Optional buffer receiving the first output line (sanitized) when OK.
 * @param version_cap Capacity of `version_buf`.
 * @return The binary state.
 */
soloist_bin_status_t soloist_check_binary(const char *spotic_dir, char *version_buf,
                                          size_t version_cap);

/**
 * @brief Verifies the binary is usable and prints the matching guidance when it is not.
 *
 * @param spotic_dir Base directory.
 * @param version_buf Optional buffer for the version string (see soloist_check_binary()).
 * @param version_cap Capacity of `version_buf`.
 * @return 0 when usable, 2 when missing, 4 when expired, 3 when invalid.
 */
int soloist_require_binary(const char *spotic_dir, char *version_buf, size_t version_cap);

/**
 * @brief Downloads, extracts and atomically installs Soloist into `<spotic_dir>`.
 *
 * Uses the system `curl` and `tar` through argv (no shell). The staging area
 * `<spotic_dir>/tmp` is purged before and removed after the run.
 *
 * @param spotic_dir Target base directory (created when missing).
 * @param force Re-download even when a valid binary is already installed.
 * @param override_url Optional URL replacing the CDN one (validated); NULL for the official URL.
 * @return 0 on success or when already installed, 1 on unsupported platform or invalid URL,
 *         2 on download/extract/install failure, 4 when the downloaded build is already expired.
 */
int soloist_cmd_download(const char *spotic_dir, bool force, const char *override_url);

/**
 * @brief Guides the user to a Soloist API key and stores it via `soloist setup-api-key`.
 *
 * The key is read without echo and streamed to the child's stdin; it never
 * appears in argv, output or logs and is wiped from memory after use.
 *
 * @param spotic_dir Base directory holding the Soloist binary.
 * @param data_dir Soloist data directory (`--data-dir` of the child, where the key is stored).
 * @param force_stdin Read the line from stdin even on a terminal (no echo handling).
 * @return 0 on success, 1 on empty/invalid key, 2 when the binary is missing,
 *         3 on Soloist setup error, 4 when the binary is expired.
 */
int soloist_cmd_setup_key(const char *spotic_dir, const char *data_dir, bool force_stdin);

#endif /* SPOTIC_SOLOIST_INSTALL_H */
