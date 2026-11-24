#include "gsh_shell.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const GshEditorOptions *options;
    char *line;
    size_t capacity, length, cursor;
    size_t prompt_width;
    int cursor_row;
    /* History navigation. */
    size_t history_index;
    char draft[GSH_LINE_MAX];
    size_t draft_cursor;
    /* Completion cycling. */
    GshList matches;
    GshToken token;
    int cycling;
    size_t cycle_index;
    char cycle_line[GSH_LINE_MAX];
    size_t cycle_cursor;
} Editor;

typedef struct {
    char data[GSH_LINE_MAX * 4];
    size_t used;
} Output;

static void out_text(Output *out, const char *text, size_t length)
{
    if (out->used + length > sizeof(out->data)) {
        gsh_term_write(out->data, out->used);
        out->used = 0;
    }
    if (length > sizeof(out->data)) { gsh_term_write(text, length); return; }
    memcpy(out->data + out->used, text, length);
    out->used += length;
}

static void out_puts(Output *out, const char *text) { out_text(out, text, strlen(text)); }

static void out_flush(Output *out)
{
    gsh_term_write(out->data, out->used);
    out->used = 0;
}

size_t gsh_display_width(const char *text, size_t length)
{
    size_t width = 0, i;
    for (i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == 27) {
            /* Skip CSI/OSC escape sequences embedded in prompts. */
            ++i;
            if (i < length && text[i] == '[') {
                while (++i < length && !((unsigned char)text[i] >= 0x40 && (unsigned char)text[i] <= 0x7e)) {}
            } else if (i < length && text[i] == ']') {
                while (++i < length && text[i] != '\a') {}
            }
            continue;
        }
        if ((c & 0xc0) != 0x80 && c >= 32) ++width;
    }
    return width;
}

static void refresh(Editor *editor)
{
    Output out;
    int columns, rows, cursor_row, cursor_column, end_row;
    size_t total, before;
    char sequence[32];
    out.used = 0;
    gsh_term_size(&columns, &rows);
    if (columns < 1) columns = 80;
    total = editor->prompt_width + gsh_display_width(editor->line, editor->length);
    before = editor->prompt_width + gsh_display_width(editor->line, editor->cursor);
    if (editor->cursor_row > 0) {
        snprintf(sequence, sizeof(sequence), "\033[%dA", editor->cursor_row);
        out_puts(&out, sequence);
    }
    out_puts(&out, "\r\033[J");
    out_puts(&out, editor->options->prompt);
    out_text(&out, editor->line, editor->length);
    if (total && total % (size_t)columns == 0) out_puts(&out, "\r\n");
    end_row = (int)(total / (size_t)columns);
    cursor_row = (int)(before / (size_t)columns);
    cursor_column = (int)(before % (size_t)columns);
    if (end_row > cursor_row) {
        snprintf(sequence, sizeof(sequence), "\033[%dA", end_row - cursor_row);
        out_puts(&out, sequence);
    }
    out_puts(&out, "\r");
    if (cursor_column) {
        snprintf(sequence, sizeof(sequence), "\033[%dC", cursor_column);
        out_puts(&out, sequence);
    }
    out_flush(&out);
    editor->cursor_row = cursor_row;
    (void)rows;
}

/* Moves below the edited text so other output can be printed. */
static void finish_line(Editor *editor)
{
    size_t keep = editor->cursor;
    editor->cursor = editor->length;
    refresh(editor);
    editor->cursor = keep;
    gsh_term_puts("\r\n");
    editor->cursor_row = 0;
}

static size_t previous_char(const Editor *editor, size_t position)
{
    if (!position) return 0;
    do --position; while (position && ((unsigned char)editor->line[position] & 0xc0) == 0x80);
    return position;
}

static size_t next_char(const Editor *editor, size_t position)
{
    if (position >= editor->length) return editor->length;
    do ++position; while (position < editor->length &&
                          ((unsigned char)editor->line[position] & 0xc0) == 0x80);
    return position;
}

static void delete_range(Editor *editor, size_t start, size_t end)
{
    memmove(editor->line + start, editor->line + end, editor->length - end + 1);
    editor->length -= end - start;
    if (editor->cursor > end) editor->cursor -= end - start;
    else if (editor->cursor > start) editor->cursor = start;
}

static void set_line(Editor *editor, const char *text, size_t cursor)
{
    size_t length = strlen(text);
    if (length >= editor->capacity) length = editor->capacity - 1;
    memcpy(editor->line, text, length);
    editor->line[length] = '\0';
    editor->length = length;
    editor->cursor = cursor > length ? length : cursor;
}

static void history_move(Editor *editor, int direction)
{
    GshHistory *history = editor->options->history;
    if (!history || !history->count) return;
    if (direction < 0) {
        if (!editor->history_index) return;
        if (editor->history_index == history->count) {
            snprintf(editor->draft, sizeof(editor->draft), "%s", editor->line);
            editor->draft_cursor = editor->cursor;
        }
        --editor->history_index;
        set_line(editor, history->entries[editor->history_index], (size_t)-1);
    } else {
        if (editor->history_index >= history->count) return;
        ++editor->history_index;
        if (editor->history_index == history->count) set_line(editor, editor->draft, editor->draft_cursor);
        else set_line(editor, history->entries[editor->history_index], (size_t)-1);
    }
    refresh(editor);
}

static const char *display_name(const char *candidate)
{
    size_t length = strlen(candidate);
    const char *name = candidate;
    size_t i;
    for (i = 0; i + 1 < length; ++i) if (gsh_is_separator(candidate[i])) name = candidate + i + 1;
    return name;
}

static void list_matches(Editor *editor)
{
    Output out;
    int columns, rows, per_row, column = 0;
    size_t widest = 0, i, shown;
    out.used = 0;
    gsh_term_size(&columns, &rows);
    for (i = 0; i < editor->matches.count; ++i) {
        size_t width = gsh_display_width(display_name(editor->matches.items[i]),
                                         strlen(display_name(editor->matches.items[i])));
        if (width > widest) widest = width;
    }
    per_row = (int)((size_t)columns / (widest + 2));
    if (per_row < 1) per_row = 1;
    shown = editor->matches.count > 200 ? 200 : editor->matches.count;
    finish_line(editor);
    for (i = 0; i < shown; ++i) {
        const char *name = display_name(editor->matches.items[i]);
        size_t width = gsh_display_width(name, strlen(name));
        out_puts(&out, name);
        if (++column == per_row || i + 1 == shown) {
            out_puts(&out, "\r\n");
            column = 0;
        } else while (width++ < widest + 2) out_text(&out, " ", 1);
    }
    if (shown < editor->matches.count) {
        char note[64];
        snprintf(note, sizeof(note), "... %u matches; type more to narrow\r\n",
                 (unsigned)editor->matches.count);
        out_puts(&out, note);
    }
    out_flush(&out);
    (void)rows;
}

static void complete(Editor *editor, int reverse)
{
    size_t common;
    if (editor->cycling && editor->matches.count > 1) {
        size_t count = editor->matches.count;
        if (editor->cycle_index == (size_t)-1) editor->cycle_index = reverse ? count - 1 : 0;
        else editor->cycle_index = (editor->cycle_index + (reverse ? count - 1 : 1)) % count;
        set_line(editor, editor->cycle_line, editor->cycle_cursor);
        gsh_complete_apply(editor->line, editor->capacity, &editor->cursor, &editor->token,
                           editor->matches.items[editor->cycle_index], 1,
                           editor->options->quote_style);
        editor->length = strlen(editor->line);
        refresh(editor);
        return;
    }
    gsh_list_free(&editor->matches);
    editor->cycling = 0;
    if (!editor->options->complete ||
        !editor->options->complete(editor->options->context, editor->line, editor->cursor,
                                   &editor->token, &editor->matches) ||
        !editor->matches.count) {
        gsh_term_puts("\a");
        return;
    }
    if (editor->matches.count == 1) {
        gsh_complete_apply(editor->line, editor->capacity, &editor->cursor, &editor->token,
                           editor->matches.items[0], 1, editor->options->quote_style);
        editor->length = strlen(editor->line);
        gsh_list_free(&editor->matches);
        refresh(editor);
        return;
    }
    common = gsh_common_prefix(&editor->matches);
    if (common > strlen(editor->token.word)) {
        char prefix[GSH_LINE_MAX];
        snprintf(prefix, sizeof(prefix), "%.*s", (int)common, editor->matches.items[0]);
        gsh_complete_apply(editor->line, editor->capacity, &editor->cursor, &editor->token,
                           prefix, 0, editor->options->quote_style);
        editor->length = strlen(editor->line);
    }
    list_matches(editor);
    snprintf(editor->cycle_line, sizeof(editor->cycle_line), "%s", editor->line);
    editor->cycle_cursor = editor->cursor;
    editor->cycling = 1;
    editor->cycle_index = (size_t)-1;
    refresh(editor);
}

static int run_saver(Editor *editor)
{
    if (!editor->options->saver) return 1;
    if (!editor->options->saver(editor->options->context)) return 0;
    refresh(editor);
    return 1;
}

int gsh_read_line(const GshEditorOptions *options, char *line, size_t capacity)
{
    Editor editor;
    uint64_t last_activity = gsh_now_ms();
    int pending_utf8 = 0, result = GSH_LINE_ERROR;
    memset(&editor, 0, sizeof(editor));
    editor.options = options;
    editor.line = line;
    editor.capacity = capacity;
    editor.prompt_width = gsh_display_width(options->prompt, strlen(options->prompt));
    editor.history_index = options->history ? options->history->count : 0;
    line[0] = '\0';
    refresh(&editor);
    for (;;) {
        int timeout = -1, key, was_cycling = editor.cycling;
        if (options->idle_seconds && options->saver) {
            uint64_t now = gsh_now_ms(), due = last_activity + (uint64_t)options->idle_seconds * 1000u;
            timeout = now >= due ? 0 : (int)(due - now > 1000000 ? 1000000 : due - now);
        }
        key = gsh_term_read_key(timeout);
        if (key == GSH_KEY_ERROR) break;
        if (key == GSH_KEY_RESIZE) { refresh(&editor); continue; }
        if (key == GSH_KEY_TIMEOUT) {
            if (gsh_idle_due(gsh_now_ms(), last_activity, options->idle_seconds)) {
                if (!run_saver(&editor)) break;
                last_activity = gsh_now_ms();
            }
            continue;
        }
        last_activity = gsh_now_ms();
        if (key != '\t' && key != GSH_KEY_BACKTAB) editor.cycling = 0;
        if (key >= 32 && key < 256 && key != 127) {
            unsigned char byte = (unsigned char)key;
            if (editor.length + 1 >= capacity) { gsh_term_puts("\a"); continue; }
            memmove(line + editor.cursor + 1, line + editor.cursor, editor.length - editor.cursor + 1);
            line[editor.cursor++] = (char)byte;
            ++editor.length;
            if (byte >= 0xf0) pending_utf8 = 3;
            else if (byte >= 0xe0) pending_utf8 = 2;
            else if (byte >= 0xc0) pending_utf8 = 1;
            else if ((byte & 0xc0) == 0x80 && pending_utf8) --pending_utf8;
            else pending_utf8 = 0;
            if (!pending_utf8) refresh(&editor);
            continue;
        }
        switch (key) {
        case '\r':
        case '\n':
            finish_line(&editor);
            result = GSH_LINE_OK;
            goto done;
        case 3: /* Ctrl+C cancels the input line. */
            editor.cursor = editor.length;
            refresh(&editor);
            gsh_term_puts("^C\r\n");
            line[0] = '\0';
            result = GSH_LINE_CANCEL;
            goto done;
        case 4: /* Ctrl+D */
            if (!editor.length) {
                gsh_term_puts("\r\n");
                result = GSH_LINE_EOF;
                goto done;
            }
            /* fall through */
        case GSH_KEY_DELETE:
            if (editor.cursor < editor.length) {
                delete_range(&editor, editor.cursor, next_char(&editor, editor.cursor));
                refresh(&editor);
            }
            break;
        case 127:
        case 8:
            if (editor.cursor) {
                delete_range(&editor, previous_char(&editor, editor.cursor), editor.cursor);
                refresh(&editor);
            }
            break;
        case GSH_KEY_LEFT:
        case 2:
            editor.cursor = previous_char(&editor, editor.cursor);
            refresh(&editor);
            break;
        case GSH_KEY_RIGHT:
        case 6:
            editor.cursor = next_char(&editor, editor.cursor);
            refresh(&editor);
            break;
        case GSH_KEY_HOME:
        case GSH_KEY_CTRL_HOME:
        case 1:
            editor.cursor = 0;
            refresh(&editor);
            break;
        case GSH_KEY_END:
        case GSH_KEY_CTRL_END:
        case 5:
            editor.cursor = editor.length;
            refresh(&editor);
            break;
        case 21: /* Ctrl+U */
            delete_range(&editor, 0, editor.cursor);
            refresh(&editor);
            break;
        case 11: /* Ctrl+K */
            delete_range(&editor, editor.cursor, editor.length);
            refresh(&editor);
            break;
        case 23: { /* Ctrl+W */
            size_t start = editor.cursor;
            while (start && isspace((unsigned char)line[start - 1])) --start;
            while (start && !isspace((unsigned char)line[start - 1])) --start;
            delete_range(&editor, start, editor.cursor);
            refresh(&editor);
            break;
        }
        case 12: /* Ctrl+L */
            gsh_term_puts("\033[H\033[2J");
            editor.cursor_row = 0;
            refresh(&editor);
            break;
        case 7: /* Ctrl+G */
            if (!run_saver(&editor)) goto done;
            break;
        case GSH_KEY_UP:
        case 16:
            history_move(&editor, -1);
            break;
        case GSH_KEY_DOWN:
        case 14:
            history_move(&editor, 1);
            break;
        case '\t':
            editor.cycling = was_cycling;
            complete(&editor, 0);
            break;
        case GSH_KEY_BACKTAB:
            editor.cycling = was_cycling;
            complete(&editor, 1);
            break;
        default:
            break;
        }
    }
done:
    gsh_list_free(&editor.matches);
    return result;
}
