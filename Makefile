# ----------------------------
# Makefile Options
# ----------------------------

NAME=mdview

# Simple Command Line Processing: main(int argc, char* argv[])
LDHAS_ARG_PROCESSING = 0
LDHAS_EXIT_HANDLER = 0

# ----------------------------
#
include $(shell agondev-config --makefile)

# Header dependencies (the shared makefile does not track these)
obj/main.o: src/main.c src/markdown.h src/font_pretty.h
obj/markdown.o: src/markdown.c src/markdown.h
