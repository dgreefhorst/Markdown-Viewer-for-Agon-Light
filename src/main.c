#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <agon/mos.h>
#include <agon/vdp.h>
#include <agon/timer.h>
#include <agon/keyboard.h>
#include "markdown.h"
#include "font_pretty.h"

#define MAX_FILE_SIZE (110000u)
#define MDVIEW_VERSION "1.0.1"

/* Text modes worth cycling through. The last entry is the "pretty" mode:
   mode 0 (640x480, 16 colours) combined with custom 8x16 fonts. */
static const uint8_t g_modes[] = { 0, 3, 0 };
#define MODE_COUNT (sizeof(g_modes) / sizeof(g_modes[0]))
#define PRETTY_MODE_IDX 2

/* VDP font buffers. 1..4 are used by the fonts. */
#define FB_BODY 1
#define FB_ITAL 2
#define FB_HEAD_T 3
#define FB_HEAD_B 4

static uint8_t g_cols;
static uint8_t g_rows;
static uint8_t g_body_rows;
static uint8_t g_body_top;   /* first row of the document area */
static uint8_t g_fill;     /* columns we paint for chrome; leaves the last cell untouched */
static uint8_t g_mode_idx;
static bool g_pretty;      /* true when the pretty fonts are active */
static bool g_font_api;    /* VDP supports the font API (detected once at start) */
static bool g_inverse;     /* true: document drawn black on white */
static bool g_show_status = true; /* false when the status bar is hidden with F9 */
static char *g_path;
static MdDoc g_doc;

/* Lay out the screen. There is no title bar: the document starts on the first
   row, so hiding the status bar gives a full screen of text. */
static void layout(void) {
  g_body_top = 0;
  g_body_rows = g_show_status ? (uint8_t)(g_rows - 1) : g_rows;
}

static void get_screen_dims(void) {
  uint8_t cols = getsysvar_scrCols();
  uint8_t rows = getsysvar_scrRows();
  if (cols < 20 || cols == 0xFF) cols = 80;
  if (rows < 8 || rows == 0xFF) rows = 25;
  g_cols = (uint8_t)(cols - 1);
  g_rows = rows;
  layout();
}

/* Set the text grid from the active screen mode and glyph height. We do not
   read MOS's scrRows sysvar for this: it is only refreshed when the VDP's mode
   packet arrives, and a stale/queued packet (e.g. the 8x8 font's 60 rows
   arriving after an 8x16 font switch) leaves the row count wrong. Drawing with
   the wrong (too large) row count pushes the status bar off-screen and makes
   the whole view scroll. The canvas size per mode is fixed, so we derive the
   grid ourselves. cell_h is 16 for the pretty 8x16 font, else 8. */
static void set_dims_for(uint8_t mode, uint8_t cell_h) {
  uint16_t canvas_h = (mode == 3) ? 240 : 480;
  uint8_t rows = (uint8_t)(canvas_h / cell_h);
  if (rows < 8) rows = 8;
  g_cols = (uint8_t)(640 / 8 - 1);   /* 80 columns, drop the last for wrapping */
  g_fill = g_cols;                   /* never write the final column (keeps the right margin clear) */
  g_rows = rows;
  layout();
}

/* Block until MOS has actually recorded the new text geometry. Asking the VDP
   for its mode packet synchronously ties us to the VDU stream, but MOS applies
   the row/column sysvars when it *parses* that packet; if we draw before then,
   the first text row is emitted against a half-updated screen and scrolls one
   line away (clipping the top of the first heading). We wait until the sysvars
   agree with the expected grid. Reads sysvars into locals only, so the
   deterministic layout is not disturbed. */
static void settle_vdp(uint8_t expect_rows) {
  vdp_get_scr_dims(true);
  if (expect_rows == 0) return;
  for (uint8_t i = 0; i < 100; i++) {
    if (getsysvar_scrRows() == expect_rows) return;
    vdp_get_scr_dims(true);
    delay(2);
  }
}

/* The VDP font-select and colour commands are round trips over the serial
   link, and a full redraw issues one per run (thousands per screen). Almost
   all of them repeat the current value, so both are cached here and only sent
   when they actually change. Any VDU command that resets text state (mode
   change, or a drawn line in the chrome) must invalidate the cache. */
static int g_cur_font = -2;   /* -2 = unknown */
static int g_cur_col = -1;
static int g_cur_paper = -1;

static void invalidate_text_state(void) {
  g_cur_font = -2;
  g_cur_col = -1;
  g_cur_paper = -1;
}

static void set_col(uint8_t c) {
  if (g_cur_col == (int)c) return;
  g_cur_col = (int)c;
  vdp_set_text_colour(c);
}

/* Paper colour for the document area. Colour 7 is only RGB(170,170,170) on the
   Agon, which reads as grey; colour 15 is true white. */
static uint8_t paper(void) { return g_inverse ? MD_BR_WHITE : MD_BLACK; }

/* Ink for the document area. In inverse mode the markdown colours are mapped
   onto the dark half of the palette, the only half that stays readable on
   white: bright yellow, bright green and bright cyan are almost invisible on
   paper (1.1:1, 1.4:1, 1.3:1 against white), while dark red (7.8:1), dark blue
   (13.3:1), dark magenta (6.4:1) and dark green (3.1:1, the best this palette
   offers for green) remain legible. Both variants of a hue collapse onto the
   readable one, and white ink becomes black so body text is truly black on
   white. */
static uint8_t ink(uint8_t colour) {
  if (!g_inverse) return colour;
  switch (colour) {
    case MD_RED: case MD_BR_RED:
    case MD_YELLOW: case MD_BR_YELLOW:
      return MD_RED;              /* headings h1, bold, list bullets */
    case MD_GREEN: case MD_BR_GREEN:
      return MD_GREEN;            /* code */
    case MD_MAGENTA: case MD_BR_MAGENTA:
      return MD_MAGENTA;          /* images, headings h4 */
    case MD_BLUE: case MD_BR_BLUE:
    case MD_CYAN: case MD_BR_CYAN:
      return MD_BLUE;             /* headings h2, quotes, links */
    default:
      return MD_BLACK;            /* body text, table borders */
  }
}

static void set_paper(void) {
  uint8_t p = paper();
  if (g_cur_paper == (int)p) return;
  g_cur_paper = (int)p;
  vdp_set_text_bg_colour(p);
}

/* Table borders use custom glyphs so the lines connect without gaps. The VDP
   draws the 8 row bytes from the bottom row up (verified on hardware), which is
   why the corner bits are mirrored compared to a conventional top-down font. */
static const MdBorderGlyph g_box_glyphs[] = {
  { MD_BOX_H,  { 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00 } },
  { MD_BOX_V,  { 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18 } },
  { MD_BOX_TL, { 0x00, 0x00, 0x00, 0x1F, 0x1F, 0x18, 0x18, 0x18 } },
  { MD_BOX_TR, { 0x00, 0x00, 0x00, 0xF8, 0xF8, 0x18, 0x18, 0x18 } },
  { MD_BOX_BL, { 0x18, 0x18, 0x18, 0x1F, 0x1F, 0x00, 0x00, 0x00 } },
  { MD_BOX_BR, { 0x18, 0x18, 0x18, 0xF8, 0xF8, 0x00, 0x00, 0x00 } },
  { MD_BOX_LT, { 0x18, 0x18, 0x18, 0x1F, 0x1F, 0x18, 0x18, 0x18 } },
  { MD_BOX_RT, { 0x18, 0x18, 0x18, 0xF8, 0xF8, 0x18, 0x18, 0x18 } },
};

static void install_glyphs(void) {
  for (uint8_t i = 0; i < sizeof(g_box_glyphs) / sizeof(g_box_glyphs[0]); i++) {
    const MdBorderGlyph *g = &g_box_glyphs[i];
    vdp_redefine_character(g->ch, g->rows[0], g->rows[1], g->rows[2], g->rows[3],
                           g->rows[4], g->rows[5], g->rows[6], g->rows[7]);
  }
}

static char *g_src;
static uint32_t g_src_len;

static void render(uint16_t top);
static uint16_t clamp_top(uint16_t top);

static uint32_t line_anchor(uint16_t line) {
  if (line >= g_doc.line_count) line = (uint16_t)(g_doc.line_count ? g_doc.line_count - 1 : 0);
  for (uint16_t i = line; i < g_doc.line_count; i++) {
    MdLine *l = &g_doc.lines[i];
    if (l->count > 0) return g_doc.runs[l->first].off;
  }
  return 0;
}

static uint16_t find_line(uint32_t anchor) {
  if (g_doc.line_count == 0) return 0;
  uint16_t best = 0;
  for (uint16_t i = 0; i < g_doc.line_count; i++) {
    MdLine *l = &g_doc.lines[i];
    if (l->count == 0) continue;
    MdRun *r = &g_doc.runs[l->first];
    /* Use >=, not >: the bottom half of a double-height heading shares the
       heading's text offset, and with ">" the search walked past the whole
       heading and re-anchored one line lower. */
    if (r->off > anchor) break;
    best = i;
    if (r->off == anchor) break;
  }
  return clamp_top(best);
}

/* Upload one 256-glyph font to a VDP buffer and register it as a font.
   row_bytes is 1 for an 8-pixel wide font, 2 for 16. */
static void load_font(int buffer, const unsigned char *data, uint8_t w,
                      uint8_t h, uint8_t ascent) {
  vdp_adv_write_block_data(buffer, 256 * h * ((w + 7) / 8), (char *)data);
  vdp_font_create(buffer, w, h, ascent, 0);
}

static void clear_fonts(void) {
  vdp_font_select(-1, 0);
  vdp_font_delete(FB_BODY);
  vdp_font_delete(FB_ITAL);
  vdp_font_delete(FB_HEAD_T);
  vdp_font_delete(FB_HEAD_B);
  vdp_adv_clear_buffer(FB_BODY);
  vdp_adv_clear_buffer(FB_ITAL);
  vdp_adv_clear_buffer(FB_HEAD_T);
  vdp_adv_clear_buffer(FB_HEAD_B);
}

/* Install the pretty fonts. All fonts share the same metrics (8x16, ascent 12)
   so switching between them mid-line never moves the cursor; we therefore
   always use select flags 0. */
static void enable_pretty(void) {
  load_font(FB_BODY, MD_FONT_BODY, 8, 16, 12);
  load_font(FB_ITAL, MD_FONT_ITAL, 8, 16, 12);
  load_font(FB_HEAD_T, MD_FONT_HEAD_T, 8, 16, 12);
  load_font(FB_HEAD_B, MD_FONT_HEAD_B, 8, 16, 12);
  g_cur_font = -2;
  vdp_font_select(FB_BODY, 0);
  g_cur_font = FB_BODY;
  g_pretty = true;
  set_dims_for(0, 16);
}

/* Select the font for a run style. A table row has a run per cell fragment, so
   a redraw asked for the same font hundreds of times per screen; only forward
   the request when it differs from the one already selected. */
static void select_style(uint8_t style) {
  if (!g_pretty) return;
  int font;
  switch (style) {
    case MD_STYLE_ITAL:   font = FB_ITAL;   break;
    case MD_STYLE_HEAD_T: font = FB_HEAD_T; break;
    case MD_STYLE_HEAD_B: font = FB_HEAD_B; break;
    default:              font = FB_BODY;   break;
  }
  if (g_cur_font == font) return;
  g_cur_font = font;
  vdp_font_select(font, 0);
}

static void use_plain_font(void) {
  if (g_pretty) {
    vdp_font_select(-1, 0);
    g_cur_font = -1;
  }
}

static void apply_mode(uint8_t idx, uint16_t *top) {
  /* Free any previously uploaded fonts/buffers first: buffer writes append
     streams, and createFontFromBuffer needs a buffer to hold exactly one. */
  clear_fonts();
  g_pretty = false;
  g_mode_idx = idx;
  vdp_mode(g_modes[idx]);
  /* A mode change resets the VDP text state, so the cached font/colour are no
     longer what the VDP is using. */
  invalidate_text_state();

  if (idx == PRETTY_MODE_IDX && g_font_api) {
    enable_pretty();
    md_build(&g_doc, g_src, g_src_len, g_cols);
    md_expand_headings(&g_doc);
  } else {
    set_dims_for(g_modes[idx], 8);
    install_glyphs();
    md_build(&g_doc, g_src, g_src_len, g_cols);
  }
  /* Wait until MOS has the new geometry before drawing (see settle_vdp). */
  settle_vdp(g_rows);
  *top = 0;
  set_col(ink(MD_WHITE));
  set_paper();
  vdp_cls();
}

static void draw_status(uint16_t top, uint16_t total) {
  if (!g_show_status) return;
  select_style(MD_STYLE_BODY);
  /* The bar is a dark strip in the normal view; on white paper it becomes
     plain black text so the whole page stays white. */
  set_col(MD_BLACK);
  uint8_t bar = g_inverse ? MD_BR_WHITE : MD_BR_CYAN;
  g_cur_paper = bar;
  vdp_set_text_bg_colour(bar);
  vdp_cursor_tab(0, (uint8_t)(g_rows - 1));
  uint16_t end = (uint16_t)(top + g_body_rows);
  if (end > total) end = total;
  char line[96];
  const char *mode = g_pretty ? "pretty" : "std";
  snprintf(line, sizeof(line), " %u-%u/%u  PgUp/Dn  F1 %s  F3 inv  F9 bar  q ",
           (unsigned)top + 1, (unsigned)end, (unsigned)total, mode);
  if (strlen(line) > g_cols) {
    snprintf(line, sizeof(line), " %u/%u PgUp/Dn F1:%s F3 inv F9 q ",
             (unsigned)(top + 1), (unsigned)total, mode);
  }
  if (strlen(line) > g_cols) {
    snprintf(line, sizeof(line), " %u/%u F1:%s ",
             (unsigned)(top + 1), (unsigned)total, mode);
  }
  uint8_t len = (uint8_t)strlen(line);
  if (len > g_cols) len = g_cols;
  for (uint8_t i = 0; i < g_fill; i++) putch(i < len ? line[i] : ' ');
  set_col(ink(MD_WHITE));
  set_paper();
}

static void render_lines(uint16_t top) {
  uint16_t total = g_doc.line_count;
  set_paper();
  for (uint8_t row = 0; row < g_body_rows; row++) {
    uint16_t li = (uint16_t)(top + row);
    vdp_cursor_tab(0, (uint8_t)(row + g_body_top));
    select_style(MD_STYLE_BODY);
    if (li >= total) {
      set_col(ink(MD_BR_WHITE));
      for (uint8_t i = 0; i < g_fill; i++) putch(' ');
      continue;
    }
    MdLine *l = &g_doc.lines[li];
    uint16_t used = 0;
    for (uint16_t r = 0; r < l->count; r++) {
      MdRun *run = &g_doc.runs[l->first + r];
      select_style(run->style);
      set_col(ink(run->colour));
      for (uint16_t k = 0; k < run->len; k++) {
        putch(g_doc.text[run->off + k]);
        used++;
      }
    }
    select_style(MD_STYLE_BODY);
    set_col(ink(MD_BR_WHITE));
    while (used < g_fill) { putch(' '); used++; }
  }
}

static void render(uint16_t top) {
  render_lines(top);
  draw_status(top, g_doc.line_count);
}

static char *read_file(const char *path, uint32_t *out_len) {
  FILE *f = fopen(path, "r");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size <= 0) { fclose(f); return NULL; }
  if (size > MAX_FILE_SIZE) size = MAX_FILE_SIZE;
  char *buf = malloc((size_t)size + 1);
  if (!buf) { fclose(f); return NULL; }
  size_t got = fread(buf, 1, (size_t)size, f);
  fclose(f);
  buf[got] = '\0';
  *out_len = (uint32_t)got;
  return buf;
}

static uint16_t clamp_top(uint16_t top) {
  if (g_doc.line_count <= g_body_rows) return 0;
  uint16_t max_top = (uint16_t)(g_doc.line_count - g_body_rows);
  return top > max_top ? max_top : top;
}

/* Cheap pre-check used before switching mode and uploading fonts: a file that
   is only whitespace produces no lines, so there is nothing to display. Avoids
   a full md_build() just to discover that. */
static bool has_visible_content(const char *s, uint32_t len) {
  for (uint32_t i = 0; i < len; i++) {
    char c = s[i];
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '\f' && c != '\v')
      return true;
  }
  return false;
}

enum { K_NONE, K_UP, K_DOWN, K_PGUP, K_PGDN, K_HOME, K_END, K_QUIT, K_OTHER,
       K_MODE_NEXT, K_MODE_PREV, K_INVERSE, K_STATUS };

#define VK_UP 153
#define VK_DOWN 152
#define VK_PGUP 146
#define VK_PGDN 148
#define VK_HOME 133
#define VK_END 135
#define VK_F1 159
#define VK_F2 160
#define VK_F3 161
#define VK_F9 167

static uint8_t g_shift;

static uint8_t classify(uint8_t ascii, uint8_t vkey) {
  switch (vkey) {
    case VK_UP: return K_UP;
    case VK_DOWN: return K_DOWN;
    case VK_PGUP: return K_PGUP;
    case VK_PGDN: return K_PGDN;
    case VK_HOME: return K_HOME;
    case VK_END: return K_END;
    case VK_F1: return g_shift ? K_MODE_PREV : K_MODE_NEXT;
    case VK_F2: return K_MODE_PREV;
    case VK_F3: return K_INVERSE;
    case VK_F9: return K_STATUS;
  }
  switch (ascii) {
    case 11: return K_UP;
    case 10: return K_DOWN;
    case 8: return K_PGUP;
    case 21: return K_PGDN;
    case ' ': return K_PGDN;
    case 'b': case 'B': return K_PGUP;
    case 'g': case 'h': return K_HOME;
    case 'G': case 'e': return K_END;
    case 'm': case 'M': return K_MODE_NEXT;
    case 'i': case 'I': return K_INVERSE;
    case 's': case 'S': return K_STATUS;
    case 'q': case 'Q': case 27: return K_QUIT;
    case 0: return K_NONE;
  }
  return K_OTHER;
}

static void next_action(uint8_t *out) {
  static struct keyboard_event_t pending[32];
  static uint8_t pend_n = 0, pend_i = 0;
  static bool esc_seen = false;
  static bool bracket_seen = false;
  static bool num_seen = false;
  static char numbuf[4];
  static uint8_t numlen = 0;

  for (;;) {
    if (pend_i >= pend_n) {
      pend_n = 0; pend_i = 0;
      struct keyboard_event_t e;
      while (pend_n < 32 && kbuf_poll_event(&e)) {
        if (e.isdown) pending[pend_n++] = e;
      }
      if (pend_n == 0) {
        if (bracket_seen) { bracket_seen = false; *out = K_OTHER; return; }
        if (esc_seen) {
          /* Give a terminal sequence a brief chance to arrive. */
          for (uint8_t w = 0; w < 8; w++) {
            delay(5);
            if (kbuf_poll_event(&e) && e.isdown) { pending[pend_n++] = e; break; }
          }
          if (pend_n == 0) { esc_seen = false; *out = K_QUIT; return; }
        } else {
          *out = K_NONE;
          return;
        }
      }
    }
    struct keyboard_event_t *e = &pending[pend_i++];
    uint8_t a = e->ascii;
    g_shift = (e->kmod & 0x02) ? 1 : 0;

    if (esc_seen) {
      esc_seen = false;
      if (a == '[' || a == 'O') { bracket_seen = true; numlen = 0; continue; }
      *out = K_QUIT;
      return;
    }

    if (bracket_seen) {
      if (a >= '0' && a <= '9') {
        num_seen = true;
        if (numlen < sizeof(numbuf) - 1) numbuf[numlen++] = (char)a;
        continue;
      }
      if (a == '~' && num_seen) {
        bracket_seen = false; num_seen = false;
        numbuf[numlen] = '\0';
        int code = atoi(numbuf);
        if (code == 1 || code == 7) *out = K_HOME;
        else if (code == 4 || code == 8) *out = K_END;
        else if (code == 5) *out = K_PGUP;
        else if (code == 6) *out = K_PGDN;
        else if (code == 13) *out = K_INVERSE;   /* F3 in most terminal emulators */
        else if (code == 20) *out = K_STATUS;    /* F9 */
        else *out = K_OTHER;
        return;
      }
      bracket_seen = false; num_seen = false;
      if (a == 'A') { *out = K_UP; return; }
      if (a == 'B') { *out = K_DOWN; return; }
      if (a == 'C') { *out = K_PGDN; return; }
      if (a == 'D') { *out = K_PGUP; return; }
      if (a == 'H') { *out = K_HOME; return; }
      if (a == 'F') { *out = K_END; return; }
      if (a == 'R') { *out = K_INVERSE; return; }     /* F3 (SS3) */
      *out = K_OTHER;
      return;
    }

    if (a == 27 && e->vkey == 0) { esc_seen = true; continue; }

    uint8_t act = classify(a, e->vkey);
    if (act == K_NONE) continue;
    *out = act;
    return;
  }
}

int main(int argc, char *argv[]) {
  get_screen_dims();
  vdp_cursor_enable(false);
  vdp_cls();

  const char *path = (argc > 1) ? argv[1] : NULL;

  if (path && (!strcmp(path, "-v") || !strcmp(path, "--version"))) {
    set_col(MD_BR_YELLOW);
    printf("mdview %s\n", MDVIEW_VERSION);
    set_col(MD_WHITE);
    vdp_cursor_enable(true);
    return 0;
  }

  if (!path) {
    set_col(MD_BR_YELLOW);
    printf("mdview %s - Markdown viewer for Agon\n\n", MDVIEW_VERSION);
    set_col(MD_WHITE);
    printf("Usage: mdview <file.md>\n\n");
    printf("Keys:\n");
    printf("  Arrow Up/Down    scroll one line\n");
    printf("  Page Up/Down     scroll one page\n");
    printf("  Home/End         top / bottom\n");
    printf("  F1 / F2          next / previous screen mode\n");
    printf("  F3               toggle black on white\n");
    printf("  F9               show / hide the status bar\n");
    printf("  q or Esc         quit\n");
    vdp_cursor_enable(true);
    return 1;
  }

  g_path = (char *)path;
  uint32_t len = 0;
  char *src = read_file(path, &len);

  if (!src) {
    set_col(MD_BR_RED);
    printf("Could not read file:\n%s\n", path);
    set_col(MD_WHITE);
    vdp_cursor_enable(true);
    return 1;
  }

  len = md_utf8_to_agon(src, len);

  if (len == 0) {
    set_col(MD_BR_YELLOW);
    printf("File is empty:\n%s\n", path);
    set_col(MD_WHITE);
    free(src);
    vdp_cursor_enable(true);
    return 1;
  }

  g_src = src;
  g_src_len = len;


  if (!has_visible_content(src, len)) {
    set_col(MD_BR_YELLOW);
    printf("Nothing to display in:\n%s\n", path);
    set_col(MD_WHITE);
    free(src);
    vdp_cursor_enable(true);
    return 1;
  }

  md_doc_init(&g_doc);

  /* Start in pretty mode. It needs mode 0 (640x480, 16 colours); F1 still
     cycles through the classic modes. If the VDP has no font API we fall back
     to whatever mode is already active. */
  kbuf_init(32);

  clear_fonts();
  vdp_mode(0);
  invalidate_text_state();
  g_mode_idx = PRETTY_MODE_IDX;
  g_pretty = true;
  enable_pretty();
  /* Detect once whether the font API is present. With an 8x16 font selected the
     row count halves; wait for MOS to record that. */
  settle_vdp(0);
  g_font_api = getsysvar_scrRows() < 45;
  if (g_font_api) {
    md_build(&g_doc, src, len, g_cols);
    md_expand_headings(&g_doc);
  } else {
    use_plain_font();
    g_pretty = false;
    g_mode_idx = 0;
    for (uint8_t i = 0; i < MODE_COUNT; i++) {
      if (g_modes[i] == getsysvar_scrMode()) { g_mode_idx = i; break; }
    }
    set_dims_for(g_modes[g_mode_idx], 8);
    install_glyphs();
    md_build(&g_doc, src, len, g_cols);
  }
  if (g_doc.line_count == 0) {
    kbuf_deinit();
    use_plain_font();
    clear_fonts();
    vdp_cls();
    set_col(MD_BR_YELLOW);
    printf("Nothing to display in:\n%s\n", path);
    set_col(MD_WHITE);
    free(src);
    vdp_cursor_enable(true);
    return 1;
  }
  uint16_t top = 0;
  set_col(ink(MD_WHITE));
  set_paper();
  vdp_cls();
  render(top);

  while (true) {
    uint8_t action = K_NONE;
    next_action(&action);
    if (action == K_NONE) { delay(2); continue; }

    if (action == K_QUIT) break;
    else if (action == K_UP) { if (top > 0) top--; }
    else if (action == K_DOWN) { top = clamp_top((uint16_t)(top + 1)); }
    else if (action == K_PGDN) { top = clamp_top((uint16_t)(top + g_body_rows)); }
    else if (action == K_PGUP) { top = top > g_body_rows ? (uint16_t)(top - g_body_rows) : 0; }
    else if (action == K_HOME) { top = 0; }
    else if (action == K_END) { top = clamp_top(0xFFFF); }
    else if (action == K_INVERSE) {
      g_inverse = !g_inverse;
      set_col(ink(MD_WHITE));
      set_paper();
      vdp_cls();
      render(top);
      continue;
    }
    else if (action == K_STATUS) {
      g_show_status = !g_show_status;
      layout();
      top = clamp_top(top);
      vdp_cls();
      render(top);
      continue;
    }
    else if (action == K_OTHER) continue;
    else if (action == K_MODE_NEXT || action == K_MODE_PREV) {
      /* Stay at the same spot in the document after re-wrapping. */
      uint32_t anchor = line_anchor(top);
      uint8_t idx = g_mode_idx;
      if (action == K_MODE_NEXT) idx = (uint8_t)((idx + 1) % MODE_COUNT);
      else idx = (uint8_t)((idx + MODE_COUNT - 1) % MODE_COUNT);
      apply_mode(idx, &top);
      top = find_line(anchor);
      render(top);
      continue;
    }

    render(top);
  }

  kbuf_deinit();
  use_plain_font();
  clear_fonts();
  set_col(MD_WHITE);
  vdp_set_text_bg_colour(MD_BLACK);
  vdp_cls();
  vdp_cursor_enable(true);
  return 0;
}
