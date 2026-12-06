#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "markdown.h"

#define TCAP 4096
#define TOKMAX 1024

static char g_text[MD_TEXT_CAP];
static MdRun g_runs[MD_MAX_RUNS];
static MdLine g_lines[MD_MAX_LINES];

static char tch[TCAP];
static uint8_t tcol[TCAP];
static uint16_t tlen;

typedef struct { uint16_t s; uint16_t e; bool sp; } Tok;
static Tok toks[TOKMAX];

static void t_reset(void) { tlen = 0; }

static void emit_c(char c, uint8_t col) {
  if (tlen >= TCAP) return;
  tch[tlen] = c;
  tcol[tlen] = col;
  tlen++;
}

static void emit_n(const char *s, uint32_t n, uint8_t col) {
  for (uint32_t i = 0; i < n; i++) {
    emit_c(s[i] == '\t' ? ' ' : s[i], col);
  }
}

static void push_char(MdDoc *d, char c, uint8_t col) {
  if (d->text_len >= MD_TEXT_CAP) { d->truncated = true; return; }
  uint32_t off = d->text_len;
  d->text[off] = c;
  d->text_len++;
  uint8_t st = (uint8_t)(col >> 5);
  col &= 0x1F;
  if (!d->break_run && d->run_count > 0) {
    MdRun *r = &d->runs[d->run_count - 1];
    if (r->colour == col && r->style == st && (r->off + r->len) == off && r->len < 65535) {
      r->len++;
      return;
    }
  }
  if (d->run_count >= MD_MAX_RUNS) { d->truncated = true; return; }
  MdRun *r = &d->runs[d->run_count++];
  r->off = off;
  r->len = 1;
  r->colour = col;
  r->style = st;
  d->break_run = false;
}

static void emit_blank(MdDoc *d) {
  if (d->line_count >= MD_MAX_LINES) { d->truncated = true; return; }
  MdLine *l = &g_lines[d->line_count];
  l->first = d->run_count;
  l->count = 0;
  l->indent = 0;
  l->heading = 0;
  d->line_count++;
  d->break_run = true;
}

static void open_line(MdDoc *d, uint8_t indent, uint8_t icol) {
  if (d->line_count >= MD_MAX_LINES) { d->truncated = true; return; }
  MdLine *l = &g_lines[d->line_count];
  l->first = d->run_count;
  l->count = 0;
  l->indent = indent;
  l->heading = 0;
  d->break_run = true;
  for (uint8_t i = 0; i < indent; i++) push_char(d, ' ', icol);
}

static void close_line(MdDoc *d) {
  if (d->line_count >= MD_MAX_LINES) return;
  MdLine *l = &g_lines[d->line_count];
  l->count = (uint16_t)(d->run_count - l->first);
  d->line_count++;
  d->break_run = true;
}

static void wrap_emit(MdDoc *d, uint8_t indent, uint8_t icol) {
  if (d->line_count + 4 >= MD_MAX_LINES) { d->truncated = true; return; }
  if (indent >= d->width) indent = d->width / 2;
  if (tlen == 0) { emit_blank(d); return; }

  uint16_t nt = 0;
  uint32_t i = 0;
  while (i < tlen) {
    if (tch[i] == ' ') {
      toks[nt].s = (uint16_t)i; toks[nt].e = (uint16_t)(i + 1); toks[nt].sp = true;
      i++; nt++;
    } else {
      uint32_t st = i;
      while (i < tlen && tch[i] != ' ') i++;
      toks[nt].s = (uint16_t)st; toks[nt].e = (uint16_t)i; toks[nt].sp = false;
      nt++;
    }
    if (nt >= TOKMAX) { d->truncated = true; break; }
  }

  bool open = false, content = false, pending = false;
  uint16_t col = 0;

  for (uint16_t t = 0; t < nt; t++) {
    if (toks[t].sp) {
      if (open && content) pending = true;
      continue;
    }
    uint32_t wlen = (uint32_t)(toks[t].e - toks[t].s);

    if (!open) {
      open_line(d, indent, icol);
      open = true; col = indent; content = false;
      pending = false;
    } else if (pending) {
      if ((uint16_t)(col + 1 + wlen) <= d->width) {
        uint8_t sc = tcol[toks[t].s];
        push_char(d, ' ', sc);
        col++;
      } else {
        close_line(d);
        open_line(d, indent, icol);
        col = indent;
      }
      pending = false;
    }

    uint32_t k = 0;
    while (k < wlen) {
      uint16_t room = (uint16_t)(d->width - col);
      if (room == 0) {
        close_line(d);
        open_line(d, indent, icol);
        col = indent;
        room = (uint16_t)(d->width - col);
        if (room == 0) break;
      }
      uint32_t take = wlen - k;
      if (take > room) take = room;
      for (uint32_t m = 0; m < take; m++) {
        uint16_t idx = (uint16_t)(toks[t].s + k + m);
        push_char(d, tch[idx], tcol[idx]);
      }
      k += take;
      col = (uint16_t)(col + take);
      content = true;
      if (k < wlen) {
        close_line(d);
        open_line(d, indent, icol);
        col = indent;
      }
    }
  }
  if (open) close_line(d);
}

static void parse_inline(const char *s, uint32_t n, uint8_t base);

static void inline_code(const char *s, uint32_t n) {
  emit_n(s, n, MD_BR_GREEN);
}

static bool is_space(char c) { return c == ' ' || c == '\t'; }

static bool is_blank(const char *s, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) if (!is_space(s[i])) return false;
  return true;
}

static bool is_hr(const char *s, uint32_t n) {
  char mark = 0;
  uint32_t count = 0;
  for (uint32_t i = 0; i < n; i++) {
    char c = s[i];
    if (is_space(c)) continue;
    if (c != '-' && c != '*' && c != '_') return false;
    if (mark == 0) mark = c;
    else if (c != mark) return false;
    count++;
  }
  return count >= 3;
}

static bool is_table_sep(const char *s, uint32_t n) {
  bool pipe = false, dash = false;
  for (uint32_t i = 0; i < n; i++) {
    char c = s[i];
    if (c == '|') pipe = true;
    else if (c == '-') dash = true;
    else if (c != ':' && !is_space(c)) return false;
  }
  return pipe && dash;
}

static uint8_t heading_colour(uint32_t level) {
  switch (level) {
    case 1: return MD_BR_YELLOW;
    case 2: return MD_BR_CYAN;
    case 3: return MD_BR_GREEN;
    case 4: return MD_BR_MAGENTA;
    default: return MD_BR_WHITE;
  }
}

static bool starts_with(const char *s, uint32_t n, const char *lit, uint32_t l) {
  if (n < l) return false;
  return strncmp(s, lit, l) == 0;
}

static void parse_inline(const char *s, uint32_t n, uint8_t base) {
  uint32_t i = 0;
  while (i < n) {
    char c = s[i];

    if (c == '\\' && i + 1 < n) { emit_c(s[i + 1], base); i += 2; continue; }

    if (c == '`') {
      uint32_t j = i + 1;
      while (j < n && s[j] != '`') j++;
      if (j < n) { inline_code(s + i + 1, j - i - 1); i = j + 1; continue; }
      emit_c('`', base); i++; continue;
    }

    if (c == '~' && i + 1 < n && s[i + 1] == '~') {
      uint32_t j = i + 2;
      while (j + 1 < n && !(s[j] == '~' && s[j + 1] == '~')) j++;
      if (j + 1 < n) { parse_inline(s + i + 2, j - (i + 2), base); i = j + 2; continue; }
      emit_c('~', base); i++; continue;
    }

    if (c == '*' || c == '_') {
      if (i + 1 < n && s[i + 1] == c) {
        uint32_t j = i + 2;
        bool found = false;
        while (j + 1 < n) {
          if (s[j] == c && s[j + 1] == c) { found = true; break; }
          j++;
        }
        if (found) {
          parse_inline(s + i + 2, j - (i + 2), MD_BR_YELLOW);
          i = j + 2; continue;
        }
      } else {
        uint32_t j = i + 1;
        bool found = false;
        while (j < n) {
          if (s[j] == c) { found = true; break; }
          j++;
        }
        if (found && j > i + 1) {
          parse_inline(s + i + 1, j - (i + 1), MD_BR_CYAN | (MD_STYLE_ITAL << 5));
          i = j + 1; continue;
        }
      }
      emit_c(c, base); i++; continue;
    }

    if (c == '!' && i + 1 < n && s[i + 1] == '[') {
      uint32_t j = i + 2;
      while (j < n && s[j] != ']') j++;
      if (j < n) {
        emit_c('[', MD_BR_MAGENTA);
        emit_n(s + i + 2, j - (i + 2), MD_BR_MAGENTA);
        emit_c(']', MD_BR_MAGENTA);
        if (j + 1 < n && s[j + 1] == '(') {
          uint32_t k = j + 2;
          while (k < n && s[k] != ')') k++;
          i = (k < n) ? k + 1 : j + 1;
        } else {
          i = j + 1;
        }
        continue;
      }
    }

    if (c == '[') {
      uint32_t j = i + 1;
      while (j < n && s[j] != ']') j++;
      if (j < n && j + 1 < n && s[j + 1] == '(') {
        uint32_t k = j + 2;
        while (k < n && s[k] != ')') k++;
        if (k < n) {
          parse_inline(s + i + 1, j - (i + 1), MD_BR_BLUE);
          i = k + 1; continue;
        }
      }
      emit_c('[', base); i++; continue;
    }

    if (c == '<') {
      uint32_t j = i + 1;
      while (j < n && s[j] != '>') j++;
      if (j < n) { i = j + 1; continue; }
      emit_c('<', base); i++; continue;
    }

    if (c == '&') {
      if (starts_with(s + i, n - i, "&amp;", 5)) { emit_c('&', base); i += 5; continue; }
      if (starts_with(s + i, n - i, "&lt;", 4)) { emit_c('<', base); i += 4; continue; }
      if (starts_with(s + i, n - i, "&gt;", 4)) { emit_c('>', base); i += 4; continue; }
      if (starts_with(s + i, n - i, "&quot;", 6)) { emit_c('"', base); i += 6; continue; }
      if (starts_with(s + i, n - i, "&apos;", 6)) { emit_c('\'', base); i += 6; continue; }
      if (starts_with(s + i, n - i, "&nbsp;", 6)) { emit_c(' ', base); i += 6; continue; }
      emit_c('&', base); i++; continue;
    }

    emit_c(c, base);
    i++;
  }
}

static void block(MdDoc *d, const char *line, uint32_t n,
                  bool *in_fence, char *fence_ch, bool *last_blank) {
  uint32_t lead = 0;
  while (lead < n && line[lead] == ' ') lead++;
  const char *rest = line + lead;
  uint32_t rn = n - lead;

  if (*in_fence) {
    if (rn >= 3 && (rest[0] == '`' || rest[0] == '~')) {
      uint32_t k = 0;
      while (k < rn && rest[k] == *fence_ch) k++;
      if (k >= 3) { *in_fence = false; return; }
    }
    t_reset();
    emit_n(line, n, MD_BR_GREEN);
    wrap_emit(d, 2, MD_BR_GREEN);
    return;
  }

  if (rn >= 3 && (rest[0] == '`' || rest[0] == '~')) {
    uint32_t k = 0;
    while (k < rn && rest[k] == rest[0]) k++;
    if (k >= 3) { *in_fence = true; *fence_ch = rest[0]; return; }
  }

  if (is_blank(rest, rn)) {
    if (!*last_blank) { emit_blank(d); *last_blank = true; }
    return;
  }
  *last_blank = false;

  if (rest[0] == '#') {
    uint32_t h = 0;
    while (h < rn && rest[h] == '#') h++;
    if (h <= 6 && (h == rn || rest[h] == ' ')) {
      uint32_t s = h;
      while (s < rn && rest[s] == ' ') s++;
      uint32_t e = rn;
      while (e > s && (rest[e - 1] == '#' || rest[e - 1] == ' ')) e--;
      uint8_t col = heading_colour(h);
      t_reset();
      parse_inline(rest + s, e - s, col);
      uint16_t before = d->line_count;
      wrap_emit(d, 0, col);
      for (uint16_t k = before; k < d->line_count; k++) g_lines[k].heading = 1;
      return;
    }
  }

  if (is_hr(rest, rn)) {
    t_reset();
    for (uint8_t w = 0; w < d->width; w++) emit_c('-', MD_BR_BLACK);
    wrap_emit(d, 0, MD_BR_BLACK);
    return;
  }

  if (is_table_sep(rest, rn)) return;

  if (rest[0] == '>') {
    uint32_t q = 0;
    uint32_t ind = (uint8_t)(lead + 2);
    while (q < rn && rest[q] == '>') {
      q++;
      if (q < rn && rest[q] == ' ') q++;
      ind += 2;
    }
    t_reset();
    parse_inline(rest + q, rn - q, MD_BR_CYAN);
    wrap_emit(d, (uint8_t)ind, MD_BR_CYAN);
    return;
  }

  bool is_list = false;
  uint32_t li = 0;
  bool bullet = false;
  if ((rest[0] == '-' || rest[0] == '*' || rest[0] == '+') && rn >= 2 && rest[1] == ' ') {
    is_list = true;
    bullet = true;
    li = 2;
  } else {
    uint32_t dg = 0;
    while (dg < rn && rest[dg] >= '0' && rest[dg] <= '9') dg++;
    if (dg > 0 && dg < rn && (rest[dg] == '.' || rest[dg] == ')') && dg + 1 < rn && rest[dg + 1] == ' ') {
      is_list = true;
      li = dg + 2;
    }
  }

  if (is_list) {
    t_reset();
    if (bullet) {
      emit_c('-', MD_BR_YELLOW);
      emit_c(' ', MD_BR_YELLOW);
    } else {
      for (uint32_t z = 0; z < li; z++) emit_c(rest[z], MD_BR_YELLOW);
    }
    parse_inline(rest + li, rn - li, MD_BR_WHITE);
    wrap_emit(d, (uint8_t)(lead + 2), MD_BR_WHITE);
    return;
  }

  t_reset();
  parse_inline(rest, rn, MD_BR_WHITE);
  wrap_emit(d, (uint8_t)lead, MD_BR_WHITE);
}

#define MD_TABLE_MAX_COLS 6
#define MD_CELL_MAX 96

typedef struct { const char *s; uint32_t n; } Cell;

/* Split a table row into trimmed cells on '|'. Outer pipes are ignored. */
static uint8_t split_cells(const char *line, uint32_t n, Cell *out) {
  uint32_t start = 0;
  uint8_t count = 0;
  uint32_t i = 0;
  while (i <= n) {
    if (i == n || line[i] == '|') {
      uint32_t s = start, e = i;
      while (s < e && (line[s] == ' ' || line[s] == '\t')) s++;
      while (e > s && (line[e - 1] == ' ' || line[e - 1] == '\t')) e--;
      bool edge_empty = (s == e);
      bool outer = (start == 0 || i == n);
      if (!(outer && edge_empty) && count < MD_TABLE_MAX_COLS) {
        out[count].s = line + s;
        out[count].n = e - s;
        count++;
      }
      start = i + 1;
    }
    i++;
  }
  return count;
}

/* Render one cell into the temp buffer (plain chars + colours). */
static uint16_t cell_render(const Cell *c, uint8_t colour) {
  t_reset();
  parse_inline(c->s, c->n, colour);
  return tlen;
}

static bool line_has_pipe(const char *s, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) if (s[i] == '|') return true;
  return false;
}

static void begin_line(MdDoc *d) {
  if (d->line_count >= MD_MAX_LINES) { d->truncated = true; return; }
  MdLine *l = &g_lines[d->line_count];
  l->first = d->run_count;
  l->count = 0;
  l->indent = 0;
  l->heading = 0;
  d->break_run = true;
}

static uint16_t table_width(uint8_t nc, const uint16_t *w) {
  uint16_t total = (uint16_t)nc + 1;
  for (uint8_t k = 0; k < nc; k++) total += w[k] + 2;
  return total;
}

static void table_h(MdDoc *d, uint8_t l, uint8_t r, uint16_t width) {
  begin_line(d);
  push_char(d, l, MD_BR_WHITE);
  for (uint16_t k = 0; k + 2 < width; k++) push_char(d, MD_BOX_H, MD_BR_WHITE);
  push_char(d, r, MD_BR_WHITE);
  close_line(d);
}

static void table_body(MdDoc *d, const Cell *cells, uint8_t ncell, uint8_t nc,
                       const uint16_t *w, const uint8_t *align, bool header) {
  uint8_t colour = header ? MD_BR_YELLOW : MD_BR_WHITE;
  begin_line(d);
  push_char(d, MD_BOX_V, MD_BR_WHITE);
  for (uint8_t k = 0; k < nc; k++) {
    uint16_t len = 0;
    if (k < ncell) len = cell_render(&cells[k], colour);
    if (len > w[k]) len = w[k];
    uint16_t pad = (uint16_t)(w[k] - len);
    uint16_t left = 0, right = pad;
    if (align[k] == 'r') { left = pad; right = 0; }
    else if (align[k] == 'c') { left = (uint16_t)(pad / 2); right = (uint16_t)(pad - left); }
    /* Padding carries the border colour, not a separate one, so the frame and
       the gaps around a cell become a single run instead of one run per cell.
       A table row otherwise costs ~20 VDU colour switches. */
    push_char(d, ' ', MD_BR_WHITE);
    for (uint16_t z = 0; z < left; z++) push_char(d, ' ', MD_BR_WHITE);
    for (uint16_t z = 0; z < len; z++) push_char(d, tch[z], tcol[z]);
    for (uint16_t z = 0; z < right; z++) push_char(d, ' ', MD_BR_WHITE);
    push_char(d, ' ', MD_BR_WHITE);
    push_char(d, MD_BOX_V, MD_BR_WHITE);
  }
  close_line(d);
}

void md_doc_init(MdDoc *doc) {
  doc->text = g_text;
  doc->runs = g_runs;
  doc->lines = g_lines;
  doc->text_len = 0;
  doc->run_count = 0;
  doc->line_count = 0;
  doc->width = 80;
  doc->truncated = false;
  doc->break_run = true;
}

/* Returns the next line (start, length) after the one ending at `next`. */
static uint32_t line_end(const char *src, uint32_t len, uint32_t start) {
  uint32_t j = start;
  while (j < len && src[j] != '\n') j++;
  return j;
}

static uint32_t trimmed_len(const char *src, uint32_t start, uint32_t end) {
  uint32_t e = end;
  if (e > start && src[e - 1] == '\r') e--;
  return e - start;
}

void md_build(MdDoc *doc, char *src, uint32_t len, uint8_t width) {
  if (width < 8) width = 8;
  doc->width = width;
  doc->text_len = 0;
  doc->run_count = 0;
  doc->line_count = 0;
  doc->truncated = false;
  doc->break_run = true;
  bool in_fence = false;
  char fence_ch = 0;
  bool last_blank = true;

  uint32_t i = 0;
  while (i < len) {
    uint32_t j = line_end(src, len, i);
    uint32_t n = trimmed_len(src, i, j);
    const char *line = src + i;

    if (!in_fence && line_has_pipe(line, n)) {
      uint32_t ni = (j < len) ? j + 1 : len;
      uint32_t nj = (ni < len) ? line_end(src, len, ni) : ni;
      uint32_t nn = (ni < len) ? trimmed_len(src, ni, nj) : 0;
      const char *nline = src + ni;

      if (nn > 0 && is_table_sep(nline, nn)) {
        Cell hc[MD_TABLE_MAX_COLS], dc[MD_TABLE_MAX_COLS];
        uint8_t hcount = split_cells(line, n, hc);
        uint8_t scount = split_cells(nline, nn, dc);
        uint8_t nc = hcount > scount ? hcount : scount;
        if (nc == 0) nc = 1;

        uint16_t w[MD_TABLE_MAX_COLS];
        uint8_t align[MD_TABLE_MAX_COLS];
        for (uint8_t k = 0; k < MD_TABLE_MAX_COLS; k++) { w[k] = 0; align[k] = 'l'; }

        for (uint8_t k = 0; k < hcount; k++) {
          w[k] = cell_render(&hc[k], MD_BR_YELLOW);
        }
        for (uint8_t k = 0; k < scount; k++) {
          const char *s = dc[k].s;
          uint32_t sn = dc[k].n;
          if (sn == 0) continue;
          bool l = (s[0] == ':');
          bool r = (s[sn - 1] == ':');
          if (l && r) align[k] = 'c';
          else if (r) align[k] = 'r';
        }

        /* First pass over the body: widen each column from its content. Every
           row is measured, so the grid is right for tables of any length. */
        uint32_t body = (nj < len) ? nj + 1 : len;
        uint32_t ix = body;
        Cell rc[MD_TABLE_MAX_COLS];
        while (ix < len) {
          uint32_t jx = line_end(src, len, ix);
          uint32_t nx = trimmed_len(src, ix, jx);
          const char *lx = src + ix;
          if (nx == 0 || !line_has_pipe(lx, nx) || is_table_sep(lx, nx)) break;
          uint8_t cn = split_cells(lx, nx, rc);
          for (uint8_t k = 0; k < cn && k < nc; k++) {
            uint16_t cl = cell_render(&rc[k], MD_BR_WHITE);
            if (cl > w[k]) w[k] = cl;
          }
          ix = (jx < len) ? jx + 1 : len;
        }
        uint32_t body_end = ix;

        /* Fit the grid to the screen width. Shrink the widest columns first so
           natural column widths are preserved as much as possible. */
        {
          uint32_t borders = (uint32_t)nc + 1;              /* | ... | */
          uint32_t padding = (uint32_t)nc * 2;              /* one space each side */
          uint32_t budget = (doc->width > borders + padding)
                                ? doc->width - borders - padding : 0;
          uint32_t sum = 0;
          for (uint8_t k = 0; k < nc; k++) sum += w[k];
          while (sum > budget) {
            uint8_t widest = 0;
            for (uint8_t k = 0; k < nc; k++) if (w[k] > w[widest]) widest = k;
            if (w[widest] <= 1) break;
            w[widest]--;
            sum--;
          }
        }

        uint16_t tw = table_width(nc, w);
        table_h(doc, MD_BOX_TL, MD_BOX_TR, tw);
        table_body(doc, hc, hcount, nc, w, align, true);
        /* Second pass: draw each row with its own cells, so a row with fewer
           cells leaves the remaining columns empty instead of reusing the
           previous row's text. */
        ix = body;
        while (ix < body_end) {
          uint32_t jx = line_end(src, len, ix);
          uint32_t nx = trimmed_len(src, ix, jx);
          uint8_t cn = split_cells(src + ix, nx, rc);
          table_h(doc, MD_BOX_LT, MD_BOX_RT, tw);
          table_body(doc, rc, cn, nc, w, align, false);
          ix = (jx < len) ? jx + 1 : len;
        }
        table_h(doc, MD_BOX_BL, MD_BOX_BR, tw);

        last_blank = false;
        i = ix;
        continue;
      }
    }

    block(doc, line, n, &in_fence, &fence_ch, &last_blank);
    i = (j < len) ? j + 1 : len;
  }
}

uint16_t md_expand_headings(MdDoc *doc) {
  uint32_t extra_runs = 0;
  uint16_t headings = 0;
  for (uint16_t i = 0; i < doc->line_count; i++) {
    MdLine *l = &g_lines[i];
    if (l->heading == 1 && l->count > 0) {
      extra_runs += l->count;
      headings++;
    }
  }
  if (headings == 0) return 0;
  if ((uint32_t)doc->run_count + extra_runs > MD_MAX_RUNS) return 0;
  if ((uint32_t)doc->line_count + headings > MD_MAX_LINES) return 0;

  /* Walk backwards so inserting a line after index i never disturbs lines we
     still have to process. The bottom-half runs are appended at the end of the
     run array, so existing run offsets stay valid while lines are shifted. */
  for (uint16_t i = doc->line_count; i-- > 0;) {
    MdLine *l = &g_lines[i];
    if (l->heading != 1 || l->count == 0) continue;

    uint16_t base = (uint16_t)doc->run_count;
    for (uint16_t k = 0; k < l->count; k++) {
      MdRun *src = &g_runs[l->first + k];
      MdRun *dst = &g_runs[doc->run_count++];
      dst->off = src->off;
      dst->len = src->len;
      dst->colour = src->colour;
      dst->style = MD_STYLE_HEAD_B;
      src->style = MD_STYLE_HEAD_T;
    }

    for (uint16_t j = doc->line_count; j > i + 1; j--) g_lines[j] = g_lines[j - 1];
    MdLine *bottom = &g_lines[i + 1];
    bottom->first = base;
    bottom->count = l->count;
    bottom->indent = l->indent;
    bottom->heading = 2;
    doc->line_count++;
  }
  return headings;
}

static const char *utf8_latin1(const char *s, char *out, uint8_t *outlen) {
  uint8_t c = (uint8_t)s[0];
  *outlen = 1;
  out[0] = '?';
  if (c < 0x80) { out[0] = (char)c; return s + 1; }

  uint32_t cp = 0;
  uint8_t n = 1;
  if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
  else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
  else return s + 1;

  for (uint8_t k = 1; k < n; k++) {
    if ((s[k] & 0xC0) != 0x80) return s + 1;
    cp = (cp << 6) | (s[k] & 0x3F);
  }

  if (cp >= 0xA0 && cp <= 0xFF) { out[0] = (char)cp; return s + n; }

  switch (cp) {
    case 0x00A0: out[0] = ' '; break;
    case 0x2013: out[0] = '-'; break;
    case 0x2014: out[0] = '-'; break;
    case 0x2018: case 0x2019: out[0] = '\''; break;
    case 0x201C: case 0x201D: out[0] = '"'; break;
    case 0x2022: out[0] = 0xB7; break;                /* bullet -> middle dot */
    case 0x25CF: out[0] = 0xB7; break;
    case 0x2026: out[0] = '.'; out[1] = '.'; out[2] = '.'; *outlen = 3; break;
    case 0x20AC: out[0] = 'E'; break;                 /* euro */
    case 0x2192: out[0] = '>'; break;
    case 0x2190: out[0] = '<'; break;
    case 0x2191: out[0] = '^'; break;
    case 0x2193: out[0] = 'v'; break;
    case 0x0160: out[0] = 'S'; break;
    case 0x0161: out[0] = 's'; break;
    case 0x017D: out[0] = 'Z'; break;
    case 0x017E: out[0] = 'z'; break;
    case 0x0178: out[0] = 'Y'; break;
    case 0x0132: out[0] = 'I'; out[1] = 'J'; *outlen = 2; break;
    case 0x0133: out[0] = 'i'; out[1] = 'j'; *outlen = 2; break;
    case 0x0152: out[0] = 'O'; out[1] = 'E'; *outlen = 2; break;
    case 0x0153: out[0] = 'o'; out[1] = 'e'; *outlen = 2; break;
    default: out[0] = '?'; break;
  }
  return s + n;
}

uint32_t md_utf8_to_agon(char *buf, uint32_t len) {
  uint32_t r = 0, w = 0;
  while (r < len) {
    char tmp[3];
    uint8_t n = 1;
    const char *next = utf8_latin1(buf + r, tmp, &n);
    uint32_t adv = (uint32_t)(next - (buf + r));
    if (adv == 0) adv = 1;
    for (uint8_t k = 0; k < n; k++) buf[w++] = tmp[k];
    r += adv;
  }
  return w;
}
