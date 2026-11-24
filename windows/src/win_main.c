#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>

#include "gsh.h"
#include "win_tools.h"
#include "win_powershell.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HANDLE input_handle, output_handle;
static DWORD original_input_mode, original_output_mode;
static CONSOLE_SCREEN_BUFFER_INFOEX original_screen;
static char config_path[GSH_PATH_MAX];
static GshConfig config;
static GshTheme theme;
static GshSaver saver;
static HICON custom_icon;
static HICON original_large_icon, original_small_icon;
static char original_title[1024];
static int last_status;
static int console_ready;
static char *history[GSH_HISTORY_MAX];
static size_t history_count;
static char previous_directory[GSH_PATH_MAX];
static char backend_override[16];
static char active_backend[16] = "native";
static int session_started;

#define GSH_ALIASES_MAX 64
#define GSH_ALIAS_DEPTH_MAX 16

typedef struct {
    char name[64];
    char command[GSH_LINE_MAX];
} Alias;

static Alias aliases[GSH_ALIASES_MAX] = {{"ll", "ls"}};
static size_t alias_count = 1;

static void windows_error(const char *operation);

static size_t find_alias(const char *name)
{
    size_t index;
    for (index = 0; index < alias_count; ++index)
        if (!strcmp(aliases[index].name, name)) break;
    return index;
}

static int frontend_command(const char *name)
{
    const char *names[] = {"gsh", "unalias", "theme", "saver", "reload", "status",
                          "exit", "edit", "vi", "less", "gsh-help", "gsh-clear"};
    size_t i;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(name, names[i])) return 1;
    return 0;
}

static int alias_command(int argc, char **argv)
{
    char *name, *command, *equal;
    char storage[GSH_LINE_MAX], error[GSH_PATH_MAX + 512];
    char *arguments[GSH_ARGS_MAX];
    size_t index, character;
    if (argc == 1) {
        for (index = 0; index < alias_count; ++index)
            printf("%s='%s'\n", aliases[index].name, aliases[index].command);
        return 0;
    }
    if (argc > 3) {
        fprintf(stderr, "gsh: usage: alias [name='command' | name 'command']\n");
        return 2;
    }
    name = argv[1];
    equal = strchr(name, '=');
    if (argc == 2 && !equal) {
        index = find_alias(name);
        if (index == alias_count) { fprintf(stderr, "gsh: alias not found: %s\n", name); return 1; }
        printf("%s='%s'\n", aliases[index].name, aliases[index].command);
        return 0;
    }
    if (equal) {
        if (argc != 2) { fprintf(stderr, "gsh: quote the alias command\n"); return 2; }
        *equal = '\0';
        command = equal + 1;
    } else command = argv[2];
    if (!*name || strlen(name) >= sizeof(aliases[0].name) ||
        !(isalpha((unsigned char)*name) || *name == '_')) {
        fprintf(stderr, "gsh: invalid alias name\n");
        return 2;
    }
    for (character = 0; name[character]; ++character) {
        if (!(isalnum((unsigned char)name[character]) || name[character] == '_' || name[character] == '-')) {
            fprintf(stderr, "gsh: invalid alias name\n");
            return 2;
        }
    }
    if (gsh_parse_command(command, storage, sizeof(storage), arguments,
                          GSH_ARGS_MAX, error, sizeof(error)) <= 0) {
        fprintf(stderr, "gsh: alias must contain a valid, nonempty command\n");
        return 2;
    }
    index = find_alias(name);
    if (index == alias_count) {
        if (alias_count == GSH_ALIASES_MAX) {
            fprintf(stderr, "gsh: alias limit is %d\n", GSH_ALIASES_MAX);
            return 1;
        }
        ++alias_count;
    }
    strcpy(aliases[index].name, name);
    strcpy(aliases[index].command, command);
    return 0;
}

static int list_directory(const char *path)
{
    char resolved[GSH_PATH_MAX], pattern[GSH_PATH_MAX];
    WIN32_FIND_DATAA entry;
    HANDLE search;
    DWORD attributes, length, code;
    int written;
    length = GetFullPathNameA(path, sizeof(resolved), resolved, NULL);
    if (!length || length >= sizeof(resolved)) {
        fprintf(stderr, "gsh: invalid or oversized listing path\n");
        return 1;
    }
    attributes = GetFileAttributesA(resolved);
    if (attributes == INVALID_FILE_ATTRIBUTES) { windows_error("list path"); return 1; }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        const char *name = strrchr(resolved, '\\');
        puts(name ? name + 1 : resolved);
        return 0;
    }
    written = snprintf(pattern, sizeof(pattern), "%s%s*", resolved,
                       resolved[length - 1] == '\\' ? "" : "\\");
    if (written < 0 || (size_t)written >= sizeof(pattern)) {
        fprintf(stderr, "gsh: listing path is too long\n");
        return 1;
    }
    search = FindFirstFileA(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return 0;
        windows_error("list directory");
        return 1;
    }
    do {
        if (strcmp(entry.cFileName, ".") && strcmp(entry.cFileName, ".."))
            printf("%s%s\n", entry.cFileName, entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? "/" : "");
    } while (FindNextFileA(search, &entry));
    code = GetLastError();
    FindClose(search);
    if (code != ERROR_NO_MORE_FILES) {
        SetLastError(code);
        windows_error("read directory entry");
        return 1;
    }
    return 0;
}

static void remove_history(size_t index)
{
    free(history[index]);
    --history_count;
    memmove(history + index, history + index + 1,
            (history_count - index) * sizeof(history[0]));
}

static void trim_history(void)
{
    while (history_count > config.history_size) remove_history(0);
}

static void remember_command(const char *line)
{
    const char *content = line;
    char *entry;
    size_t index;
    while (isspace((unsigned char)*content)) ++content;
    if (!*content || !config.history_size) return;
    for (index = 0; index < history_count; ++index) {
        if (!strcmp(history[index], line)) {
            entry = history[index];
            memmove(history + index, history + index + 1,
                    (history_count - index - 1) * sizeof(history[0]));
            history[history_count - 1] = entry;
            return;
        }
    }
    entry = malloc(strlen(line) + 1);
    if (!entry) {
        fprintf(stderr, "gsh: cannot allocate command history\n");
        return;
    }
    strcpy(entry, line);
    if (history_count == config.history_size) remove_history(0);
    history[history_count++] = entry;
}

static void clear_history(void)
{
    while (history_count) remove_history(history_count - 1);
}

static void windows_error(const char *operation)
{
    DWORD code = GetLastError();
    char *message = NULL;
    FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                   FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, (char *)&message, 0, NULL);
    fprintf(stderr, "gsh: %s: %s (error %lu)\n", operation,
            message ? message : "Windows operation failed", (unsigned long)code);
    if (message) LocalFree(message);
}

static BOOL WINAPI control_handler(DWORD event)
{
    /* Child programs keep their default Ctrl+C handler; this shell survives. */
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

static COLORREF rgb_color(uint32_t value)
{
    return RGB((value >> 16) & 255, (value >> 8) & 255, value & 255);
}

static int set_screen_info(HANDLE handle, CONSOLE_SCREEN_BUFFER_INFOEX info)
{
    /* SetConsoleScreenBufferInfoEx treats the rectangle's far edge as exclusive. */
    ++info.srWindow.Right;
    ++info.srWindow.Bottom;
    if (!SetConsoleScreenBufferInfoEx(handle, &info)) {
        windows_error("set console palette");
        return 0;
    }
    return 1;
}

static int apply_theme(const GshTheme *next)
{
    CONSOLE_SCREEN_BUFFER_INFOEX info = {0};
    info.cbSize = sizeof(info);
    if (!GetConsoleScreenBufferInfoEx(output_handle, &info)) {
        windows_error("read console palette");
        return 0;
    }
    info.ColorTable[0] = rgb_color(next->background);
    info.ColorTable[7] = rgb_color(next->foreground);
    info.wAttributes = 7;
    return set_screen_info(output_handle, info);
}

static int reload_config(void)
{
    GshConfig next_config;
    GshTheme next_theme;
    GshSaver next_saver;
    HICON next_icon = NULL;
    char error[GSH_PATH_MAX + 512];
    CONSOLE_SCREEN_BUFFER_INFOEX previous = {0};
    HWND window = GetConsoleWindow();
    if (!gsh_load_config(config_path, &next_config, error, sizeof(error)) ||
        !gsh_load_theme(next_config.theme_file, &next_theme, error, sizeof(error)) ||
        !gsh_load_saver(next_config.saver_file, &next_saver, error, sizeof(error))) {
        fprintf(stderr, "gsh: %s\n", error);
        return 0;
    }
    if (session_started &&
        (strcmp(active_backend, *backend_override ? backend_override : next_config.execution_backend) ||
         (!strcmp(active_backend, "powershell") &&
          (strcmp(config.powershell_executable, next_config.powershell_executable) ||
           config.powershell_profile != next_config.powershell_profile)))) {
        fprintf(stderr, "gsh: backend settings require restarting GSH; the current session was preserved\n");
        return 0;
    }
    if (*next_config.icon_file) {
        next_icon = (HICON)LoadImageA(NULL, next_config.icon_file, IMAGE_ICON,
                                    0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
        if (!next_icon) {
            windows_error("load .ico file");
            return 0;
        }
    }
    previous.cbSize = sizeof(previous);
    if (!GetConsoleScreenBufferInfoEx(output_handle, &previous)) {
        windows_error("read console palette");
        if (next_icon) DestroyIcon(next_icon);
        return 0;
    }
    if (!apply_theme(&next_theme)) {
        if (next_icon) DestroyIcon(next_icon);
        return 0;
    }
    if (!SetConsoleTitleA(next_config.title)) {
        windows_error("set console title");
        set_screen_info(output_handle, previous);
        if (next_icon) DestroyIcon(next_icon);
        return 0;
    }
    if (window) {
        SendMessageA(window, WM_SETICON, ICON_BIG,
                     (LPARAM)(next_icon ? next_icon : original_large_icon));
        SendMessageA(window, WM_SETICON, ICON_SMALL,
                     (LPARAM)(next_icon ? next_icon : original_small_icon));
    }
    if (custom_icon) DestroyIcon(custom_icon);
    custom_icon = next_icon;
    config = next_config;
    trim_history();
    theme = next_theme;
    saver = next_saver;
    return 1;
}

static int clear_buffer(HANDLE handle)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    DWORD written, cells;
    COORD home = {0, 0};
    if (!GetConsoleScreenBufferInfo(handle, &info)) {
        windows_error("read console size");
        return 0;
    }
    cells = (DWORD)info.dwSize.X * (DWORD)info.dwSize.Y;
    if (!FillConsoleOutputCharacterA(handle, ' ', cells, home, &written) ||
        !FillConsoleOutputAttribute(handle, info.wAttributes, cells, home, &written) ||
        !SetConsoleCursorPosition(handle, home)) {
        windows_error("clear screen");
        return 0;
    }
    return 1;
}

static int run_screensaver(void)
{
    HANDLE screen = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE,
                                              NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
    CONSOLE_CURSOR_INFO cursor = {1, FALSE};
    CONSOLE_SCREEN_BUFFER_INFOEX info = {0};
    int x = 0, y = 0, dx = 1, dy = 1, ok = 1;
    unsigned frame = 0;
    DWORD written, input_mode;
    if (screen == INVALID_HANDLE_VALUE) {
        windows_error("create screensaver buffer");
        return 0;
    }
    info.cbSize = sizeof(info);
    if (!GetConsoleScreenBufferInfoEx(screen, &info)) {
        windows_error("read screensaver buffer");
        CloseHandle(screen);
        return 0;
    }
    info.ColorTable[0] = rgb_color(theme.background);
    info.ColorTable[7] = rgb_color(theme.foreground);
    info.wAttributes = (WORD)saver.color;
    if (!set_screen_info(screen, info) ||
        !SetConsoleCursorInfo(screen, &cursor) ||
        !SetConsoleActiveScreenBuffer(screen)) {
        windows_error("activate screensaver");
        CloseHandle(screen);
        return 0;
    }
    if (!GetConsoleMode(input_handle, &input_mode) ||
        !SetConsoleMode(input_handle, input_mode | ENABLE_MOUSE_INPUT)) {
        windows_error("enable screensaver mouse input");
        SetConsoleActiveScreenBuffer(output_handle);
        CloseHandle(screen);
        return 0;
    }
    while (ok) {
        CONSOLE_SCREEN_BUFFER_INFO size;
        int width, height, text_length, i;
        DWORD wait;
        if (!GetConsoleScreenBufferInfo(screen, &size)) {
            windows_error("read screensaver dimensions");
            ok = 0;
            break;
        }
        width = size.srWindow.Right - size.srWindow.Left + 1;
        height = size.srWindow.Bottom - size.srWindow.Top + 1;
        text_length = (int)strlen(saver.message);
        if (text_length > width) text_length = width;
        if (!clear_buffer(screen)) { ok = 0; break; }
        if (!strcmp(saver.style, "bounce")) {
            COORD position;
            if (x > width - text_length) x = width - text_length;
            if (y >= height) y = height - 1;
            position.X = (SHORT)(size.srWindow.Left + x);
            position.Y = (SHORT)(size.srWindow.Top + y);
            if (!WriteConsoleOutputCharacterA(screen, saver.message, (DWORD)text_length,
                                              position, &written)) {
                windows_error("draw screensaver");
                ok = 0;
                break;
            }
            if (x + dx < 0 || x + dx > width - text_length) dx = -dx;
            if (y + dy < 0 || y + dy >= height) dy = -dy;
            if (width > text_length) x += dx;
            if (height > 1) y += dy;
        } else {
            for (i = 0; i < 80; ++i) {
                COORD position = {
                    (SHORT)(size.srWindow.Left + rand() % width),
                    (SHORT)(size.srWindow.Top + rand() % height)
                };
                char star = ((frame + (unsigned)i) % 5) ? '.' : '*';
                if (!WriteConsoleOutputCharacterA(screen, &star, 1, position, &written)) {
                    windows_error("draw star");
                    ok = 0;
                    break;
                }
            }
        }
        ++frame;
        wait = WaitForSingleObject(input_handle, saver.frame_ms);
        if (wait == WAIT_FAILED) {
            windows_error("wait for screensaver input");
            ok = 0;
            break;
        }
        if (wait == WAIT_OBJECT_0) {
            INPUT_RECORD record;
            DWORD count;
            if (!ReadConsoleInputA(input_handle, &record, 1, &count)) {
                windows_error("read screensaver input");
                ok = 0;
                break;
            }
            if ((record.EventType == KEY_EVENT && record.Event.KeyEvent.bKeyDown) ||
                (record.EventType == MOUSE_EVENT &&
                 record.Event.MouseEvent.dwButtonState != 0)) break;
        }
    }
    if (!SetConsoleActiveScreenBuffer(output_handle)) {
        windows_error("restore shell screen");
        ok = 0;
    }
    if (!SetConsoleMode(input_handle, input_mode)) {
        windows_error("restore shell mouse input mode");
        ok = 0;
    }
    CloseHandle(screen);
    return ok;
}

static int editing_mode(void)
{
        DWORD mode = (original_input_mode | ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT) &
                 ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT |
                                     ENABLE_QUICK_EDIT_MODE | ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_MOUSE_INPUT);
    if (!SetConsoleMode(input_handle, mode)) {
        windows_error("set keyboard mode");
        return 0;
    }
    return 1;
}

static int redraw_line(COORD *origin, const char *line, size_t cursor, size_t *previous)
{
    CONSOLE_SCREEN_BUFFER_INFO before, after;
    COORD position;
    size_t length = strlen(line), i;
    DWORD written;
    int linear, scroll;
    if (!GetConsoleScreenBufferInfo(output_handle, &before) ||
        !SetConsoleCursorPosition(output_handle, *origin) ||
        !WriteConsoleA(output_handle, line, (DWORD)length, &written, NULL)) {
        windows_error("draw command line");
        return 0;
    }
    for (i = length; i < *previous; ++i) {
        if (!WriteConsoleA(output_handle, " ", 1, &written, NULL)) {
            windows_error("erase command line");
            return 0;
        }
    }
    if (!GetConsoleScreenBufferInfo(output_handle, &after)) {
        windows_error("read cursor position");
        return 0;
    }
    linear = origin->X + (int)(length > *previous ? length : *previous);
    scroll = origin->Y + linear / before.dwSize.X - after.dwCursorPosition.Y;
    if (scroll > 0) origin->Y = (SHORT)(origin->Y - scroll);
    if (origin->Y < 0) {
        fprintf(stderr, "gsh: command exceeds the visible console buffer\n");
        return 0;
    }
    linear = origin->X + (int)cursor;
    position.X = (SHORT)(linear % after.dwSize.X);
    position.Y = (SHORT)(origin->Y + linear / after.dwSize.X);
    if (!SetConsoleCursorPosition(output_handle, position)) {
        windows_error("move cursor");
        return 0;
    }
    *previous = length;
    return 1;
}

/* A wake-up key is consumed in the saver, leaving the partially typed line intact. */
static int read_line(char *line, size_t capacity)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    COORD origin;
    size_t length = 0, cursor = 0, previous = 0;
    size_t history_position = history_count, draft_cursor = 0;
    char draft[GSH_LINE_MAX] = "";
    int last_tab = 0;
    uint64_t last_activity = GetTickCount64();
    line[0] = '\0';
    printf("%s ", config.prompt);
    fflush(stdout);
    if (!GetConsoleScreenBufferInfo(output_handle, &info)) {
        windows_error("read prompt position");
        return 0;
    }
    origin = info.dwCursorPosition;
    for (;;) {
        DWORD wait = WaitForSingleObject(input_handle, 100);
        INPUT_RECORD record;
        DWORD count;
        KEY_EVENT_RECORD key;
        char character;
        if (wait == WAIT_FAILED) { windows_error("wait for keyboard"); return 0; }
        if (wait == WAIT_TIMEOUT) {
            if (gsh_idle_due(GetTickCount64(), last_activity, config.idle_seconds)) {
                if (!run_screensaver()) return 0;
                last_activity = GetTickCount64();
            }
            continue;
        }
        if (!ReadConsoleInputA(input_handle, &record, 1, &count)) {
            windows_error("read keyboard");
            return 0;
        }
        if (record.EventType == MOUSE_EVENT) {
            last_activity = GetTickCount64();
            continue;
        }
        if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            puts("");
            printf("%s ", config.prompt);
            fflush(stdout);
            if (!GetConsoleScreenBufferInfo(output_handle, &info)) {
                windows_error("read resized prompt position");
                return 0;
            }
            origin = info.dwCursorPosition;
            previous = 0;
            if (!redraw_line(&origin, line, cursor, &previous)) return 0;
            continue;
        }
        if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown) continue;
        last_activity = GetTickCount64();
        key = record.Event.KeyEvent;
        character = key.uChar.AsciiChar;
        if (key.wVirtualKeyCode == VK_TAB) {
            char first_storage[GSH_LINE_MAX], first_error[256];
            char *first_args[GSH_ARGS_MAX];
            int directories_only = 0;
            size_t saved_cursor = cursor;
            int completed;
            int first_count = gsh_parse_command(line, first_storage, sizeof(first_storage), first_args,
                                                GSH_ARGS_MAX, first_error, sizeof(first_error));
            if (first_count < 0) {
                char first_word[64];
                size_t n = strcspn(line, " \t");
                if (n < sizeof(first_word)) {
                    memcpy(first_word, line, n);
                    first_word[n] = '\0';
                    first_count = gsh_parse_command(first_word, first_storage, sizeof(first_storage), first_args,
                                                    GSH_ARGS_MAX, first_error, sizeof(first_error));
                }
            }
            if (first_count > 0) {
                unsigned expansion;
                for (expansion = 0; expansion < GSH_ALIAS_DEPTH_MAX; ++expansion) {
                    size_t index = find_alias(first_args[0]);
                    if (index == alias_count) break;
                    first_count = gsh_parse_command(aliases[index].command, first_storage, sizeof(first_storage),
                                                    first_args, GSH_ARGS_MAX, first_error, sizeof(first_error));
                    if (first_count <= 0) break;
                }
                directories_only = first_count > 0 && !strcmp(first_args[0], "cd");
            }
            if (!redraw_line(&origin, line, length, &previous)) return 0;
            puts("");
            if (!strcmp(active_backend, "powershell") &&
                (first_count <= 0 || !frontend_command(first_args[0])))
                completed = gsh_ps_complete(line, capacity, &cursor, last_tab,
                                             (key.dwControlKeyState & SHIFT_PRESSED) != 0);
            else
                completed = gsh_complete(line, capacity, &cursor, directories_only, last_tab,
                                         (key.dwControlKeyState & SHIFT_PRESSED) != 0);
            last_tab = completed == 1;
            if (!completed) cursor = saved_cursor;
            length = strlen(line);
            printf("%s ", config.prompt);
            fflush(stdout);
            if (!GetConsoleScreenBufferInfo(output_handle, &info)) {
                windows_error("read completed prompt position");
                return 0;
            }
            origin = info.dwCursorPosition;
            previous = 0;
            if (!redraw_line(&origin, line, cursor, &previous)) return 0;
            continue;
        }
        last_tab = 0;
        if ((key.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) &&
            key.wVirtualKeyCode == 'G') {
            if (!run_screensaver()) return 0;
            last_activity = GetTickCount64();
            continue;
        }
        if (key.wVirtualKeyCode == VK_RETURN) {
            if (!redraw_line(&origin, line, length, &previous)) return 0;
            puts("");
            return 1;
        }
        if (character == 3 || character == 4) {
            if (character == 4 && !length) { puts(""); return 2; }
            line[0] = '\0';
            if (!redraw_line(&origin, line, 0, &previous)) return 0;
            puts("^C");
            return 1;
        }
        if (key.wVirtualKeyCode == VK_UP || key.wVirtualKeyCode == VK_DOWN) {
            unsigned repeat;
            for (repeat = 0; repeat < key.wRepeatCount; ++repeat) {
                if (key.wVirtualKeyCode == VK_UP && history_position) {
                    if (history_position == history_count) {
                        strcpy(draft, line);
                        draft_cursor = cursor;
                    }
                    strcpy(line, history[--history_position]);
                    cursor = strlen(line);
                } else if (key.wVirtualKeyCode == VK_DOWN && history_position < history_count) {
                    ++history_position;
                    strcpy(line, history_position == history_count ? draft : history[history_position]);
                    cursor = history_position == history_count ? draft_cursor : strlen(line);
                }
            }
            length = strlen(line);
        }
        else if (key.wVirtualKeyCode == VK_LEFT && cursor) --cursor;
        else if (key.wVirtualKeyCode == VK_RIGHT && cursor < length) ++cursor;
        else if (key.wVirtualKeyCode == VK_HOME) cursor = 0;
        else if (key.wVirtualKeyCode == VK_END) cursor = length;
        else if (key.wVirtualKeyCode == VK_BACK && cursor) {
            memmove(line + cursor - 1, line + cursor, length - cursor + 1);
            --cursor;
            --length;
        } else if (key.wVirtualKeyCode == VK_DELETE && cursor < length) {
            memmove(line + cursor, line + cursor + 1, length - cursor);
            --length;
        } else if ((unsigned char)character >= 32 && (unsigned char)character != 127) {
            unsigned repeat;
            for (repeat = 0; repeat < key.wRepeatCount; ++repeat) {
                if (length + 1 >= capacity) {
                    MessageBeep(MB_ICONWARNING);
                    break;
                }
                memmove(line + cursor + 1, line + cursor, length - cursor + 1);
                line[cursor++] = character;
                ++length;
            }
        }
        if (!redraw_line(&origin, line, cursor, &previous)) return 0;
    }
}

static int external_command(int argc, char **argv)
{
    char command[GSH_LINE_MAX * 2 + 512] = "";
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process;
    DWORD code, wait;
    const char *name = strrchr(argv[0], '\\');
    int i;
    if (!gsh_windows_command(argc, argv, command, sizeof(command))) {
        fprintf(stderr, "gsh: expanded command is too long\n");
        return 1;
    }
    name = name ? name + 1 : argv[0];
    if (!_stricmp(name, "cmd") || !_stricmp(name, "cmd.exe")) {
        for (i = 1; i + 1 < argc; ++i) {
            if ((!_stricmp(argv[i], "/c") || !_stricmp(argv[i], "/k")) && i + 2 == argc) {
                char prefix[GSH_LINE_MAX * 2 + 512];
                int written;
                /* cmd uses quote stripping, not the C runtime's backslash escapes. */
                if (!gsh_windows_command(i, argv, prefix, sizeof(prefix))) {
                    fprintf(stderr, "gsh: cmd prefix is too long\n");
                    return 1;
                }
                written = snprintf(command, sizeof(command), "%s /s %s \"%s\"", prefix, argv[i], argv[i + 1]);
                if (written < 0 || (size_t)written >= sizeof(command)) {
                    fprintf(stderr, "gsh: cmd command is too long\n");
                    return 1;
                }
                break;
            }
        }
    }
    if (console_ready && !SetConsoleMode(input_handle, original_input_mode)) {
        windows_error("restore input mode for child");
        return 1;
    }
    startup.cb = sizeof(startup);
    if (!CreateProcessA(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        windows_error("start command (for .bat/.cmd files, use cmd /c)");
        if (console_ready) editing_mode();
        return 127;
    }
    CloseHandle(process.hThread);
    wait = WaitForSingleObject(process.hProcess, INFINITE);
    if (wait != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &code)) {
        windows_error("wait for command");
        code = 1;
    }
    CloseHandle(process.hProcess);
    if (console_ready && !editing_mode()) return 1;
    return (int)code;
}

static void help(void)
{
    puts("GSH - native Windows C shell\n"
         "  PowerShell mode delegates ordinary commands and syntax to PowerShell.\n"
         "  gsh-help             Show GSH help (help stays PowerShell help)\n"
         "  gsh-clear            Clear the GSH console\n"
         "  In native mode only, GSH implements these file commands itself:\n"
         "  help                 Show this help\n"
         "  cd [path]            Change directory (no argument: user profile)\n"
         "  cd -                 Switch to the previous directory\n"
         "  ls [path]            List directory contents (ll is an alias)\n"
         "  mkdir [-p] paths     Create directories; -p creates parents\n"
         "  touch paths          Create files or update timestamps\n"
         "  cp [-r] src dst      Copy file/tree, never overwrite\n"
         "  mv src dst           Move file/directory, never overwrite\n"
         "  rm [-r] paths        Delete files/directories; -r deletes contents\n"
         "  rmdir paths          Delete empty directories\n"
         "  chmod mode path      Current-user ACL: read/write/full; attribute: +w/-w\n"
         "  edit/vi file         Built-in editor (not Vim): Ctrl+S save, Ctrl+Q quit\n"
         "  less file            Built-in pager: arrows, PgUp/PgDn, / search, q quit\n"
         "  alias [name='cmd']   List, show, or define a session-wide alias\n"
         "  unalias <name>       Remove an alias\n"
         "  pwd                  Show current directory\n"
         "  clear                Clear the screen\n"
         "  theme <file>         Apply a theme for this session\n"
         "  saver [file]         Start saver, or select a preset for this session\n"
         "  reload               Reload all files from the config repository\n"
         "  status               Show the previous command's exit status\n"
         "  exit [0-255]         Exit the shell\n"
         "  Ctrl+G               Start screensaver; any key dismisses it\n"
         "  Ctrl+C               Cancel current input; Ctrl+D on empty input exits\n"
         "  Up/Down              Recall recent unique commands; Down restores draft\n"
         "  Tab/Shift+Tab        List/narrow path matches, then cycle forward/back\n"
         "  Left/Right/Home/End, Backspace/Delete edit the input line.\n"
         "External executables run directly, with inherited cwd and environment.\n"
         "Use cmd /c or powershell -Command explicitly for pipes/redirection/scripts.\n"
         "Quote arguments containing spaces with single or double quotes.");
}

static int initialize_backend(void)
{
    strcpy(active_backend, *backend_override ? backend_override : config.execution_backend);
    if (!strcmp(active_backend, "zsh")) {
        fprintf(stderr, "gsh: the zsh backend is only available in GSH for macOS; "
                        "set execution_backend to powershell or native\n");
        return 0;
    }
    session_started = 1;
    if (!strcmp(active_backend, "powershell")) {
        /* PowerShell owns ll in this mode, so Set-Alias can replace it normally. */
        alias_count = 0;
    }
    return strcmp(active_backend, "powershell") || gsh_ps_start(&config);
}

/* Preserve the rest of the line verbatim, including PowerShell operators and quoting. */
static int powershell_route(const char *line, char *expanded, size_t capacity, int *exit_requested)
{
    unsigned depth;
    if (strlen(line) >= capacity) {
        fprintf(stderr, "gsh: command exceeds the input limit\n");
        return 2;
    }
    strcpy(expanded, line);
    for (depth = 0; depth <= GSH_ALIAS_DEPTH_MAX; ++depth) {
        const char *start = expanded;
        size_t length = 0, index;
        char name[64], replacement[GSH_LINE_MAX];
        while (isspace((unsigned char)*start)) ++start;
        if (!*start) return last_status;
        while (isalnum((unsigned char)start[length]) || start[length] == '_' || start[length] == '-')
            ++length;
        if (!length || length >= sizeof(name)) break;
        if (start[length] && !isspace((unsigned char)start[length]) &&
            !strchr("|;&", start[length])) break;
        memcpy(name, start, length);
        name[length] = '\0';
        if (!strcmp(name, "gsh") && (!start[length] || isspace((unsigned char)start[length]))) {
            const char *operation = start + length;
            while (isspace((unsigned char)*operation)) ++operation;
            if (!*operation) strcpy(expanded, "gsh-help");
            else memmove(expanded, operation, strlen(operation) + 1);
            return -1;
        }
        index = find_alias(name);
        if (index < alias_count) {
            int written;
            if (depth == GSH_ALIAS_DEPTH_MAX) {
                fprintf(stderr, "gsh: alias expansion loop or excessive nesting\n");
                return 2;
            }
            written = snprintf(replacement, sizeof(replacement), "%s%s", aliases[index].command, start + length);
            if (written < 0 || (size_t)written >= sizeof(replacement) || (size_t)written >= capacity) {
                fprintf(stderr, "gsh: expanded PowerShell command is too long\n");
                return 2;
            }
            strcpy(expanded, replacement);
            continue;
        }
        if (!start[length] || isspace((unsigned char)start[length])) {
            if (frontend_command(name)) return -1;
        }
        break;
    }
    if (console_ready && !SetConsoleMode(input_handle, original_input_mode)) {
        windows_error("restore input mode for PowerShell");
        return 1;
    }
    {
        int status = gsh_ps_execute(expanded, exit_requested);
        if (console_ready && !editing_mode()) return 1;
        return status;
    }
}

static int execute_line(const char *line, int *exit_requested)
{
    char storage[GSH_LINE_MAX], error[GSH_PATH_MAX + 512];
    char expanded[GSH_LINE_MAX];
    char alias_storage[GSH_ALIAS_DEPTH_MAX][GSH_LINE_MAX];
    char *argv[GSH_ARGS_MAX];
    unsigned depth = 0;
    int argc;
    if (!strcmp(active_backend, "powershell")) {
        int status = powershell_route(line, expanded, sizeof(expanded), exit_requested);
        if (status >= 0) return status;
        line = expanded;
    }
    argc = gsh_parse_command(line, storage, sizeof(storage), argv,
                            GSH_ARGS_MAX, error, sizeof(error));
    if (argc < 0) { fprintf(stderr, "gsh: %s\n", error); return 2; }
    if (!argc) return last_status;
    for (;;) {
        size_t index = find_alias(argv[0]);
        char *replacement[GSH_ARGS_MAX];
        int count;
        if (index == alias_count) break;
        if (depth == GSH_ALIAS_DEPTH_MAX) {
            fprintf(stderr, "gsh: alias expansion loop or excessive nesting\n");
            return 2;
        }
        count = gsh_parse_command(aliases[index].command, alias_storage[depth],
                                  sizeof(alias_storage[depth]), replacement,
                                  GSH_ARGS_MAX, error, sizeof(error));
        if (count <= 0 || argc + count - 1 >= GSH_ARGS_MAX) {
            fprintf(stderr, "gsh: alias expansion exceeds the argument limit\n");
            return 2;
        }
        memmove(argv + count, argv + 1, (size_t)(argc - 1) * sizeof(argv[0]));
        memcpy(argv, replacement, (size_t)count * sizeof(argv[0]));
        argc += count - 1;
        argv[argc] = NULL;
        ++depth;
    }
    if (!strcmp(argv[0], "alias")) return alias_command(argc, argv);
    if (!strcmp(argv[0], "unalias")) {
        size_t index;
        if (argc != 2) { fprintf(stderr, "gsh: usage: unalias <name>\n"); return 2; }
        index = find_alias(argv[1]);
        if (index == alias_count) { fprintf(stderr, "gsh: alias not found: %s\n", argv[1]); return 1; }
        --alias_count;
        memmove(aliases + index, aliases + index + 1, (alias_count - index) * sizeof(aliases[0]));
        return 0;
    }
    if (!strcmp(argv[0], "ls")) {
        if (argc > 2) { fprintf(stderr, "gsh: usage: ls [path]\n"); return 2; }
        return list_directory(argc == 2 ? argv[1] : ".");
    }
    {
        int file_status = gsh_file_command(argc, argv);
        if (file_status >= 0) return file_status;
    }
    if (!strcmp(argv[0], "edit") || !strcmp(argv[0], "vi") || !strcmp(argv[0], "less")) {
        if (argc != 2) { fprintf(stderr, "gsh: usage: %s <file>\n", argv[0]); return 2; }
        if (!console_ready) { fprintf(stderr, "gsh: %s requires an interactive console\n", argv[0]); return 1; }
        return gsh_text_tool(argv[1], strcmp(argv[0], "less") != 0, input_handle, output_handle);
    }
    if (!console_ready && (!strcmp(argv[0], "theme") || !strcmp(argv[0], "saver") ||
                           !strcmp(argv[0], "reload") || !strcmp(argv[0], "clear") ||
                           !strcmp(argv[0], "gsh-clear"))) {
        fprintf(stderr, "gsh: %s requires an interactive console\n", argv[0]);
        return 1;
    }
    if (!strcmp(argv[0], "exit")) {
        char *end;
        unsigned long code = (unsigned char)last_status;
        if (argc > 2) { fprintf(stderr, "gsh: usage: exit [0-255]\n"); return 2; }
        if (argc == 2) {
            errno = 0;
            code = strtoul(argv[1], &end, 10);
            if (!*argv[1] || *end || errno || code > 255 || argv[1][0] == '-') {
                fprintf(stderr, "gsh: exit status must be 0-255\n");
                return 2;
            }
        }
        *exit_requested = 1;
        return (int)code;
    }
    if (!strcmp(argv[0], "cd")) {
        char current[GSH_PATH_MAX];
        DWORD length;
        const char *path = argc == 1 ? getenv("USERPROFILE") : argv[1];
        if (argc > 2 || !path || !*path) {
            fprintf(stderr, "gsh: usage: cd [path]; USERPROFILE must exist for cd without a path\n");
            return 2;
        }
        if (!strcmp(path, "-")) {
            if (!*previous_directory) {
                fprintf(stderr, "gsh: no previous directory\n");
                return 1;
            }
            path = previous_directory;
        }
        length = GetCurrentDirectoryA(sizeof(current), current);
        if (!length || length >= sizeof(current)) {
            fprintf(stderr, "gsh: cannot save current directory\n");
            return 1;
        }
        if (!SetCurrentDirectoryA(path)) { windows_error("change directory"); return 1; }
        strcpy(previous_directory, current);
        if (argc == 2 && !strcmp(argv[1], "-")) {
            length = GetCurrentDirectoryA(sizeof(current), current);
            if (!length || length >= sizeof(current)) { windows_error("read current directory"); return 1; }
            puts(current);
        }
        return 0;
    }
    if (!strcmp(argv[0], "theme") || !strcmp(argv[0], "saver")) {
        int is_theme = !strcmp(argv[0], "theme");
        if (!is_theme && argc == 1) return run_screensaver() ? 0 : 1;
        if (argc != 2) { fprintf(stderr, "gsh: usage: %s <file>\n", argv[0]); return 2; }
        if (is_theme) {
            GshTheme next;
            if (!gsh_load_theme(argv[1], &next, error, sizeof(error))) {
                fprintf(stderr, "gsh: %s\n", error);
                return 1;
            }
            if (!apply_theme(&next)) return 1;
            theme = next;
        } else {
            GshSaver next;
            if (!gsh_load_saver(argv[1], &next, error, sizeof(error))) {
                fprintf(stderr, "gsh: %s\n", error);
                return 1;
            }
            saver = next;
        }
        return 0;
    }
    if (!strcmp(argv[0], "help") || !strcmp(argv[0], "gsh-help") || !strcmp(argv[0], "pwd") ||
        !strcmp(argv[0], "clear") || !strcmp(argv[0], "reload") ||
        !strcmp(argv[0], "gsh-clear") || !strcmp(argv[0], "status")) {
        if (argc != 1) { fprintf(stderr, "gsh: %s takes no arguments\n", argv[0]); return 2; }
        if (!strcmp(argv[0], "help") || !strcmp(argv[0], "gsh-help")) help();
        else if (!strcmp(argv[0], "pwd")) {
            char directory[GSH_PATH_MAX];
            DWORD length = GetCurrentDirectoryA(sizeof(directory), directory);
            if (!length) { windows_error("read current directory"); return 1; }
            if (length >= sizeof(directory)) {
                fprintf(stderr, "gsh: current directory path is too long\n");
                return 1;
            }
            puts(directory);
        } else if (!strcmp(argv[0], "clear") || !strcmp(argv[0], "gsh-clear")) return clear_buffer(output_handle) ? 0 : 1;
        else if (!strcmp(argv[0], "reload")) return reload_config() ? 0 : 1;
        else printf("%d\n", last_status);
        return 0;
    }
    return external_command(argc, argv);
}

static void cleanup(void)
{
    HWND window = GetConsoleWindow();
    SetConsoleMode(input_handle, original_input_mode);
    SetConsoleMode(output_handle, original_output_mode);
    set_screen_info(output_handle, original_screen);
    SetConsoleTitleA(original_title);
    if (window) {
        SendMessageA(window, WM_SETICON, ICON_BIG, (LPARAM)original_large_icon);
        SendMessageA(window, WM_SETICON, ICON_SMALL, (LPARAM)original_small_icon);
    }
    if (custom_icon) DestroyIcon(custom_icon);
    SetConsoleCtrlHandler(control_handler, FALSE);
}

static int launch_window(char *executable, char *path)
{
    char command[GSH_PATH_MAX * 4 + 256] = "";
    char *arguments[5] = {executable, "--config", path, "--backend", backend_override};
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process;
    if (!gsh_windows_command(*backend_override ? 5 : 3, arguments, command, sizeof(command))) {
        fprintf(stderr, "gsh: window command is too long\n");
        return 1;
    }
    startup.cb = sizeof(startup);
    if (!CreateProcessA(executable, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                        NULL, NULL, &startup, &process)) {
        windows_error("open shell window");
        return 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

int main(int argc, char **argv)
{
    char executable[GSH_PATH_MAX], default_path[GSH_PATH_MAX];
    const char *requested_path = NULL, *command = NULL;
    DWORD length;
    int window = 0, i, exit_requested = 0;
    HWND hwnd;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--window")) window = 1;
        else if (!strcmp(argv[i], "--backend") && i + 1 < argc) {
            const char *backend = argv[++i];
            if (strcmp(backend, "native") && strcmp(backend, "powershell")) {
                fprintf(stderr, "gsh: --backend must be native or powershell\n");
                return 2;
            }
            strcpy(backend_override, backend);
        }
        else if (!strcmp(argv[i], "--config") && i + 1 < argc) requested_path = argv[++i];
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) command = argv[++i];
        else if (!strcmp(argv[i], "--help")) {
            puts("Usage: gsh [--window] [--config file] [--backend native|powershell] [-c command]\n"
                 "--window opens an independent native console; cannot be combined with -c.");
            return 0;
        } else {
            fprintf(stderr, "gsh: invalid argument: %s (use --help)\n", argv[i]);
            return 2;
        }
    }
    if (window && command) {
        fprintf(stderr, "gsh: --window cannot be combined with -c\n");
        return 2;
    }
    length = GetModuleFileNameA(NULL, executable, sizeof(executable));
    if (!length || length >= sizeof(executable)) {
        fprintf(stderr, "gsh: cannot resolve executable path\n");
        return 1;
    }
    if (!requested_path) {
        if (!gsh_resolve_path(executable, "..\\..\\gsh-config\\shell.ini",
                              default_path, sizeof(default_path))) {
            fprintf(stderr, "gsh: default config path is too long\n");
            return 1;
        }
        requested_path = default_path;
    }
    length = GetFullPathNameA(requested_path, sizeof(config_path), config_path, NULL);
    if (!length || length >= sizeof(config_path)) {
        fprintf(stderr, "gsh: config path is invalid or too long\n");
        return 1;
    }
    if (window) return launch_window(executable, config_path);
    input_handle = GetStdHandle(STD_INPUT_HANDLE);
    output_handle = GetStdHandle(STD_OUTPUT_HANDLE);
    original_screen.cbSize = sizeof(original_screen);
    if (!GetConsoleMode(input_handle, &original_input_mode) ||
        !GetConsoleMode(output_handle, &original_output_mode) ||
        !GetConsoleScreenBufferInfoEx(output_handle, &original_screen)) {
        if (command) {
            char error[GSH_PATH_MAX + 512];
            if (!gsh_load_config(config_path, &config, error, sizeof(error)) ||
                !gsh_load_theme(config.theme_file, &theme, error, sizeof(error)) ||
                !gsh_load_saver(config.saver_file, &saver, error, sizeof(error))) {
                fprintf(stderr, "gsh: %s\n", error);
                return 1;
            }
            if (!initialize_backend()) return 1;
            return execute_line(command, &exit_requested);
        }
        fprintf(stderr, "gsh: interactive console required; launch gsh --window\n");
        return 1;
    }
    console_ready = 1;
    GetConsoleTitleA(original_title, sizeof(original_title));
    hwnd = GetConsoleWindow();
    if (hwnd) {
        original_large_icon = (HICON)SendMessageA(hwnd, WM_GETICON, ICON_BIG, 0);
        original_small_icon = (HICON)SendMessageA(hwnd, WM_GETICON, ICON_SMALL, 0);
    }
    if (!SetConsoleCtrlHandler(control_handler, TRUE)) {
        windows_error("install Ctrl+C handler");
        return 1;
    }
    atexit(clear_history);
    atexit(cleanup);
    if (!reload_config() || !initialize_backend() || !editing_mode()) return 1;
    srand((unsigned)GetTickCount64());
    if (command) return execute_line(command, &exit_requested);
    printf("GSH | %s backend | gsh-help for GSH commands | Ctrl+G for screensaver\n", active_backend);
    while (!exit_requested) {
        char line[GSH_LINE_MAX];
        int result = read_line(line, sizeof(line));
        if (!result) return 1;
        if (result == 2) break;
        remember_command(line);
        last_status = execute_line(line, &exit_requested);
    }
    return last_status;
}
