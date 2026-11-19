#ifndef GSH_WIN_TOOLS_H
#define GSH_WIN_TOOLS_H

#include <windows.h>
#include "gsh.h"

/* -1 means the command is not a filesystem built-in. */
int gsh_file_command(int argc, char **argv);
int gsh_text_tool(const char *path, int editor, HANDLE input, HANDLE output);
/* 0: no completion/error, 1: ambiguous (cycle next), 2: unique (descend next). */
int gsh_complete(char *line, size_t capacity, size_t *cursor, int directories_only,
                 int cycle, int reverse);

#endif
