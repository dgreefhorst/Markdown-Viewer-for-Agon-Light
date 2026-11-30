#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <agon/mos.h>
#include <agon/vdp.h>
#include <agon/timer.h>
#include <agon/keyboard.h>
#include "markdown.h"

#define MAX_FILE_SIZE (110000u)

/* Text modes worth cycling through. */
static const uint8_t g_modes[] = { 0, 3 };
#define MODE_COUNT (sizeof(g_modes) / sizeof(g_modes[0]))

static uint8_t g_cols;
static uint8_t g_rows;
static uint8_t g_body_rows;
static uint8_t g_status_row;
static uint8_t g_mode_idx;
static char g_title[80];
static char *g_path;
static MdDoc g_doc;

static void get_screen_dims(void) {
  uint8_t cols = getsysvar_scrCols();
  uint8_t rows = getsysvar_scrRows();
  if (cols < 20 || cols == 0xFF) cols = 80;
  if (rows < 8 || rows == 0xFF) rows = 25;
  g_cols = (uint8_t)(cols - 1);
  g_rows = rows;
  g_body_rows = (uint8_t)(rows - 2);
  g_status_row = (uint8_t)(rows - 1);
}

static void set_col(uint8_t c) {
  vdp_set_text_colour(c);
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

static void draw_header(void);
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
    if (r->off > anchor) break;
    best = i;
  }
  return clamp_top(best);
}

static void apply_mode(uint8_t idx, uint16_t *top) {
  g_mode_idx = idx;
  vdp_mode(g_modes[idx]);
  vdp_get_scr_dims(true);
  get_screen_dims();

  install_glyphs();
  md_build(&g_doc, g_src, g_src_len, g_cols);
  *top = 0;
  vdp_cls();
  draw_header();
}

static void draw_header(void) {
  set_col(MD_BLACK);
  vdp_set_text_bg_colour(MD_BR_WHITE);
  vdp_cursor_tab(0, 0);
  char line[96];
  snprintf(line, sizeof(line), " %s ", g_title);
  uint8_t len = (uint8_t)strlen(line);
  if (len > g_cols) len = g_cols;
  for (uint8_t i = 0; i < g_cols; i++) putch(i < len ? line[i] : ' ');
  set_col(MD_WHITE);
  vdp_set_text_bg_colour(MD_BLACK);
}

static void draw_status(uint16_t top, uint16_t total) {
  set_col(MD_BLACK);
  vdp_set_text_bg_colour(MD_BR_CYAN);
  vdp_cursor_tab(0, g_status_row);
  uint16_t end = (uint16_t)(top + g_body_rows);
  if (end > total) end = total;
  char line[96];
  if (g_cols >= 30) {
    snprintf(line, sizeof(line), " %u-%u/%u  F1 mode:%u  q ",
             (unsigned)top + 1, (unsigned)end, (unsigned)total,
             (unsigned)g_modes[g_mode_idx]);
  } else {
    snprintf(line, sizeof(line), " %u/%u F1:%u ",
             (unsigned)(top + 1), (unsigned)total, (unsigned)g_modes[g_mode_idx]);
  }
  uint8_t len = (uint8_t)strlen(line);
  if (len > g_cols) len = g_cols;
  for (uint8_t i = 0; i < g_cols; i++) putch(i < len ? line[i] : ' ');
  set_col(MD_WHITE);
  vdp_set_text_bg_colour(MD_BLACK);
}

static void render_lines(uint16_t top) {
  uint16_t total = g_doc.line_count;
  for (uint8_t row = 0; row < g_body_rows; row++) {
    uint16_t li = (uint16_t)(top + row);
    vdp_cursor_tab(0, (uint8_t)(row + 1));
    if (li >= total) {
      set_col(MD_WHITE);
      for (uint8_t i = 0; i < g_cols; i++) putch(' ');
      continue;
    }
    MdLine *l = &g_doc.lines[li];
    uint16_t used = 0;
    for (uint16_t r = 0; r < l->count; r++) {
      MdRun *run = &g_doc.runs[l->first + r];
      set_col(run->colour);
      for (uint16_t k = 0; k < run->len; k++) {
        putch(g_doc.text[run->off + k]);
        used++;
      }
    }
    set_col(MD_WHITE);
    while (used < g_cols) { putch(' '); used++; }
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

static void copy_title(const char *path) {
  const char *base = path;
  for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
  uint8_t n = 0;
  while (base[n] && n < 24) { g_title[n] = base[n]; n++; }
  if (base[n] && n >= 24) {
    g_title[21] = '.'; g_title[22] = '.'; g_title[23] = '.';
    n = 24;
  }
  g_title[n] = '\0';
}

static uint16_t clamp_top(uint16_t top) {
  if (g_doc.line_count <= g_body_rows) return 0;
  uint16_t max_top = (uint16_t)(g_doc.line_count - g_body_rows);
  return top > max_top ? max_top : top;
}

enum { K_NONE, K_UP, K_DOWN, K_PGUP, K_PGDN, K_HOME, K_END, K_QUIT, K_OTHER,
       K_MODE_NEXT, K_MODE_PREV };

#define VK_UP 153
#define VK_DOWN 152
#define VK_PGUP 146
#define VK_PGDN 148
#define VK_HOME 133
#define VK_END 135
#define VK_F1 159
#define VK_F2 160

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

  if (!path) {
    set_col(MD_BR_YELLOW);
    printf("mdview - Markdown viewer for Agon\n\n");
    set_col(MD_WHITE);
    printf("Usage: mdview <file.md>\n\n");
    printf("Keys:\n");
    printf("  Arrow Up/Down    scroll one line\n");
    printf("  Page Up/Down     scroll one page\n");
    printf("  Home/End         top / bottom\n");
    printf("  F1 / F2          next / previous screen mode\n");
    printf("  q or Esc         quit\n");
    vdp_cursor_enable(true);
    return 1;
  }

  copy_title(path);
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


  md_doc_init(&g_doc);
  md_build(&g_doc, src, len, g_cols);

  if (g_doc.line_count == 0) {
    set_col(MD_BR_YELLOW);
    printf("Nothing to display in:\n%s\n", path);
    set_col(MD_WHITE);
    free(src);
    vdp_cursor_enable(true);
    return 1;
  }

  g_mode_idx = 0;
  for (uint8_t i = 0; i < MODE_COUNT; i++) {
    if (g_modes[i] == getsysvar_scrMode()) { g_mode_idx = i; break; }
  }

  kbuf_init(32);

  install_glyphs();
  uint16_t top = 0;
  vdp_cls();
  draw_header();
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
  set_col(MD_WHITE);
  vdp_set_text_bg_colour(MD_BLACK);
  vdp_cls();
  vdp_cursor_enable(true);
  return 0;
}
