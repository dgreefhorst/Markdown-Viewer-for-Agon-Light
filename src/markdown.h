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

typedef struct {
  uint32_t off;
  uint16_t len;
  uint8_t colour;
  uint8_t pad;
} MdRun;

typedef struct {
  uint16_t first;
  uint16_t count;
  uint8_t indent;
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

#endif
