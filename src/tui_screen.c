/** @file tui_screen.c
 *  @brief Cell grid, Unicode widths, word wrap and ANSI diff emission.
 */

#include "tui_screen.h"

#include "platform_tui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- code point widths ------------------------------------------------------ */

typedef struct {
    uint32_t first;
    uint32_t last;
} tui_range_t;

/* Zero width: combining marks, Hangul medial/final jamo, zero-width space/joiners, variation selectors.
 * Combining marks of Indic and other scripts are not listed: they count as 1 (approximate). */
static const tui_range_t k_zero_width[] = {
    {0x0300U, 0x036FU},   {0x0483U, 0x0489U},   {0x0591U, 0x05BDU},   {0x05BFU, 0x05BFU},
    {0x05C1U, 0x05C2U},   {0x05C4U, 0x05C5U},   {0x05C7U, 0x05C7U},   {0x0610U, 0x061AU},
    {0x064BU, 0x065FU},   {0x0670U, 0x0670U},   {0x06D6U, 0x06DCU},   {0x06DFU, 0x06E4U},
    {0x06E7U, 0x06E8U},   {0x06EAU, 0x06EDU},   {0x0E31U, 0x0E31U},   {0x0E34U, 0x0E3AU},
    {0x0E47U, 0x0E4EU},   {0x1160U, 0x11FFU},   {0x1AB0U, 0x1AFFU},   {0x1DC0U, 0x1DFFU},   {0x200BU, 0x200FU},
    {0x2028U, 0x202EU},   {0x2060U, 0x2064U},   {0x20D0U, 0x20FFU},   {0x3099U, 0x309AU},
    {0xFE00U, 0xFE0FU},   {0xFE20U, 0xFE2FU},   {0xFEFFU, 0xFEFFU},   {0xE0100U, 0xE01EFU},
};

/* Two columns: East Asian Wide/Fullwidth plus the common emoji blocks (approximate). */
static const tui_range_t k_wide[] = {
    {0x1100U, 0x115FU},   {0x231AU, 0x231BU},   {0x2329U, 0x232AU},   {0x23E9U, 0x23ECU},
    {0x23F0U, 0x23F0U},   {0x23F3U, 0x23F3U},   {0x25FDU, 0x25FEU},   {0x2614U, 0x2615U},
    {0x2648U, 0x2653U},   {0x267FU, 0x267FU},   {0x2693U, 0x2693U},   {0x26A1U, 0x26A1U},
    {0x26AAU, 0x26ABU},   {0x26BDU, 0x26BEU},   {0x26C4U, 0x26C5U},   {0x26CEU, 0x26CEU},
    {0x26D4U, 0x26D4U},   {0x26EAU, 0x26EAU},   {0x26F2U, 0x26F3U},   {0x26F5U, 0x26F5U},
    {0x26FAU, 0x26FAU},   {0x26FDU, 0x26FDU},   {0x2705U, 0x2705U},   {0x270AU, 0x270BU},
    {0x2728U, 0x2728U},   {0x274CU, 0x274CU},   {0x274EU, 0x274EU},   {0x2753U, 0x2755U},
    {0x2757U, 0x2757U},   {0x2795U, 0x2797U},   {0x27B0U, 0x27B0U},   {0x27BFU, 0x27BFU},
    {0x2B1BU, 0x2B1CU},   {0x2B50U, 0x2B50U},   {0x2B55U, 0x2B55U},   {0x2E80U, 0x303EU},
    {0x3041U, 0x33FFU},   {0x3400U, 0x4DBFU},   {0x4E00U, 0x9FFFU},   {0xA000U, 0xA4CFU},
    {0xA960U, 0xA97FU},   {0xAC00U, 0xD7A3U},   {0xF900U, 0xFAFFU},   {0xFE10U, 0xFE19U},
    {0xFE30U, 0xFE6FU},   {0xFF01U, 0xFF60U},   {0xFFE0U, 0xFFE6U},   {0x16FE0U, 0x16FE4U},
    {0x17000U, 0x18AFFU}, {0x1B000U, 0x1B2FFU}, {0x1F004U, 0x1F004U}, {0x1F0CFU, 0x1F0CFU},
    {0x1F18EU, 0x1F18EU}, {0x1F191U, 0x1F19AU}, {0x1F200U, 0x1F265U}, {0x1F300U, 0x1F64FU},
    {0x1F680U, 0x1F6FFU}, {0x1F900U, 0x1F9FFU}, {0x1FA70U, 0x1FAFFU}, {0x20000U, 0x2FFFDU},
    {0x30000U, 0x3FFFDU},
};

static bool tui_in_ranges(uint32_t cp, const tui_range_t *ranges, size_t count)
{
    size_t i;

    for (i = 0U; i < count; ++i) {
        if (cp < ranges[i].first) {
            return false; /* the tables are sorted */
        }
        if (cp <= ranges[i].last) {
            return true;
        }
    }
    return false;
}

unsigned tui_codepoint_width(uint32_t cp)
{
    if (cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU)) {
        return 0U;
    }
    if (cp < 0x300U) {
        return 1U; /* the whole Latin range, by far the most common */
    }
    if (tui_in_ranges(cp, k_zero_width, sizeof(k_zero_width) / sizeof(k_zero_width[0]))) {
        return 0U;
    }
    if (tui_in_ranges(cp, k_wide, sizeof(k_wide) / sizeof(k_wide[0]))) {
        return 2U;
    }
    return 1U;
}

/* ---- sanitising character reader ------------------------------------------- */

typedef struct {
    char bytes[4];
    unsigned len;
    unsigned width; /**< Columns (0 for zero-width characters). */
    bool space;     /**< Whitespace: a word separator for the wrapper. */
} tui_char_t;

static void tui_char_set_replacement(tui_char_t *c)
{
    c->bytes[0] = '?';
    c->len = 1U;
    c->width = 1U;
}

/**
 * Reads the next character of a NUL-terminated string and advances `*pp`. Invalid UTF-8, controls and
 * C1 controls become '?'; space, tab, CR and LF are reported as whitespace.
 * @return false at the end of the string.
 */
static bool tui_next_char(const char **pp, tui_char_t *c)
{
    const char *p = *pp;
    size_t avail = 0U;
    uint32_t cp = 0U;
    int used;

    memset(c, 0, sizeof(*c));
    if (*p == '\0') {
        return false;
    }
    while (avail < 4U && p[avail] != '\0') {
        ++avail;
    }
    used = platform_utf8_decode((const uint8_t *)p, avail, &cp);
    if (used == 0) {
        *pp = p + avail; /* a truncated character at the end of the string */
        tui_char_set_replacement(c);
        return true;
    }
    if (used < 0) {
        *pp = p + 1;
        tui_char_set_replacement(c);
        return true;
    }
    *pp = p + used;
    if (cp == (uint32_t)' ' || cp == (uint32_t)'\t' || cp == (uint32_t)'\n' || cp == (uint32_t)'\r') {
        c->bytes[0] = ' ';
        c->len = 1U;
        c->width = 1U;
        c->space = true;
    } else if (cp < 0x20U || (cp >= 0x7FU && cp <= 0x9FU)) {
        tui_char_set_replacement(c);
    } else {
        memcpy(c->bytes, p, (size_t)used);
        c->len = (unsigned)used;
        c->width = tui_codepoint_width(cp);
    }
    return true;
}

unsigned tui_display_width(const char *utf8)
{
    const char *p = utf8;
    tui_char_t c;
    size_t total = 0U;

    if (utf8 == NULL) {
        return 0U;
    }
    while (tui_next_char(&p, &c)) {
        total += c.width;
    }
    return (total > UINT32_MAX) ? UINT32_MAX : (unsigned)total;
}

/* ---- screen lifecycle ---------------------------------------------------------- */

static const tui_style_t k_default_style = {TUI_COLOR_DEFAULT, TUI_COLOR_DEFAULT, 0U};

static void tui_blank_cell(tui_cell_t *cell, tui_style_t style)
{
    memset(cell, 0, sizeof(*cell));
    cell->utf8[0] = ' ';
    cell->utf8_len = 1U;
    cell->width = 1U;
    cell->style = style;
}

static bool tui_size_valid(unsigned cols, unsigned rows)
{
    return cols >= 1U && cols <= TUI_MAX_COLS && rows >= 1U && rows <= TUI_MAX_ROWS;
}

static void tui_fill(tui_cell_t *cells, size_t count, tui_style_t style)
{
    size_t i;

    for (i = 0U; i < count; ++i) {
        tui_blank_cell(&cells[i], style);
    }
}

int tui_screen_init(tui_screen_t *scr, unsigned cols, unsigned rows)
{
    const char *no_color;
    size_t count;

    if (scr == NULL) {
        return -1;
    }
    memset(scr, 0, sizeof(*scr));
    if (!tui_size_valid(cols, rows)) {
        return -1;
    }
    count = (size_t)cols * rows; /* at most 512 * 256: no overflow */
    scr->front = (tui_cell_t *)calloc(count, sizeof(tui_cell_t));
    scr->back = (tui_cell_t *)calloc(count, sizeof(tui_cell_t));
    if (scr->front == NULL || scr->back == NULL) {
        tui_screen_free(scr);
        return -1;
    }
    scr->cols = cols;
    scr->rows = rows;
    tui_fill(scr->front, count, k_default_style);
    tui_fill(scr->back, count, k_default_style);
    scr->full_redraw = true;
    no_color = getenv("NO_COLOR");
    scr->no_color = (no_color != NULL && no_color[0] != '\0');
    return 0;
}

void tui_screen_free(tui_screen_t *scr)
{
    if (scr == NULL) {
        return;
    }
    free(scr->front);
    free(scr->back);
    free(scr->out_buf);
    memset(scr, 0, sizeof(*scr));
}

int tui_screen_resize(tui_screen_t *scr, unsigned cols, unsigned rows)
{
    tui_cell_t *front;
    tui_cell_t *back;
    const size_t count = (size_t)cols * rows;

    if (scr == NULL || !tui_size_valid(cols, rows)) {
        return -1;
    }
    front = (tui_cell_t *)calloc(count, sizeof(tui_cell_t));
    back = (tui_cell_t *)calloc(count, sizeof(tui_cell_t));
    if (front == NULL || back == NULL) {
        free(front);
        free(back);
        return -1;
    }
    tui_fill(front, count, k_default_style);
    tui_fill(back, count, k_default_style);
    free(scr->front);
    free(scr->back);
    scr->front = front;
    scr->back = back;
    scr->cols = cols;
    scr->rows = rows;
    scr->full_redraw = true;
    scr->out_len = 0U;
    return 0;
}

void tui_screen_clear(tui_screen_t *scr, tui_style_t style)
{
    if (scr == NULL || scr->back == NULL) {
        return;
    }
    tui_fill(scr->back, (size_t)scr->cols * scr->rows, style);
}

/* ---- drawing ---------------------------------------------------------------------- */

static tui_cell_t *tui_cell_at(const tui_screen_t *scr, unsigned x, unsigned y)
{
    return &scr->back[(size_t)y * scr->cols + x];
}

/* Before column x is overwritten, repair the wide character it belongs to (if any). */
static void tui_break_wide(tui_screen_t *scr, unsigned x, unsigned y)
{
    const tui_cell_t *cell = tui_cell_at(scr, x, y);

    if (cell->width == 0U && x > 0U) {
        tui_cell_t *lead = tui_cell_at(scr, x - 1U, y);

        if (lead->width == 2U) {
            tui_blank_cell(lead, lead->style);
        }
    } else if (cell->width == 2U && x + 1U < scr->cols) {
        tui_blank_cell(tui_cell_at(scr, x + 1U, y), cell->style);
    }
}

/* `width` is 1 or 2; the caller guarantees x + width <= cols and y < rows. */
static void tui_set_cell(tui_screen_t *scr, unsigned x, unsigned y, const char *bytes, unsigned len,
                         unsigned width, tui_style_t style)
{
    tui_cell_t *cell;

    tui_break_wide(scr, x, y);
    if (width == 2U) {
        tui_break_wide(scr, x + 1U, y);
    }
    cell = tui_cell_at(scr, x, y);
    memset(cell, 0, sizeof(*cell));
    memcpy(cell->utf8, bytes, len);
    cell->utf8_len = (uint8_t)len;
    cell->width = (uint8_t)width;
    cell->style = style;
    if (width == 2U) {
        cell = tui_cell_at(scr, x + 1U, y);
        memset(cell, 0, sizeof(*cell));
        cell->width = 0U;
        cell->style = style;
    }
}

unsigned tui_screen_put_text(tui_screen_t *scr, unsigned x, unsigned y, unsigned max_cols, const char *utf8,
                             tui_style_t style, bool ellipsis)
{
    static const char k_ellipsis[] = "\xE2\x80\xA6"; /* U+2026 */
    unsigned limit;
    unsigned budget;
    unsigned used = 0U;
    bool fits = true;
    const char *p;
    tui_char_t c;

    if (scr == NULL || scr->back == NULL || utf8 == NULL || x >= scr->cols || y >= scr->rows) {
        return 0U;
    }
    limit = scr->cols - x;
    if (max_cols < limit) {
        limit = max_cols;
    }
    if (limit == 0U) {
        return 0U;
    }

    if (ellipsis) {
        unsigned total = 0U;

        p = utf8;
        while (total <= limit && tui_next_char(&p, &c)) {
            total += c.width;
        }
        fits = (total <= limit);
    }
    budget = (ellipsis && !fits) ? limit - 1U : limit;

    p = utf8;
    while (tui_next_char(&p, &c)) {
        if (c.width == 0U) {
            continue; /* a cell holds a single code point: combining marks are dropped */
        }
        if (used + c.width > budget) {
            break; /* never half a wide character */
        }
        tui_set_cell(scr, x + used, y, c.bytes, c.len, c.width, style);
        used += c.width;
    }
    if (ellipsis && !fits) {
        tui_set_cell(scr, x + used, y, k_ellipsis, 3U, 1U, style);
        ++used;
    }
    return used;
}

void tui_screen_hline(tui_screen_t *scr, unsigned x, unsigned y, unsigned len, tui_style_t style)
{
    unsigned i;

    if (scr == NULL || scr->back == NULL || x >= scr->cols || y >= scr->rows) {
        return;
    }
    if (len > scr->cols - x) {
        len = scr->cols - x; /* also keeps x + i from wrapping around */
    }
    for (i = 0U; i < len; ++i) {
        if (scr->ascii_borders) {
            tui_set_cell(scr, x + i, y, "-", 1U, 1U, style);
        } else {
            tui_set_cell(scr, x + i, y, "\xE2\x94\x80", 3U, 1U, style); /* U+2500 */
        }
    }
}

void tui_screen_vline(tui_screen_t *scr, unsigned x, unsigned y, unsigned len, tui_style_t style)
{
    unsigned i;

    if (scr == NULL || scr->back == NULL || x >= scr->cols || y >= scr->rows) {
        return;
    }
    if (len > scr->rows - y) {
        len = scr->rows - y;
    }
    for (i = 0U; i < len; ++i) {
        if (scr->ascii_borders) {
            tui_set_cell(scr, x, y + i, "|", 1U, 1U, style);
        } else {
            tui_set_cell(scr, x, y + i, "\xE2\x94\x82", 3U, 1U, style); /* U+2502 */
        }
    }
}

static void tui_put_corner(tui_screen_t *scr, unsigned x, unsigned y, const char *unicode, tui_style_t style)
{
    if (x >= scr->cols || y >= scr->rows) {
        return;
    }
    if (scr->ascii_borders) {
        tui_set_cell(scr, x, y, "+", 1U, 1U, style);
    } else {
        tui_set_cell(scr, x, y, unicode, 3U, 1U, style);
    }
}

void tui_screen_box(tui_screen_t *scr, unsigned x, unsigned y, unsigned w, unsigned h, tui_style_t style,
                    bool fill)
{
    unsigned row;

    if (scr == NULL || scr->back == NULL || w < 2U || h < 2U || x >= scr->cols || y >= scr->rows) {
        return;
    }
    /* A box larger than the grid is clipped: its right/bottom border is simply not drawn. Clamping here
     * also keeps x + w and y + h from wrapping around. */
    if (w > scr->cols - x + 1U) {
        w = scr->cols - x + 1U;
    }
    if (h > scr->rows - y + 1U) {
        h = scr->rows - y + 1U;
    }
    if (fill) {
        for (row = 1U; row + 1U < h && y + row < scr->rows; ++row) {
            unsigned col;

            for (col = 1U; col + 1U < w && x + col < scr->cols; ++col) {
                tui_set_cell(scr, x + col, y + row, " ", 1U, 1U, style);
            }
        }
    }
    tui_screen_hline(scr, x + 1U, y, w - 2U, style);
    tui_screen_hline(scr, x + 1U, y + h - 1U, w - 2U, style);
    tui_screen_vline(scr, x, y + 1U, h - 2U, style);
    tui_screen_vline(scr, x + w - 1U, y + 1U, h - 2U, style);
    tui_put_corner(scr, x, y, "\xE2\x95\xAD", style);                 /* U+256D */
    tui_put_corner(scr, x + w - 1U, y, "\xE2\x95\xAE", style);         /* U+256E */
    tui_put_corner(scr, x, y + h - 1U, "\xE2\x95\xB0", style);         /* U+2570 */
    tui_put_corner(scr, x + w - 1U, y + h - 1U, "\xE2\x95\xAF", style); /* U+256F */
}

/* ---- diff ---------------------------------------------------------------------------- */

#define TUI_ATTR_MASK ((uint8_t)(TUI_ATTR_BOLD | TUI_ATTR_DIM | TUI_ATTR_REVERSE | TUI_ATTR_UNDERLINE))

/* What is actually emitted for a style: unknown colours fall back to the default, unknown attribute bits
 * are dropped (so they can neither index past a table nor cause a useless repaint), NO_COLOR strips colours. */
static tui_style_t tui_effective_style(const tui_screen_t *scr, tui_style_t style)
{
    if ((unsigned)style.fg > (unsigned)TUI_COLOR_GRAY) {
        style.fg = TUI_COLOR_DEFAULT;
    }
    if ((unsigned)style.bg > (unsigned)TUI_COLOR_GRAY) {
        style.bg = TUI_COLOR_DEFAULT;
    }
    style.attr &= TUI_ATTR_MASK;
    if (scr->no_color) {
        style.fg = TUI_COLOR_DEFAULT;
        style.bg = TUI_COLOR_DEFAULT;
    }
    return style;
}

static bool tui_style_equal(tui_style_t a, tui_style_t b)
{
    return a.fg == b.fg && a.bg == b.bg && a.attr == b.attr;
}

static bool tui_cell_equal(const tui_screen_t *scr, const tui_cell_t *a, const tui_cell_t *b)
{
    return a->width == b->width && a->utf8_len == b->utf8_len && memcmp(a->utf8, b->utf8, a->utf8_len) == 0 &&
           tui_style_equal(tui_effective_style(scr, a->style), tui_effective_style(scr, b->style));
}

static int tui_out_append(tui_screen_t *scr, const char *data, size_t len)
{
    if (len > SIZE_MAX - scr->out_len - 1U) {
        return -1;
    }
    if (scr->out_len + len > scr->out_cap) {
        size_t cap = (scr->out_cap == 0U) ? 1024U : scr->out_cap;
        char *grown;

        while (cap < scr->out_len + len) {
            if (cap > SIZE_MAX / 2U) {
                return -1;
            }
            cap *= 2U;
        }
        grown = (char *)realloc(scr->out_buf, cap);
        if (grown == NULL) {
            return -1;
        }
        scr->out_buf = grown;
        scr->out_cap = cap;
    }
    memcpy(scr->out_buf + scr->out_len, data, len);
    scr->out_len += len;
    return 0;
}

/* `st` comes from tui_effective_style(): known colours and attribute bits only. */
static int tui_out_sgr(tui_screen_t *scr, tui_style_t st)
{
    /* Indexed by tui_color_t: foreground / background parameters (DEFAULT is never emitted). */
    static const char *const k_fg[] = {"", ";30", ";31", ";32", ";33", ";34", ";36", ";37", ";90"};
    static const char *const k_bg[] = {"", ";40", ";41", ";42", ";43", ";44", ";46", ";47", ";100"};
    char tmp[40];
    size_t n = 0U;
    size_t i;
    const struct {
        bool on;
        const char *text;
    } parts[] = {
        {true, "[0"},
        {(st.attr & TUI_ATTR_BOLD) != 0U, ";1"},
        {(st.attr & TUI_ATTR_DIM) != 0U, ";2"},
        {(st.attr & TUI_ATTR_UNDERLINE) != 0U, ";4"},
        {(st.attr & TUI_ATTR_REVERSE) != 0U, ";7"},
        {true, k_fg[st.fg]},
        {true, k_bg[st.bg]},
        {true, "m"},
    };

    /* The longest result is ESC[0;1;2;4;7;90;100m (20 bytes): `tmp` always fits it. */
    for (i = 0U; i < sizeof(parts) / sizeof(parts[0]); ++i) {
        const size_t len = strlen(parts[i].text);

        if (!parts[i].on) {
            continue;
        }
        if (n + len > sizeof(tmp)) {
            return -1;
        }
        memcpy(tmp + n, parts[i].text, len);
        n += len;
    }
    return tui_out_append(scr, tmp, n);
}

int tui_screen_build_diff(tui_screen_t *scr)
{
    tui_style_t current = k_default_style;
    bool has_cursor = false;
    unsigned cursor_x = 0U;
    unsigned cursor_y = 0U;
    unsigned x;
    unsigned y;

    if (scr == NULL || scr->front == NULL || scr->back == NULL) {
        return -1;
    }
    scr->out_len = 0U;
    if (scr->full_redraw && tui_out_append(scr, "\x1b[0m\x1b[2J", 8U) != 0) {
        return -1;
    }

    for (y = 0U; y < scr->rows; ++y) {
        for (x = 0U; x < scr->cols; ++x) {
            const size_t index = (size_t)y * scr->cols + x;
            const tui_cell_t *b = &scr->back[index];
            const tui_style_t effective = tui_effective_style(scr, b->style);

            if (b->width == 0U) {
                continue; /* second half of a wide character: drawn with its first half */
            }
            if (scr->full_redraw) {
                if (b->utf8[0] == ' ' && b->utf8_len == 1U && tui_style_equal(effective, k_default_style)) {
                    continue; /* the clear already produced it */
                }
            } else if (tui_cell_equal(scr, &scr->front[index], b)) {
                continue;
            }

            if (!has_cursor || cursor_y != y || cursor_x != x) {
                char pos[32];
                const int n = snprintf(pos, sizeof(pos), "\x1b[%u;%uH", y + 1U, x + 1U);

                if (n < 0 || (size_t)n >= sizeof(pos) || tui_out_append(scr, pos, (size_t)n) != 0) {
                    return -1;
                }
            }
            if (!tui_style_equal(effective, current)) {
                if (tui_out_sgr(scr, effective) != 0) {
                    return -1;
                }
                current = effective;
            }
            if (tui_out_append(scr, b->utf8, b->utf8_len) != 0) {
                return -1;
            }
            /* After a wide character the terminal's own width table decides where the cursor lands (emoji
             * widths differ between terminals): reposition explicitly instead of trusting ours. */
            has_cursor = (b->width == 1U);
            cursor_y = y;
            cursor_x = x + b->width;
        }
    }
    if (scr->out_len > 0U && !tui_style_equal(current, k_default_style) &&
        tui_out_append(scr, "\x1b[0m", 4U) != 0) {
        return -1;
    }
    memcpy(scr->front, scr->back, (size_t)scr->cols * scr->rows * sizeof(tui_cell_t));
    scr->full_redraw = false;
    return 0;
}

int tui_screen_present(tui_screen_t *scr)
{
    if (tui_screen_build_diff(scr) != 0) {
        return -1;
    }
    if (scr->out_len == 0U) {
        return 0;
    }
    return platform_tui_write(scr->out_buf, scr->out_len);
}

/* ---- word wrap --------------------------------------------------------------------------- */

typedef struct {
    char *rows;
    size_t line_cap;
    unsigned max_cols;
    unsigned max_lines;
    unsigned line;     /* index of the line being filled */
    size_t len;        /* bytes in it */
    unsigned width;    /* columns in it */
    bool truncated;
} tui_wrap_t;

static void tui_wrap_row_reset(tui_wrap_t *w)
{
    w->len = 0U;
    w->width = 0U;
    w->rows[(size_t)w->line * w->line_cap] = '\0';
}

/* Moves to the next line; false (and `truncated`) when the line budget is spent. */
static bool tui_wrap_next_line(tui_wrap_t *w)
{
    if (w->line + 1U >= w->max_lines) {
        w->truncated = true;
        return false;
    }
    ++w->line;
    tui_wrap_row_reset(w);
    return true;
}

static bool tui_wrap_fits(const tui_wrap_t *w, unsigned width, size_t bytes)
{
    return w->width + width <= w->max_cols && w->len + bytes < w->line_cap;
}

static void tui_wrap_put(tui_wrap_t *w, const char *bytes, size_t len, unsigned width)
{
    char *row = w->rows + (size_t)w->line * w->line_cap;

    memcpy(row + w->len, bytes, len);
    w->len += len;
    w->width += width;
    row[w->len] = '\0';
}

/* Replaces the tail of the last line so that "…" fits. */
static void tui_wrap_ellipsize(tui_wrap_t *w)
{
    char *row = w->rows + (size_t)w->line * w->line_cap;
    const char *p = row;
    size_t keep = 0U;
    unsigned kept_width = 0U;
    tui_char_t c;

    while (tui_next_char(&p, &c)) {
        if (kept_width + c.width + 1U > w->max_cols || keep + c.len + 3U >= w->line_cap) {
            break;
        }
        kept_width += c.width;
        keep = (size_t)(p - row);
    }
    memcpy(row + keep, "\xE2\x80\xA6", 4U); /* includes the terminator */
    w->len = keep + 3U;
    w->width = kept_width + 1U;
}

unsigned tui_word_wrap(const char *text, unsigned max_cols, unsigned max_lines, char *lines_out,
                       size_t line_cap)
{
    tui_wrap_t w;
    const char *p = text;
    bool any = false;

    if (text == NULL || lines_out == NULL || max_cols == 0U || max_lines == 0U || line_cap < 5U) {
        return 0U;
    }
    memset(&w, 0, sizeof(w));
    w.rows = lines_out;
    w.line_cap = line_cap;
    w.max_cols = max_cols;
    w.max_lines = max_lines;
    tui_wrap_row_reset(&w);

    for (;;) {
        const char *word_start;
        const char *q;
        tui_char_t c;
        unsigned word_width = 0U;
        size_t word_bytes = 0U;

        /* skip whitespace */
        for (;;) {
            const char *probe = p;

            if (!tui_next_char(&probe, &c) || !c.space) {
                break;
            }
            p = probe;
        }
        if (*p == '\0') {
            break;
        }
        word_start = p;
        q = p;
        while (tui_next_char(&q, &c) && !c.space) {
            word_width += c.width;
            word_bytes += c.len;
            p = q;
        }
        any = true;

        if (w.width > 0U) {
            if (tui_wrap_fits(&w, 1U + word_width, 1U + word_bytes)) {
                tui_wrap_put(&w, " ", 1U, 1U);
            } else if (!tui_wrap_next_line(&w)) {
                break;
            }
        }
        if (w.width == 0U && !tui_wrap_fits(&w, word_width, word_bytes)) {
            /* A word wider than a line: fill lines character by character. */
            const char *r = word_start;
            bool stop = false;

            while (r < p && tui_next_char(&r, &c)) {
                if (!tui_wrap_fits(&w, c.width, c.len)) {
                    if (w.width == 0U) {
                        continue; /* wider than the whole line: nothing sensible to draw */
                    }
                    if (!tui_wrap_next_line(&w)) {
                        stop = true;
                        break;
                    }
                    if (!tui_wrap_fits(&w, c.width, c.len)) {
                        continue;
                    }
                }
                tui_wrap_put(&w, c.bytes, c.len, c.width);
            }
            if (stop) {
                break;
            }
        } else {
            const char *r = word_start;

            while (r < p && tui_next_char(&r, &c)) {
                tui_wrap_put(&w, c.bytes, c.len, c.width);
            }
        }
    }

    if (!any) {
        return 0U;
    }
    if (w.truncated) {
        tui_wrap_ellipsize(&w);
    }
    return w.line + 1U;
}
