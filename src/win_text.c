#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include "win_tools.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEXT_LIMIT (16U * 1024U * 1024U)

typedef struct {
    char *data, *original;
    size_t length, original_length, cursor, top, left;
    int existed, crlf, dirty;
    char path[GSH_PATH_MAX], message[256], search[128];
} Document;

static void text_error(Document *document, const char *action)
{
    DWORD code = GetLastError();
    char detail[160];
    if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        NULL, code, 0, detail, sizeof(detail), NULL))
        snprintf(detail, sizeof(detail), "Windows error %lu", (unsigned long)code);
    snprintf(document->message, sizeof(document->message), "%s: %.160s", action, detail);
}

static int load_document(Document *document, const char *path, int editor)
{
    HANDLE file;
    LARGE_INTEGER size;
    DWORD count, attributes;
    size_t i, used = 0;
    DWORD length = GetFullPathNameA(path, sizeof(document->path), document->path, NULL);
    if (!length || length >= sizeof(document->path)) {
        fprintf(stderr, "gsh: invalid or oversized text-file path\n");
        return 0;
    }
    attributes = GetFileAttributesA(document->path);
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        fprintf(stderr, "gsh: editor/pager requires a regular file, not a directory or link\n");
        return 0;
    }
    file = CreateFileA(document->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
                       FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        if (!editor || GetLastError() != ERROR_FILE_NOT_FOUND) {
            text_error(document, "open file");
            fprintf(stderr, "gsh: %s\n", document->message);
            return 0;
        }
        document->original = calloc(1, 1);
    } else {
        document->existed = 1;
        if (!GetFileSizeEx(file, &size) || size.QuadPart > TEXT_LIMIT) {
            fprintf(stderr, "gsh: editor/pager supports text files up to 16 MiB\n");
            CloseHandle(file);
            return 0;
        }
        document->original_length = (size_t)size.QuadPart;
        document->original = malloc(document->original_length + 1);
        if (!document->original) { CloseHandle(file); fprintf(stderr, "gsh: out of memory\n"); return 0; }
        if (!ReadFile(file, document->original, (DWORD)document->original_length, &count, NULL) ||
            count != document->original_length) {
            text_error(document, "read file");
            fprintf(stderr, "gsh: %s\n", document->message);
            CloseHandle(file);
            return 0;
        }
        CloseHandle(file);
        document->original[document->original_length] = '\0';
        if (memchr(document->original, '\0', document->original_length)) {
            fprintf(stderr, "gsh: binary/UTF-16 files are not supported by the byte-oriented text tools\n");
            return 0;
        }
        if (document->original_length >= 2 &&
            (((unsigned char)document->original[0] == 0xff && (unsigned char)document->original[1] == 0xfe) ||
             ((unsigned char)document->original[0] == 0xfe && (unsigned char)document->original[1] == 0xff))) {
            fprintf(stderr, "gsh: UTF-16 files are not supported by the byte-oriented text tools\n");
            return 0;
        }
    }
    document->data = malloc(TEXT_LIMIT + 1);
    if (!document->original || !document->data) { fprintf(stderr, "gsh: out of memory\n"); return 0; }
    for (i = 0; i < document->original_length; ++i) {
        if (document->original[i] == '\r' && document->original[i + 1] == '\n') {
            document->crlf = 1;
            continue;
        }
        document->data[used++] = document->original[i];
    }
    document->data[used] = '\0';
    document->length = used;
    return 1;
}

static size_t line_start(const Document *document, size_t position)
{
    while (position && document->data[position - 1] != '\n') --position;
    return position;
}

static size_t line_end(const Document *document, size_t position)
{
    while (position < document->length && document->data[position] != '\n') ++position;
    return position;
}

static void vertical(Document *document, int direction)
{
    size_t start = line_start(document, document->cursor), column = document->cursor - start;
    size_t next, end;
    if (direction < 0) {
        if (!start) return;
        next = line_start(document, start - 1);
    } else {
        next = line_end(document, start);
        if (next == document->length) return;
        ++next;
    }
    end = line_end(document, next);
    document->cursor = next + (column < end - next ? column : end - next);
}

static int next_key(HANDLE input, KEY_EVENT_RECORD *key)
{
    for (;;) {
        INPUT_RECORD event;
        DWORD count;
        if (!ReadConsoleInputA(input, &event, 1, &count)) {
            fprintf(stderr, "gsh: text tool could not read console input (error %lu)\n",
                    (unsigned long)GetLastError());
            return 0;
        }
        if (event.EventType == KEY_EVENT && event.Event.KeyEvent.bKeyDown) {
            *key = event.Event.KeyEvent;
            return 1;
        }
        if (event.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            memset(key, 0, sizeof(*key));
            return 1;
        }
    }
}

static int draw_document(Document *document, HANDLE screen, int editor)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    CHAR_INFO *cells;
    COORD dimensions, home = {0, 0}, cursor;
    SMALL_RECT rectangle;
    size_t row = 0, position = 0, column, cursor_row, total = 1, i, cells_count;
    int width, height, visible;
    char status[GSH_PATH_MAX + 512];
    if (!GetConsoleScreenBufferInfo(screen, &info)) return 0;
    width = info.srWindow.Right - info.srWindow.Left + 1;
    height = info.srWindow.Bottom - info.srWindow.Top + 1;
    if (height < 2 || width < 2) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    visible = height - 1;
    for (i = 0; i < document->cursor; ++i) if (document->data[i] == '\n') ++row;
    cursor_row = row;
    column = document->cursor - line_start(document, document->cursor);
    if (cursor_row < document->top) document->top = cursor_row;
    if (cursor_row >= document->top + (size_t)visible) document->top = cursor_row - (size_t)visible + 1;
    if (column < document->left) document->left = column;
    if (column >= document->left + (size_t)width) document->left = column - (size_t)width + 1;
    cells_count = (size_t)width * (size_t)height;
    cells = malloc(cells_count * sizeof(*cells));
    if (!cells) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    for (i = 0; i < cells_count; ++i) {
        cells[i].Char.AsciiChar = ' ';
        cells[i].Attributes = info.wAttributes;
    }
    row = 0;
    while (position < document->length && row < document->top) {
        if (document->data[position++] == '\n') ++row;
    }
    for (row = 0; row < (size_t)visible && position <= document->length; ++row) {
        size_t end = line_end(document, position);
        for (i = position; i < end; ++i) {
            size_t x = i - position;
            if (x >= document->left && x - document->left < (size_t)width) {
                unsigned char c = (unsigned char)document->data[i];
                cells[row * (size_t)width + x - document->left].Char.AsciiChar =
                    c < 32 || c == 127 ? (c == '\t' ? '>' : '.') : (char)c;
            }
        }
        if (end == document->length) break;
        position = end + 1;
    }
    for (i = 0; i < document->length; ++i) if (document->data[i] == '\n') ++total;
    if (*document->message)
        snprintf(status, sizeof(status), "%s | %s%s | line %zu/%zu",
                 document->message, editor ? "EDIT" : "LESS", document->dirty ? "*" : "",
                 cursor_row + 1, total);
    else
        snprintf(status, sizeof(status), "%s%s | %s | line %zu/%zu | %s",
                 editor ? "EDIT " : "LESS ", document->dirty ? "*" : "",
                 editor ? "Ctrl+S save Ctrl+Q quit Ctrl+F find" : "q quit / find n next arrows/PgUp/PgDn",
                 cursor_row + 1, total, document->path);
    for (i = 0; i < (size_t)width; ++i) {
        cells[(size_t)visible * (size_t)width + i].Attributes = 0x70;
        if (i < strlen(status)) cells[(size_t)visible * (size_t)width + i].Char.AsciiChar = status[i];
    }
    dimensions.X = (SHORT)width;
    dimensions.Y = (SHORT)height;
    rectangle = info.srWindow;
    if (!WriteConsoleOutputA(screen, cells, dimensions, home, &rectangle)) { free(cells); return 0; }
    free(cells);
    cursor.X = (SHORT)(info.srWindow.Left + column - document->left);
    cursor.Y = (SHORT)(info.srWindow.Top + cursor_row - document->top);
    return SetConsoleCursorPosition(screen, cursor) != 0;
}

static int unchanged(Document *document)
{
    HANDLE file;
    LARGE_INTEGER size;
    char chunk[4096];
    size_t position = 0;
    DWORD count;
    file = CreateFileA(document->path, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (!document->existed) {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND) return 1;
        strcpy(document->message, "Save refused: a file appeared at this path");
        return 0;
    }
    if (file == INVALID_HANDLE_VALUE) { text_error(document, "check file before saving"); return 0; }
    if (!GetFileSizeEx(file, &size) || (size_t)size.QuadPart != document->original_length) {
        CloseHandle(file);
        strcpy(document->message, "Save refused: file changed on disk");
        return 0;
    }
    while (position < document->original_length) {
        DWORD wanted = (DWORD)(document->original_length - position);
        if (wanted > sizeof(chunk)) wanted = sizeof(chunk);
        if (!ReadFile(file, chunk, wanted, &count, NULL) || count != wanted ||
            memcmp(chunk, document->original + position, wanted)) {
            CloseHandle(file);
            strcpy(document->message, "Save refused: file changed on disk or cannot be read");
            return 0;
        }
        position += wanted;
    }
    CloseHandle(file);
    return 1;
}

static int save_document(Document *document)
{
    char directory[GSH_PATH_MAX], temporary[GSH_PATH_MAX], *slash, *bytes;
    size_t i, length = 0;
    HANDLE file;
    DWORD written, attributes = GetFileAttributesA(document->path);
    if (!document->dirty && document->existed) {
        strcpy(document->message, "Saved (no changes)");
        return 1;
    }
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        strcpy(document->message, "Save refused: read-only file, directory or link");
        return 0;
    }
    if (!unchanged(document)) return 0;
    bytes = malloc(document->length * 2 + 1);
    if (!bytes) { strcpy(document->message, "Save failed: out of memory"); return 0; }
    for (i = 0; i < document->length; ++i) {
        if (document->crlf && document->data[i] == '\n') bytes[length++] = '\r';
        bytes[length++] = document->data[i];
    }
    bytes[length] = '\0';
    if (length > TEXT_LIMIT) {
        free(bytes);
        strcpy(document->message, "Save refused: encoded file exceeds 16 MiB");
        return 0;
    }
    strcpy(directory, document->path);
    slash = strrchr(directory, '\\');
    if (!slash) { free(bytes); strcpy(document->message, "Save failed: invalid directory"); return 0; }
    slash[1] = '\0';
    if (!GetTempFileNameA(directory, "gsh", 0, temporary)) {
        free(bytes); text_error(document, "create save temporary"); return 0;
    }
    file = CreateFileA(temporary, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        text_error(document, "open save temporary"); DeleteFileA(temporary); free(bytes); return 0;
    }
    if (!WriteFile(file, bytes, (DWORD)length, &written, NULL) || written != length ||
        !FlushFileBuffers(file)) {
        text_error(document, "write save temporary");
        CloseHandle(file); DeleteFileA(temporary); free(bytes); return 0;
    }
    if (!CloseHandle(file)) {
        text_error(document, "close save temporary"); DeleteFileA(temporary); free(bytes); return 0;
    }
    if (!unchanged(document)) { DeleteFileA(temporary); free(bytes); return 0; }
    if (!(document->existed ? ReplaceFileA(document->path, temporary, NULL, 0, NULL, NULL) :
                             MoveFileExA(temporary, document->path, MOVEFILE_WRITE_THROUGH))) {
        text_error(document, "replace saved file"); DeleteFileA(temporary); free(bytes); return 0;
    }
    free(document->original);
    document->original = bytes;
    document->original_length = length;
    document->existed = 1;
    document->dirty = 0;
    strcpy(document->message, "Saved");
    return 1;
}

static int search_document(Document *document, HANDLE input, HANDLE screen, int editor)
{
    size_t length = 0;
    char query[sizeof(document->search)] = "";
    for (;;) {
        KEY_EVENT_RECORD key;
        snprintf(document->message, sizeof(document->message), "Find: %s", query);
        if (!draw_document(document, screen, editor) || !next_key(input, &key)) return 0;
        if (key.wVirtualKeyCode == VK_ESCAPE) { document->message[0] = '\0'; return 1; }
        if (key.wVirtualKeyCode == VK_RETURN) break;
        if (key.wVirtualKeyCode == VK_BACK && length) query[--length] = '\0';
        else if ((unsigned char)key.uChar.AsciiChar >= 32 && length + 1 < sizeof(query)) {
            query[length++] = key.uChar.AsciiChar;
            query[length] = '\0';
        }
    }
    if (length) strcpy(document->search, query);
    return 1;
}

static void find_next(Document *document)
{
    char *match;
    if (!*document->search) { strcpy(document->message, "Enter a search first"); return; }
    match = strstr(document->data + (document->cursor < document->length ? document->cursor + 1 :
                                    document->cursor), document->search);
    if (!match) match = strstr(document->data, document->search);
    if (match) { document->cursor = (size_t)(match - document->data); document->message[0] = '\0'; }
    else strcpy(document->message, "No match");
}

int gsh_text_tool(const char *path, int editor, HANDLE input, HANDLE output)
{
    Document document = {0};
    HANDLE screen;
    CONSOLE_SCREEN_BUFFER_INFOEX palette = {0};
    CONSOLE_CURSOR_INFO cursor_info = {20, TRUE};
    int result = 0, done = 0;
    if (!load_document(&document, path, editor)) {
        free(document.data); free(document.original); return 1;
    }
    screen = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ |
                                       FILE_SHARE_WRITE, NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    if (screen == INVALID_HANDLE_VALUE) {
        text_error(&document, "create text console");
        fprintf(stderr, "gsh: %s\n", document.message);
        free(document.data); free(document.original); return 1;
    }
    palette.cbSize = sizeof(palette);
    if (!GetConsoleScreenBufferInfoEx(output, &palette)) result = 1;
    else {
        ++palette.srWindow.Right;
        ++palette.srWindow.Bottom;
        if (!SetConsoleScreenBufferInfoEx(screen, &palette) ||
            !SetConsoleCursorInfo(screen, &cursor_info) || !SetConsoleActiveScreenBuffer(screen)) result = 1;
    }
    while (!done && !result) {
        KEY_EVENT_RECORD key;
        int controls, character, i, page;
        CONSOLE_SCREEN_BUFFER_INFO info;
        if (!draw_document(&document, screen, editor) || !next_key(input, &key) ||
            !GetConsoleScreenBufferInfo(screen, &info)) { result = 1; break; }
        page = info.srWindow.Bottom - info.srWindow.Top - 1;
        if (page < 1) page = 1;
        controls = (key.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        character = (unsigned char)key.uChar.AsciiChar;
        if ((editor && controls && key.wVirtualKeyCode == 'Q') ||
            (!editor && (character == 'q' || character == 3 || key.wVirtualKeyCode == VK_ESCAPE))) {
            if (editor && document.dirty) {
                strcpy(document.message, "Discard unsaved changes? Y=yes, any other key cancels");
                if (!draw_document(&document, screen, editor) || !next_key(input, &key)) { result = 1; break; }
                if (key.uChar.AsciiChar != 'y' && key.uChar.AsciiChar != 'Y') {
                    document.message[0] = '\0'; continue;
                }
            }
            done = 1;
        } else if (editor && controls && key.wVirtualKeyCode == 'S') save_document(&document);
        else if ((controls && key.wVirtualKeyCode == 'F') || (!editor && character == '/')) {
            if (!search_document(&document, input, screen, editor)) result = 1;
            else find_next(&document);
        } else if (!editor && character == 'n') find_next(&document);
        else if (key.wVirtualKeyCode == VK_UP || (!editor && character == 'k')) vertical(&document, -1);
        else if (key.wVirtualKeyCode == VK_DOWN || (!editor && (character == 'j' || character == '\r')))
            vertical(&document, 1);
        else if (key.wVirtualKeyCode == VK_PRIOR || (!editor && character == 'b'))
            for (i = 0; i < page; ++i) vertical(&document, -1);
        else if (key.wVirtualKeyCode == VK_NEXT || (!editor && character == ' '))
            for (i = 0; i < page; ++i) vertical(&document, 1);
        else if (key.wVirtualKeyCode == VK_LEFT && document.cursor) --document.cursor;
        else if (key.wVirtualKeyCode == VK_RIGHT && document.cursor < document.length) ++document.cursor;
        else if (key.wVirtualKeyCode == VK_HOME)
            document.cursor = controls ? 0 : line_start(&document, document.cursor);
        else if (key.wVirtualKeyCode == VK_END)
            document.cursor = controls ? document.length : line_end(&document, document.cursor);
        else if (!editor && character == 'g') document.cursor = 0;
        else if (!editor && character == 'G') document.cursor = document.length;
        else if (editor && ((key.wVirtualKeyCode == VK_BACK && document.cursor) ||
                            (key.wVirtualKeyCode == VK_DELETE && document.cursor < document.length))) {
            if (key.wVirtualKeyCode == VK_BACK) --document.cursor;
            memmove(document.data + document.cursor, document.data + document.cursor + 1,
                    document.length - document.cursor);
            --document.length;
            document.dirty = 1;
            document.message[0] = '\0';
        } else if (editor && !controls && (character >= 32 || key.wVirtualKeyCode == VK_RETURN ||
                                          key.wVirtualKeyCode == VK_TAB)) {
            unsigned repeat;
            char value = key.wVirtualKeyCode == VK_RETURN ? '\n' :
                         key.wVirtualKeyCode == VK_TAB ? '\t' : (char)character;
            for (repeat = 0; repeat < key.wRepeatCount; ++repeat) {
                if (document.length == TEXT_LIMIT) {
                    strcpy(document.message, "Insertion refused: 16 MiB text limit"); break;
                }
                memmove(document.data + document.cursor + 1, document.data + document.cursor,
                        document.length - document.cursor + 1);
                document.data[document.cursor++] = value;
                ++document.length;
                document.dirty = 1;
                document.message[0] = '\0';
            }
        }
    }
    if (result) {
        text_error(&document, "text console operation");
    }
    if (!SetConsoleActiveScreenBuffer(output)) {
        text_error(&document, "restore shell console");
        result = 1;
    }
    CloseHandle(screen);
    if (result) fprintf(stderr, "gsh: %s\n", document.message);
    free(document.data);
    free(document.original);
    return result;
}
