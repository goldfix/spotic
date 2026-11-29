/** @file platform_tui.c
 *  @brief Console (Windows) / termios (POSIX) implementation of the terminal layer.
 */

#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "platform_tui.h"

#include "platform.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* Sequences that stay incomplete this long are a lone Esc (or noise), not a key in flight. */
#define TUI_ESC_TIMEOUT_MS 30U

/* Longest CSI sequence worth parsing; anything longer is garbage. */
#define TUI_CSI_MAX_LEN 32U

/* Alternate screen + hidden cursor + no auto-wrap, and their undo. */
#define TUI_ENTER_SEQ "\x1b[?1049h\x1b[?25l\x1b[?7l"
#define TUI_LEAVE_SEQ "\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l"

/* ---- UTF-8 ---------------------------------------------------------------- */

int platform_utf8_decode(const uint8_t *s, size_t len, uint32_t *cp)
{
    size_t need;
    uint32_t value;
    size_t i;

    if (s == NULL || cp == NULL || len == 0U) {
        return 0;
    }
    if (s[0] < 0x80U) {
        *cp = s[0];
        return 1;
    }
    if (s[0] >= 0xC2U && s[0] <= 0xDFU) {
        need = 2U;
        value = (uint32_t)(s[0] & 0x1FU);
    } else if (s[0] >= 0xE0U && s[0] <= 0xEFU) {
        need = 3U;
        value = (uint32_t)(s[0] & 0x0FU);
    } else if (s[0] >= 0xF0U && s[0] <= 0xF4U) {
        need = 4U;
        value = (uint32_t)(s[0] & 0x07U);
    } else {
        return -1;
    }
    for (i = 1U; i < need; ++i) {
        if (i >= len) {
            /* A prefix is only "incomplete" while every byte so far could still lead to a valid character. */
            return 0;
        }
        if ((s[i] & 0xC0U) != 0x80U) {
            return -1;
        }
        value = (value << 6) | (uint32_t)(s[i] & 0x3FU);
        if (i == 1U) {
            /* Second byte limits: no overlong E0/F0, no surrogates (ED A0..), nothing above U+10FFFF. */
            if ((s[0] == 0xE0U && s[1] < 0xA0U) || (s[0] == 0xEDU && s[1] > 0x9FU) ||
                (s[0] == 0xF0U && s[1] < 0x90U) || (s[0] == 0xF4U && s[1] > 0x8FU)) {
                return -1;
            }
        }
    }
    *cp = value;
    return (int)need;
}

size_t platform_utf8_encode(uint32_t cp, char out[4])
{
    if (cp < 0x80U) {
        out[0] = (char)cp;
        return 1U;
    }
    if (cp < 0x800U) {
        out[0] = (char)(0xC0U | (cp >> 6));
        out[1] = (char)(0x80U | (cp & 0x3FU));
        return 2U;
    }
    if (cp >= 0xD800U && cp <= 0xDFFFU) {
        return 0U;
    }
    if (cp < 0x10000U) {
        out[0] = (char)(0xE0U | (cp >> 12));
        out[1] = (char)(0x80U | ((cp >> 6) & 0x3FU));
        out[2] = (char)(0x80U | (cp & 0x3FU));
        return 3U;
    }
    if (cp <= 0x10FFFFU) {
        out[0] = (char)(0xF0U | (cp >> 18));
        out[1] = (char)(0x80U | ((cp >> 12) & 0x3FU));
        out[2] = (char)(0x80U | ((cp >> 6) & 0x3FU));
        out[3] = (char)(0x80U | (cp & 0x3FU));
        return 4U;
    }
    return 0U;
}

/* ---- key decoding (pure) ---------------------------------------------------- */

static int tui_emit_key(tui_input_event_t *out, tui_key_kind_t kind, size_t used, size_t *consumed)
{
    memset(out, 0, sizeof(*out));
    out->kind = kind;
    *consumed = used;
    return 1;
}

static int tui_discard(size_t used, size_t *consumed)
{
    *consumed = used;
    return -1;
}

/* An incomplete prefix: wait for more bytes, or give up once the wait has expired. */
static int tui_incomplete(const uint8_t *buf, bool timed_out, tui_input_event_t *out, size_t *consumed)
{
    if (!timed_out) {
        return 0;
    }
    if (buf[0] == 0x1BU) {
        return tui_emit_key(out, TUI_KEY_ESC, 1U, consumed); /* the rest, if any, is read next */
    }
    return tui_discard(1U, consumed);
}

/* buf[0] == ESC, buf[1] == '[' */
static int tui_decode_csi(const uint8_t *buf, size_t len, bool timed_out, tui_input_event_t *out,
                          size_t *consumed)
{
    unsigned params[4] = {0U, 0U, 0U, 0U};
    size_t nparams = 0U;
    size_t i;

    /* Linux console: ESC [ [ A is F1. */
    if (len > 2U && buf[2] == (uint8_t)'[') {
        if (len < 4U) {
            return tui_incomplete(buf, timed_out, out, consumed);
        }
        if (buf[3] == (uint8_t)'A') {
            return tui_emit_key(out, TUI_KEY_F1, 4U, consumed);
        }
        return tui_discard(4U, consumed);
    }

    for (i = 2U; i < len; ++i) {
        const uint8_t c = buf[i];

        if (i >= TUI_CSI_MAX_LEN) {
            return tui_discard(i, consumed);
        }
        if (c >= (uint8_t)'0' && c <= (uint8_t)'9') {
            if (nparams == 0U) {
                nparams = 1U;
            }
            if (params[nparams - 1U] < 10000U) {
                params[nparams - 1U] = params[nparams - 1U] * 10U + (unsigned)(c - (uint8_t)'0');
            }
        } else if (c == (uint8_t)';') {
            if (nparams == 0U) {
                nparams = 1U;
            }
            if (nparams < 4U) {
                ++nparams;
            }
        } else if (c >= 0x20U && c <= 0x3FU) {
            continue; /* other parameter or intermediate bytes: skipped */
        } else if (c >= 0x40U && c <= 0x7EU) {
            const size_t used = i + 1U;

            switch (c) {
            case 'A':
                return tui_emit_key(out, TUI_KEY_UP, used, consumed);
            case 'B':
                return tui_emit_key(out, TUI_KEY_DOWN, used, consumed);
            case 'C':
                return tui_emit_key(out, TUI_KEY_RIGHT, used, consumed);
            case 'D':
                return tui_emit_key(out, TUI_KEY_LEFT, used, consumed);
            case 'H':
                return tui_emit_key(out, TUI_KEY_HOME, used, consumed);
            case 'F':
                return tui_emit_key(out, TUI_KEY_END, used, consumed);
            case 'P':
                return tui_emit_key(out, TUI_KEY_F1, used, consumed);
            case '~':
                switch (params[0]) {
                case 1U:
                case 7U:
                    return tui_emit_key(out, TUI_KEY_HOME, used, consumed);
                case 3U:
                    return tui_emit_key(out, TUI_KEY_DELETE, used, consumed);
                case 4U:
                case 8U:
                    return tui_emit_key(out, TUI_KEY_END, used, consumed);
                case 5U:
                    return tui_emit_key(out, TUI_KEY_PGUP, used, consumed);
                case 6U:
                    return tui_emit_key(out, TUI_KEY_PGDN, used, consumed);
                case 11U:
                    return tui_emit_key(out, TUI_KEY_F1, used, consumed);
                default:
                    return tui_discard(used, consumed);
                }
            default:
                return tui_discard(used, consumed);
            }
        } else {
            return tui_discard(i, consumed); /* a control byte or ESC inside a sequence: it starts something new */
        }
    }
    return tui_incomplete(buf, timed_out, out, consumed);
}

int platform_tui_decode_bytes(const uint8_t *buf, size_t len, bool esc_timeout_elapsed,
                              tui_input_event_t *out, size_t *consumed)
{
    const uint8_t b0 = (buf != NULL && len > 0U) ? buf[0] : 0U;

    if (out == NULL || consumed == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    *consumed = 0U;
    if (buf == NULL || len == 0U) {
        return 0;
    }

    if (b0 == 0x1BU) {
        if (len == 1U) {
            return tui_incomplete(buf, esc_timeout_elapsed, out, consumed);
        }
        if (buf[1] == (uint8_t)'[') {
            return tui_decode_csi(buf, len, esc_timeout_elapsed, out, consumed);
        }
        if (buf[1] == (uint8_t)'O') {
            if (len < 3U) {
                return tui_incomplete(buf, esc_timeout_elapsed, out, consumed);
            }
            switch (buf[2]) {
            case 'A':
                return tui_emit_key(out, TUI_KEY_UP, 3U, consumed);
            case 'B':
                return tui_emit_key(out, TUI_KEY_DOWN, 3U, consumed);
            case 'C':
                return tui_emit_key(out, TUI_KEY_RIGHT, 3U, consumed);
            case 'D':
                return tui_emit_key(out, TUI_KEY_LEFT, 3U, consumed);
            case 'H':
                return tui_emit_key(out, TUI_KEY_HOME, 3U, consumed);
            case 'F':
                return tui_emit_key(out, TUI_KEY_END, 3U, consumed);
            case 'P':
                return tui_emit_key(out, TUI_KEY_F1, 3U, consumed);
            default:
                return tui_discard(3U, consumed);
            }
        }
        return tui_emit_key(out, TUI_KEY_ESC, 1U, consumed); /* Esc followed by an ordinary key (Alt+key) */
    }

    switch (b0) {
    case 0x03U:
        return tui_emit_key(out, TUI_KEY_CTRL_C, 1U, consumed);
    case '\r':
    case '\n':
        return tui_emit_key(out, TUI_KEY_ENTER, 1U, consumed);
    case '\t':
        return tui_emit_key(out, TUI_KEY_TAB, 1U, consumed);
    case 0x7FU:
    case 0x08U:
        return tui_emit_key(out, TUI_KEY_BACKSPACE, 1U, consumed);
    case ' ':
        return tui_emit_key(out, TUI_KEY_SPACE, 1U, consumed);
    default:
        break;
    }
    if (b0 < 0x20U) {
        return tui_discard(1U, consumed);
    }
    {
        uint32_t cp = 0U;
        const int used = platform_utf8_decode(buf, len, &cp);

        if (used == 0) {
            return tui_incomplete(buf, esc_timeout_elapsed, out, consumed);
        }
        if (used < 0 || (cp >= 0x80U && cp <= 0x9FU) || cp == 0x7FU) {
            return tui_discard(1U, consumed);
        }
        memset(out, 0, sizeof(*out));
        out->kind = TUI_KEY_CHAR;
        memcpy(out->utf8, buf, (size_t)used);
        out->utf8_len = (uint8_t)used;
        *consumed = (size_t)used;
        return 1;
    }
}

/* ======================================================================= */
#if defined(_WIN32)
/* ======================================================================= */

#include <windows.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif

static bool g_active = false;
static bool g_atexit_registered = false;
static HANDLE g_in = INVALID_HANDLE_VALUE;
static HANDLE g_out = INVALID_HANDLE_VALUE;
static DWORD g_saved_in_mode = 0;
static DWORD g_saved_out_mode = 0;
static UINT g_saved_out_cp = 0;
static UINT g_saved_in_cp = 0;
static WCHAR g_high_surrogate = 0;
/* A key record can stand for several presses (auto-repeat): the extra ones are replayed from here. */
static tui_input_event_t g_repeat_event;
static WORD g_repeat_left = 0;

bool platform_tui_is_tty(void)
{
    DWORD mode = 0;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);

    return in != INVALID_HANDLE_VALUE && in != NULL && out != INVALID_HANDLE_VALUE && out != NULL &&
           GetConsoleMode(in, &mode) != 0 && GetConsoleMode(out, &mode) != 0;
}

int platform_tui_write(const char *data, size_t len)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);

    if (data == NULL && len != 0U) {
        return -1;
    }
    while (len > 0U) {
        DWORD written = 0;
        const DWORD chunk = (len > 65536U) ? 65536U : (DWORD)len;

        if (!WriteFile(out, data, chunk, &written, NULL) || written == 0U) {
            return -1;
        }
        data += written;
        len -= written;
    }
    return 0;
}

void platform_tui_leave(void)
{
    if (!g_active) {
        return;
    }
    g_active = false;
    (void)platform_tui_write(TUI_LEAVE_SEQ, sizeof(TUI_LEAVE_SEQ) - 1U);
    (void)SetConsoleMode(g_in, g_saved_in_mode);
    (void)SetConsoleMode(g_out, g_saved_out_mode);
    (void)SetConsoleOutputCP(g_saved_out_cp);
    (void)SetConsoleCP(g_saved_in_cp);
}

static void tui_leave_at_exit(void)
{
    platform_tui_leave();
}

int platform_tui_enter(void)
{
    DWORD in_mode;
    DWORD out_mode;

    if (g_active) {
        return 0;
    }
    if (!platform_tui_is_tty()) {
        return -1;
    }
    g_in = GetStdHandle(STD_INPUT_HANDLE);
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetConsoleMode(g_in, &g_saved_in_mode) == 0 || GetConsoleMode(g_out, &g_saved_out_mode) == 0) {
        return -1;
    }
    g_saved_out_cp = GetConsoleOutputCP();
    g_saved_in_cp = GetConsoleCP();

    /* No line input, echo or processed input: Ctrl+C is then an ordinary key event. ENABLE_EXTENDED_FLAGS
     * without QUICK_EDIT stops mouse selection from freezing the output. */
    in_mode = ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS;
    out_mode = g_saved_out_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
               DISABLE_NEWLINE_AUTO_RETURN;
    if (SetConsoleMode(g_out, out_mode) == 0) {
        out_mode = g_saved_out_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
        if (SetConsoleMode(g_out, out_mode) == 0) {
            return -1; /* a console without VT support (very old Windows 10) */
        }
    }
    if (SetConsoleMode(g_in, in_mode) == 0) {
        (void)SetConsoleMode(g_out, g_saved_out_mode);
        return -1;
    }
    (void)SetConsoleOutputCP(CP_UTF8);
    (void)platform_stop_signals_install();
    if (!g_atexit_registered) {
        g_atexit_registered = (atexit(tui_leave_at_exit) == 0);
    }
    g_active = true;
    g_high_surrogate = 0;
    g_repeat_left = 0;
    if (platform_tui_write(TUI_ENTER_SEQ, sizeof(TUI_ENTER_SEQ) - 1U) != 0) {
        platform_tui_leave();
        return -1;
    }
    return 0;
}

int platform_tui_size(unsigned *out_cols, unsigned *out_rows)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    int cols;
    int rows;

    if (out_cols == NULL || out_rows == NULL || !GetConsoleScreenBufferInfo(out, &info)) {
        return -1;
    }
    cols = info.srWindow.Right - info.srWindow.Left + 1;
    rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    if (cols <= 0 || rows <= 0) {
        return -1;
    }
    *out_cols = (unsigned)cols;
    *out_rows = (unsigned)rows;
    return 0;
}

/* Converts one key record into an event. Returns true when `out` is filled. */
static bool tui_key_from_record(const KEY_EVENT_RECORD *key, tui_input_event_t *out)
{
    const WCHAR ch = key->uChar.UnicodeChar;
    uint32_t cp;
    char utf8[4];
    size_t n;

    memset(out, 0, sizeof(*out));
    if (!key->bKeyDown) {
        return false;
    }
    switch (key->wVirtualKeyCode) {
    case VK_UP:
        out->kind = TUI_KEY_UP;
        return true;
    case VK_DOWN:
        out->kind = TUI_KEY_DOWN;
        return true;
    case VK_LEFT:
        out->kind = TUI_KEY_LEFT;
        return true;
    case VK_RIGHT:
        out->kind = TUI_KEY_RIGHT;
        return true;
    case VK_PRIOR:
        out->kind = TUI_KEY_PGUP;
        return true;
    case VK_NEXT:
        out->kind = TUI_KEY_PGDN;
        return true;
    case VK_HOME:
        out->kind = TUI_KEY_HOME;
        return true;
    case VK_END:
        out->kind = TUI_KEY_END;
        return true;
    case VK_DELETE:
        out->kind = TUI_KEY_DELETE;
        return true;
    case VK_F1:
        out->kind = TUI_KEY_F1;
        return true;
    case VK_ESCAPE:
        out->kind = TUI_KEY_ESC;
        return true;
    case VK_TAB:
        out->kind = TUI_KEY_TAB;
        return true;
    case VK_RETURN:
        out->kind = TUI_KEY_ENTER;
        return true;
    case VK_BACK:
        out->kind = TUI_KEY_BACKSPACE;
        return true;
    default:
        break;
    }
    if (ch == 0x03) {
        out->kind = TUI_KEY_CTRL_C;
        return true;
    }
    if (ch == L' ') {
        out->kind = TUI_KEY_SPACE;
        return true;
    }
    if (ch >= 0xD800 && ch <= 0xDBFF) {
        g_high_surrogate = ch; /* the second half arrives in the next record */
        return false;
    }
    if (ch >= 0xDC00 && ch <= 0xDFFF) {
        if (g_high_surrogate == 0) {
            return false;
        }
        cp = 0x10000U + (((uint32_t)g_high_surrogate - 0xD800U) << 10) + ((uint32_t)ch - 0xDC00U);
        g_high_surrogate = 0;
    } else {
        g_high_surrogate = 0;
        cp = (uint32_t)ch;
    }
    if (cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU)) {
        return false; /* modifier keys (no character) and control codes */
    }
    n = platform_utf8_encode(cp, utf8);
    if (n == 0U) {
        return false;
    }
    out->kind = TUI_KEY_CHAR;
    memcpy(out->utf8, utf8, n);
    out->utf8_len = (uint8_t)n;
    return true;
}

int platform_tui_poll_event(uint32_t timeout_ms, tui_input_event_t *out)
{
    const uint64_t deadline = platform_now_ms() + timeout_ms;

    if (out == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (!g_active) {
        return -1; /* the console is not in TUI mode: its handles are not ours to read */
    }
    for (;;) {
        const uint64_t now = platform_now_ms();
        const uint64_t left = (now >= deadline) ? 0U : deadline - now;
        const DWORD wait = (left >= (uint64_t)INFINITE) ? INFINITE - 1U : (DWORD)left;
        INPUT_RECORD record;
        DWORD got = 0;
        DWORD waited;

        if (platform_stop_requested()) {
            return 0;
        }
        if (g_repeat_left > 0U) {
            --g_repeat_left;
            *out = g_repeat_event;
            return 1;
        }
        waited = WaitForSingleObject(g_in, wait);
        if (waited == WAIT_TIMEOUT) {
            return 0;
        }
        if (waited != WAIT_OBJECT_0) {
            return -1;
        }
        if (!ReadConsoleInputW(g_in, &record, 1, &got) || got == 0U) {
            return -1;
        }
        if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            out->kind = TUI_KEY_RESIZE;
            return 1;
        }
        if (record.EventType == KEY_EVENT && tui_key_from_record(&record.Event.KeyEvent, out)) {
            const WORD repeat = record.Event.KeyEvent.wRepeatCount;

            /* A surrogate pair is one character however often it is repeated: replay only plain keys. */
            if (repeat > 1U) {
                g_repeat_event = *out;
                g_repeat_left = (WORD)((repeat > 32U ? 32U : repeat) - 1U);
            }
            return 1;
        }
        /* Mouse, focus, menu records and bare modifier keys: keep waiting for the rest of the time. */
    }
}

/* ======================================================================= */
#else /* POSIX */
/* ======================================================================= */

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static bool g_active = false;
static bool g_atexit_registered = false;
static struct termios g_saved_termios;
static volatile sig_atomic_t g_resized = 0;
static struct sigaction g_saved_winch;
static uint8_t g_in_buf[64];
static size_t g_in_len = 0U;
static uint64_t g_pending_since = 0U; /* arrival of the oldest unconsumed bytes */

static void tui_on_winch(int signal_number)
{
    (void)signal_number;
    g_resized = 1;
}

bool platform_tui_is_tty(void)
{
    return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
}

int platform_tui_write(const char *data, size_t len)
{
    if (data == NULL && len != 0U) {
        return -1;
    }
    while (len > 0U) {
        const ssize_t n = write(STDOUT_FILENO, data, len);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN) {
                struct pollfd fd;

                fd.fd = STDOUT_FILENO;
                fd.events = POLLOUT;
                fd.revents = 0;
                (void)poll(&fd, 1U, 100);
                continue;
            }
            return -1;
        }
        data += (size_t)n;
        len -= (size_t)n;
    }
    return 0;
}

void platform_tui_leave(void)
{
    if (!g_active) {
        return;
    }
    g_active = false;
    (void)platform_tui_write(TUI_LEAVE_SEQ, sizeof(TUI_LEAVE_SEQ) - 1U);
    (void)tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_saved_termios);
    (void)sigaction(SIGWINCH, &g_saved_winch, NULL);
}

static void tui_leave_at_exit(void)
{
    platform_tui_leave();
}

int platform_tui_enter(void)
{
    struct termios raw;
    struct sigaction action;

    if (g_active) {
        return 0;
    }
    if (!platform_tui_is_tty() || tcgetattr(STDIN_FILENO, &g_saved_termios) != 0) {
        return -1;
    }
    raw = g_saved_termios;
    raw.c_iflag &= (tcflag_t) ~(IXON | ICRNL | INLCR | IGNCR | BRKINT | ISTRIP | INPCK);
    raw.c_lflag &= (tcflag_t) ~(ICANON | ECHO | ISIG | IEXTEN);
    raw.c_cc[VMIN] = 0; /* reads never block: poll() decides when to wait */
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        return -1;
    }

    memset(&action, 0, sizeof(action));
    action.sa_handler = tui_on_winch;
    (void)sigemptyset(&action.sa_mask);
    if (sigaction(SIGWINCH, &action, &g_saved_winch) != 0) {
        (void)sigemptyset(&g_saved_winch.sa_mask);
        g_saved_winch.sa_handler = SIG_DFL;
        g_saved_winch.sa_flags = 0;
    }
    (void)platform_stop_signals_install();
    if (!g_atexit_registered) {
        g_atexit_registered = (atexit(tui_leave_at_exit) == 0);
    }

    g_active = true;
    g_resized = 0;
    g_in_len = 0U;
    if (platform_tui_write(TUI_ENTER_SEQ, sizeof(TUI_ENTER_SEQ) - 1U) != 0) {
        platform_tui_leave();
        return -1;
    }
    return 0;
}

int platform_tui_size(unsigned *out_cols, unsigned *out_rows)
{
    struct winsize ws;

    if (out_cols == NULL || out_rows == NULL || ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0 ||
        ws.ws_col == 0U || ws.ws_row == 0U) {
        return -1;
    }
    *out_cols = ws.ws_col;
    *out_rows = ws.ws_row;
    return 0;
}

/* Drops `consumed` bytes from the front of the input buffer. */
static void tui_input_drop(size_t consumed)
{
    if (consumed > g_in_len) {
        consumed = g_in_len;
    }
    memmove(g_in_buf, g_in_buf + consumed, g_in_len - consumed);
    g_in_len -= consumed;
    g_pending_since = platform_now_ms(); /* what is left starts its own Esc wait */
}

int platform_tui_poll_event(uint32_t timeout_ms, tui_input_event_t *out)
{
    const uint64_t deadline = platform_now_ms() + timeout_ms;

    if (out == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (!g_active) {
        return -1; /* raw mode is off: reading here would steal the shell's line input */
    }
    for (;;) {
        struct pollfd fd;
        uint64_t now;
        uint64_t wait;
        bool pending = false;
        int ready;

        if (platform_stop_requested()) {
            return 0;
        }
        if (g_resized != 0) {
            g_resized = 0;
            out->kind = TUI_KEY_RESIZE;
            return 1;
        }
        if (g_in_len > 0U) {
            size_t consumed = 0U;
            const int rc = platform_tui_decode_bytes(g_in_buf, g_in_len, false, out, &consumed);

            if (rc != 0) {
                tui_input_drop(consumed);
                if (rc == 1) {
                    return 1;
                }
                continue;
            }
            pending = true; /* an incomplete prefix (lone Esc, half a sequence or character) */
        }

        now = platform_now_ms();
        wait = (now >= deadline) ? 0U : deadline - now;
        if (pending) {
            /* The Esc wait is counted from the arrival of the prefix, not from the caller's deadline: even a
             * caller that polls with timeout 0 must not see a sequence split by the transport as Esc + garbage.
             * The overshoot is bounded by TUI_ESC_TIMEOUT_MS. */
            const uint64_t age = now - g_pending_since;

            wait = (age >= TUI_ESC_TIMEOUT_MS) ? 0U : TUI_ESC_TIMEOUT_MS - age;
        }
        if (wait > (uint64_t)INT_MAX) {
            wait = (uint64_t)INT_MAX;
        }
        fd.fd = STDIN_FILENO;
        fd.events = POLLIN;
        fd.revents = 0;
        ready = poll(&fd, 1U, (int)wait);
        if (ready < 0) {
            if (errno == EINTR) {
                continue; /* SIGWINCH or a stop signal: the flags are checked at the top */
            }
            return -1;
        }
        if (ready == 0) {
            if (pending) {
                size_t consumed = 0U;
                const int rc = platform_tui_decode_bytes(g_in_buf, g_in_len, true, out, &consumed);

                tui_input_drop(consumed); /* never 0 with the wait expired: the loop always progresses */
                if (rc == 1) {
                    return 1;
                }
                continue;
            }
            if (platform_now_ms() >= deadline) {
                return 0;
            }
            continue;
        }
        if (g_in_len >= sizeof(g_in_buf)) {
            /* Cannot happen (a full buffer always decodes), but read(fd, p, 0) would look like EOF. */
            tui_input_drop(1U);
            continue;
        }
        {
            const ssize_t n = read(STDIN_FILENO, g_in_buf + g_in_len, sizeof(g_in_buf) - g_in_len);

            if (n == 0) {
                return -1; /* the terminal hung up */
            }
            if (n < 0) {
                if (errno == EINTR || errno == EAGAIN) {
                    continue;
                }
                return -1;
            }
            if (g_in_len == 0U) {
                g_pending_since = platform_now_ms();
            }
            g_in_len += (size_t)n;
        }
    }
}

#endif /* _WIN32 */
