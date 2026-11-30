#ifndef MDVIEW_MARKDOWN_H
#define MDVIEW_MARKDOWN_H

#include <stdint.h>
#include <stdbool.h>

#define MD_TEXT_CAP 100000
#define MD_MAX_LINES 8000
#define MD_MAX_RUNS 12000
#define MD_WORD_MAX 240

enum {
  MD_BLACK = 0,
  MD_RED,
  MD_GREEN,
  MD_YELLOW,
  MD_BLUE,
  MD_MAGENTA,
  MD_CYAN,
  MD_WHITE,
  MD_BR_BLACK,
  MD_BR_RED,
  MD_BR_GREEN,
  MD_BR_YELLOW,
  MD_BR_BLUE,
  MD_BR_MAGENTA,
  MD_BR_CYAN,
  MD_BR_WHITE
};

/* Glyph style selects which VDP font a run is drawn with. Only the "pretty"
   screen mode uses anything other than MD_STYLE_BODY; classic modes ignore
   the field and render with the system font. Bold is not a glyph style: it is
   shown as bright white body text. */
#define MD_STYLE_BODY   0
#define MD_STYLE_ITAL   1
#define MD_STYLE_HEAD_T 2
#define MD_STYLE_HEAD_B 3

typedef struct {
  uint32_t off;
  uint16_t len;
  uint8_t colour;
  uint8_t style;
} MdRun;

typedef struct {
  uint16_t first;
  uint16_t count;
  uint8_t indent;
  uint8_t heading;
} MdLine;

typedef struct {
  uint8_t ch;
  uint8_t rows[8];
} MdBorderGlyph;

/* Box-drawing glyphs for tables. These byte values never appear in converted
   document text, so redefining them in the VDP font cannot clash with content. */
#define MD_BOX_H  0x80
#define MD_BOX_V  0x81
#define MD_BOX_TL 0x82
#define MD_BOX_TR 0x83
#define MD_BOX_BL 0x84
#define MD_BOX_BR 0x85
#define MD_BOX_LT 0x86
#define MD_BOX_RT 0x87

typedef struct {
  char *text;
  uint32_t text_len;
  MdRun *runs;
  uint16_t run_count;
  MdLine *lines;
  uint16_t line_count;
  uint8_t width;
  bool truncated;
  bool break_run;
} MdDoc;

void md_doc_init(MdDoc *doc);
void md_build(MdDoc *doc, char *src, uint32_t len, uint8_t width);
uint32_t md_utf8_to_agon(char *buf, uint32_t len);

/* Replace each heading line with a two-line (top/bottom glyph) version so it
   renders at double height in the pretty screen mode. Returns the number of
   extra lines inserted, or 0 if there was no room. Runs are rebuilt in place;
   call this only after md_build and only when double-height headings are used. */
uint16_t md_expand_headings(MdDoc *doc);

#endif
