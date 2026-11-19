#ifndef GSH_WIN_POWERSHELL_H
#define GSH_WIN_POWERSHELL_H

#include "gsh.h"

int gsh_ps_start(const GshConfig *config);
int gsh_ps_execute(const char *line, int *exit_requested);
int gsh_ps_complete(char *line, size_t capacity, size_t *cursor, int cycle, int reverse);
void gsh_ps_shutdown(void);

#endif
