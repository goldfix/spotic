#ifndef SPOTIC_PLATFORM_TUI_H
#define SPOTIC_PLATFORM_TUI_H

/**
 * @file platform_tui.h
 * @brief Terminal layer of the TUI: raw mode, alternate screen, key decoding, size and output.
 *
 * Windows uses the console API (ReadConsoleInputW, virtual-terminal output); POSIX uses termios
 * and poll(). The byte-level key decoder is a pure function so it is testable without a terminal.
 *
 * Termination: platform_tui_enter() installs the stop handlers of platform_stop_signals_install(),
 * so SIGINT/SIGTERM/SIGHUP (and Ctrl+Break, console close) raise platform_stop_requested() instead
 * of killing the process; the event loop must check it and return to call platform_tui_leave().
 * Ctrl+C typed in the TUI arrives as TUI_KEY_CTRL_C (the terminal is not in signal mode). As a
 * safety net platform_tui_leave() is also registered with atexit().
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Kind of an input event. */
typedef enum {
    TUI_KEY_NONE = 0,
    TUI_KEY_CHAR,   /**< A printable Unicode character, UTF-8 in tui_input_event_t::utf8 (never a space). */
    TUI_KEY_ENTER,
    TUI_KEY_ESC,
    TUI_KEY_TAB,
    TUI_KEY_BACKSPACE,
    TUI_KEY_SPACE,
    TUI_KEY_UP,
    TUI_KEY_DOWN,
    TUI_KEY_LEFT,
    TUI_KEY_RIGHT,
    TUI_KEY_PGUP,
    TUI_KEY_PGDN,
    TUI_KEY_HOME,
    TUI_KEY_END,
    TUI_KEY_DELETE,
    TUI_KEY_F1,
    TUI_KEY_CTRL_C, /**< Ctrl+C: a request for a clean exit (no signal is raised in raw mode). */
    TUI_KEY_RESIZE  /**< The terminal changed size: read it with platform_tui_size(). */
} tui_key_kind_t;

/** One input event. */
typedef struct {
    tui_key_kind_t kind;
    char utf8[8];      /**< NUL-terminated; filled only when kind == TUI_KEY_CHAR. */
    uint8_t utf8_len;  /**< Bytes in `utf8` without the terminator. */
} tui_input_event_t;

/**
 * @brief Strictly decodes one UTF-8 character from `s[0..len)`.
 *
 * Rejects stray continuation bytes, overlong forms, UTF-16 surrogates and code points above
 * U+10FFFF. Does not treat C1 controls specially (callers filter them).
 *
 * @param s Input bytes (may contain NUL: `len` is authoritative).
 * @param len Bytes available.
 * @param cp Receives the code point when the result is positive.
 * @return Bytes consumed (1..4), 0 when `s` is a valid but incomplete prefix (or `len` is 0), -1 when
 *         the first byte cannot start a valid character (drop one byte and go on).
 */
int platform_utf8_decode(const uint8_t *s, size_t len, uint32_t *cp);

/**
 * @brief Encodes a code point as UTF-8.
 * @param cp Code point; surrogates and values above U+10FFFF are refused.
 * @param out Receives up to 4 bytes (no terminator).
 * @return Bytes written (1..4), or 0 when `cp` is not encodable.
 */
size_t platform_utf8_encode(uint32_t cp, char out[4]);

/** @brief True only when both stdin and stdout are interactive terminals (a console on Windows). */
bool platform_tui_is_tty(void);

/**
 * @brief Takes over the terminal for the TUI.
 *
 * Saves the current modes, enables raw input (no echo, no line editing, no signal keys), switches
 * to the alternate screen, hides the cursor, disables auto-wrap, selects UTF-8 output on a
 * Windows console and installs the resize and stop handlers. Does nothing (returns 0) when already
 * entered.
 *
 * @return 0 on success, -1 when not on a terminal or when a mode could not be set (the terminal is
 *         then left as it was).
 */
int platform_tui_enter(void);

/**
 * @brief Restores the terminal: cursor, auto-wrap, main screen, original modes and code page.
 *
 * Idempotent, safe without a prior platform_tui_enter(), and also called at process exit.
 */
void platform_tui_leave(void);

/**
 * @brief Reads the current terminal size.
 * @return 0 on success, -1 on failure (outputs untouched).
 */
int platform_tui_size(unsigned *out_cols, unsigned *out_rows);

/**
 * @brief Waits up to `timeout_ms` for a key or a resize.
 *
 * Returns early with 0 when a termination request arrives (check platform_stop_requested()).
 * Sequences that stay incomplete for about 30 ms (counted from their arrival, so the call may last that
 * much longer than `timeout_ms`) are resolved as a lone Esc or discarded. On Windows a key record
 * with an auto-repeat count is returned as that many events (at most 32).
 * Only valid between platform_tui_enter() and platform_tui_leave().
 *
 * @param timeout_ms Maximum wait.
 * @param out Receives the event when 1 is returned.
 * @return 1 event stored in `*out`, 0 timeout or stop request, -1 end of input, error or TUI not entered.
 */
int platform_tui_poll_event(uint32_t timeout_ms, tui_input_event_t *out);

/**
 * @brief Writes all `len` bytes to the terminal (handles partial writes and EINTR).
 * @return 0 on success, -1 on failure.
 */
int platform_tui_write(const char *data, size_t len);

/**
 * @brief Decodes one key from the start of a VT100/xterm/UTF-8 byte stream.
 *
 * Pure function (no I/O, no state). Recognises arrows (`ESC [ A..D`, `ESC O A..D`), Home/End
 * (`ESC [ H/F`, `ESC [ 1~/4~/7~/8~`), Delete (`ESC [ 3~`), PgUp/PgDn (`ESC [ 5~/6~`), F1
 * (`ESC O P`, `ESC [ 11~`, `ESC [ [ A`), modifier forms such as `ESC [ 1 ; 5 A` (modifiers are ignored),
 * Enter (CR, LF), Tab, Backspace (0x7F, 0x08), Space, Ctrl+C, printable ASCII and well-formed UTF-8.
 * Unknown sequences, other control bytes, malformed or overlong UTF-8, surrogates and C1
 * controls are discarded (never turned into key events).
 *
 * With `esc_timeout_elapsed` false an incomplete prefix (a lone ESC, `ESC [`, half a UTF-8
 * character) yields 0 so the caller can wait for more bytes. With it true the caller has waited
 * and nothing came: a lone ESC becomes TUI_KEY_ESC and any other incomplete prefix is discarded.
 * Hence with it true the result is never 0 for a non-empty buffer.
 *
 * @param buf Input bytes.
 * @param len Number of bytes in `buf`.
 * @param esc_timeout_elapsed Whether the wait for further bytes already expired.
 * @param out Receives the event when 1 is returned.
 * @param consumed Receives the bytes to drop from the buffer (>= 1 when the result is not 0).
 * @return 1 event decoded, 0 more bytes needed, -1 bytes discarded without an event.
 */
int platform_tui_decode_bytes(const uint8_t *buf, size_t len, bool esc_timeout_elapsed,
                              tui_input_event_t *out, size_t *consumed);

#endif /* SPOTIC_PLATFORM_TUI_H */
