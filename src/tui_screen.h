#ifndef SPOTIC_TUI_SCREEN_H
#define SPOTIC_TUI_SCREEN_H

/**
 * @file tui_screen.h
 * @brief Double-buffered character-cell renderer for the TUI.
 *
 * The caller draws a frame into the `back` grid (text, lines, boxes), then tui_screen_present()
 * sends to the terminal only the cells that differ from `front` (what the terminal shows), as
 * ANSI/VT100 sequences. Composition (tui_screen_build_diff()) is separate from output so it can
 * be tested without a terminal.
 *
 * Text is UTF-8. Everything drawn is sanitised: control characters (C0, DEL, C1) and bytes that
 * are not valid UTF-8 are drawn as '?' (width 1), so untrusted strings can never inject escape
 * sequences. Zero-width characters (combining marks, ZWJ, variation selectors) are dropped: a cell
 * holds one code point. East Asian wide characters and common emoji take two cells.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Limits of the cell grid (checked before any allocation). */
#define TUI_MAX_COLS 512U
#define TUI_MAX_ROWS 256U

/** Colours: ANSI 16 palette, `GRAY` is bright black. */
typedef enum {
    TUI_COLOR_DEFAULT = 0,
    TUI_COLOR_BLACK,
    TUI_COLOR_RED,
    TUI_COLOR_GREEN, /**< Spotify accent (plain ANSI green: no truecolor is assumed). */
    TUI_COLOR_YELLOW,
    TUI_COLOR_BLUE,
    TUI_COLOR_CYAN,
    TUI_COLOR_WHITE,
    TUI_COLOR_GRAY
} tui_color_t;

/** Text attributes (bit mask in tui_style_t::attr). */
typedef enum {
    TUI_ATTR_NONE = 0,
    TUI_ATTR_BOLD = 1U << 0,
    TUI_ATTR_DIM = 1U << 1,
    TUI_ATTR_REVERSE = 1U << 2,
    TUI_ATTR_UNDERLINE = 1U << 3
} tui_attr_t;

/** Style of a cell. */
typedef struct {
    tui_color_t fg;
    tui_color_t bg;
    uint8_t attr; /**< OR of tui_attr_t. */
} tui_style_t;

/** One screen cell. */
typedef struct {
    char utf8[8];     /**< One code point, NUL-padded; " " for an empty cell; empty for a continuation cell. */
    uint8_t utf8_len; /**< Bytes used in `utf8` (0 for a continuation cell). */
    uint8_t width;    /**< 1 normal, 2 first half of a wide character, 0 second half of a wide character. */
    tui_style_t style;
} tui_cell_t;

/** The renderer. Initialise with tui_screen_init(), release with tui_screen_free(). */
typedef struct {
    unsigned cols;
    unsigned rows;
    tui_cell_t *front;  /**< What the terminal currently shows. */
    tui_cell_t *back;   /**< The frame being built. */
    bool full_redraw;   /**< Next present clears the screen and repaints everything (first frame, resize). */
    bool no_color;      /**< NO_COLOR is set and not empty: only monochrome attributes are emitted. */
    bool ascii_borders; /**< Draw lines and boxes with + - | instead of box-drawing characters. */
    char *out_buf;      /**< Escape sequences of the last tui_screen_build_diff(). */
    size_t out_len;
    size_t out_cap;
} tui_screen_t;

/**
 * @brief Allocates a `cols` x `rows` screen (blank, default style) and reads NO_COLOR.
 * @return 0 on success, -1 on invalid size (0 or above TUI_MAX_COLS/TUI_MAX_ROWS) or out of memory.
 */
int tui_screen_init(tui_screen_t *scr, unsigned cols, unsigned rows);

/** @brief Releases every buffer; safe on a zeroed or already freed screen. */
void tui_screen_free(tui_screen_t *scr);

/**
 * @brief Changes the size: the grids are recreated blank and the next present repaints everything.
 * @return 0 on success, -1 on invalid size or out of memory (the screen is then unchanged).
 */
int tui_screen_resize(tui_screen_t *scr, unsigned cols, unsigned rows);

/** @brief Fills the back grid with blanks of `style`. */
void tui_screen_clear(tui_screen_t *scr, tui_style_t style);

/**
 * @brief Draws UTF-8 `utf8` at (x, y) inside the back grid, at most `max_cols` columns wide.
 *
 * Never writes outside the grid or beyond `max_cols`. A wide character that does not fit is not
 * drawn (no half characters). When the text does not fit and `ellipsis` is set, it is cut so that
 * the last column holds "…". Drawing over half of a wide character blanks its other half.
 *
 * @return Columns used (0 when nothing was drawn).
 */
unsigned tui_screen_put_text(tui_screen_t *scr, unsigned x, unsigned y, unsigned max_cols, const char *utf8,
                             tui_style_t style, bool ellipsis);

/** @brief Horizontal line of `len` cells starting at (x, y), clipped to the grid. */
void tui_screen_hline(tui_screen_t *scr, unsigned x, unsigned y, unsigned len, tui_style_t style);

/** @brief Vertical line of `len` cells starting at (x, y), clipped to the grid. */
void tui_screen_vline(tui_screen_t *scr, unsigned x, unsigned y, unsigned len, tui_style_t style);

/**
 * @brief Rounded box (or + - | with ascii_borders) of `w` x `h` cells; ignored when smaller than 2 x 2.
 * @param fill Also blank the interior with `style`.
 */
void tui_screen_box(tui_screen_t *scr, unsigned x, unsigned y, unsigned w, unsigned h, tui_style_t style,
                    bool fill);

/**
 * @brief Composes into `out_buf` the sequences that turn `front` into `back`, then sets front = back.
 *
 * Pure with respect to the terminal. The first frame (or after a resize) starts with a reset and a
 * screen clear and paints only non-blank cells. Later frames paint only the differing cells: an
 * identical frame produces `out_len == 0`. A cursor-position sequence is emitted only when the
 * cursor is not already on the next cell (after a wide character the position is always set again:
 * terminals disagree on some widths), and a style sequence only when the style changes. Colours
 * outside tui_color_t count as the default and unknown attribute bits are ignored.
 *
 * @return 0 on success, -1 on out of memory (front is then left untouched).
 */
int tui_screen_build_diff(tui_screen_t *scr);

/** @brief tui_screen_build_diff() followed by platform_tui_write() of `out_buf`. */
int tui_screen_present(tui_screen_t *scr);

/**
 * @brief Width in terminal columns of one code point: 0 (combining, zero-width, controls), 1 or 2.
 *
 * Hand-written tables (MSVC has no wcwidth): East Asian Wide/Fullwidth, Hangul, kana, CJK and the
 * common emoji blocks are 2; the exact emoji set is approximate.
 */
unsigned tui_codepoint_width(uint32_t cp);

/**
 * @brief Columns needed to draw `utf8` (NULL counts 0). Counts what tui_screen_put_text() would draw:
 *        controls and invalid bytes count 1 (drawn as '?'), zero-width characters count 0.
 */
unsigned tui_display_width(const char *utf8);

/**
 * @brief Splits `text` into at most `max_lines` lines of at most `max_cols` columns.
 *
 * Breaks at spaces (any whitespace run counts as one space); a word wider than a line is cut
 * between characters, never inside a UTF-8 sequence. When text remains after `max_lines` lines the
 * last line ends with "…". Lines are sanitised like tui_screen_put_text().
 *
 * @param text UTF-8 text (may be NULL).
 * @param max_cols Line width in columns (>= 1).
 * @param max_lines Maximum number of lines.
 * @param lines_out Array of `max_lines` rows of `line_cap` bytes; each used row is NUL-terminated.
 * @param line_cap Bytes per row (>= 5, so that "…" always fits).
 * @return Lines produced (0..max_lines); 0 for empty text or invalid arguments.
 */
unsigned tui_word_wrap(const char *text, unsigned max_cols, unsigned max_lines, char *lines_out,
                       size_t line_cap);

#endif /* SPOTIC_TUI_SCREEN_H */
