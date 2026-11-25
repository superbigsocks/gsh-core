#include "gsh_shell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void gsh_screen_apply_theme(const GshTheme *theme)
{
    char sequence[96];
    snprintf(sequence, sizeof(sequence), "\033]11;#%06lx\a\033]10;#%06lx\a",
             (unsigned long)(theme->background & 0xffffff),
             (unsigned long)(theme->foreground & 0xffffff));
    gsh_term_puts(sequence);
}

void gsh_screen_reset_theme(void) { gsh_term_puts("\033]110\a\033]111\a"); }

void gsh_screen_set_title(const char *title)
{
    char sequence[300];
    size_t i, used;
    /* Control characters would terminate or corrupt the OSC sequence. */
    used = (size_t)snprintf(sequence, sizeof(sequence), "\033]0;");
    for (i = 0; title[i] && used + 2 < sizeof(sequence); ++i)
        if ((unsigned char)title[i] >= 32 && title[i] != 127) sequence[used++] = title[i];
    sequence[used++] = '\a';
    gsh_term_write(sequence, used);
}

void gsh_screen_save_title(void) { gsh_term_puts("\033[22;0t"); }
void gsh_screen_restore_title(void) { gsh_term_puts("\033[23;0t"); }
void gsh_screen_clear(void) { gsh_term_puts("\033[H\033[2J\033[3J"); }

/* Windows console colour index: 1 blue, 2 green, 4 red, 8 bright. */
static int ansi_color(unsigned color)
{
    int code = ((color & 4) ? 1 : 0) | ((color & 2) ? 2 : 0) | ((color & 1) ? 4 : 0);
    return (color & 8) ? 90 + code : 30 + code;
}

static void move_to(char *buffer, size_t size, size_t *used, int row, int column)
{
    int written = snprintf(buffer + *used, size - *used, "\033[%d;%dH", row + 1, column + 1);
    if (written > 0 && (size_t)written < size - *used) *used += (size_t)written;
}

int gsh_screen_saver(const GshSaver *saver, const GshTheme *theme)
{
    static char frame_buffer[65536];
    int x = 0, y = 0, dx = 1, dy = 1, ok = 1;
    unsigned frame = 0;
    char color[32];
    snprintf(color, sizeof(color), "\033[0;%dm", ansi_color(saver->color));
    gsh_term_puts("\033[?1049h\033[?25l");
    gsh_term_mouse(1);
    for (;;) {
        int columns = 80, rows = 24, key, length = (int)strlen(saver->message), i;
        size_t used = 0;
        gsh_term_size(&columns, &rows);
        if (columns < 1) columns = 1;
        if (rows < 1) rows = 1;
        if (length > columns) length = columns;
        used += (size_t)snprintf(frame_buffer, sizeof(frame_buffer), "%s\033[2J", color);
        if (!strcmp(saver->style, "bounce")) {
            if (x > columns - length) x = columns - length;
            if (y >= rows) y = rows - 1;
            move_to(frame_buffer, sizeof(frame_buffer), &used, y, x);
            if (used + (size_t)length < sizeof(frame_buffer)) {
                memcpy(frame_buffer + used, saver->message, (size_t)length);
                used += (size_t)length;
            }
            if (x + dx < 0 || x + dx > columns - length) dx = -dx;
            if (y + dy < 0 || y + dy >= rows) dy = -dy;
            if (columns > length) x += dx;
            if (rows > 1) y += dy;
        } else {
            for (i = 0; i < 80 && used + 24 < sizeof(frame_buffer); ++i) {
                move_to(frame_buffer, sizeof(frame_buffer), &used, rand() % rows, rand() % columns);
                frame_buffer[used++] = ((frame + (unsigned)i) % 5) ? '.' : '*';
            }
        }
        gsh_term_write(frame_buffer, used);
        ++frame;
        key = gsh_term_read_key((int)saver->frame_ms);
        if (key == GSH_KEY_ERROR) { ok = 0; break; }
        if (key != GSH_KEY_TIMEOUT && key != GSH_KEY_RESIZE) break;
    }
    gsh_term_mouse(0);
    gsh_term_puts("\033[0m\033[2J\033[?25h\033[?1049l");
    (void)theme;
    return ok;
}
