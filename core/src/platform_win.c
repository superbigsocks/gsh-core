#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>

#include "gsh_platform.h"
#include "gsh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

static char error_text[512];
static HANDLE input_handle, output_handle;
static DWORD original_input_mode, original_output_mode;
static UINT original_output_cp;
static int terminal_ready, mouse_enabled;
/* UTF-8 bytes of the last character, delivered one per gsh_term_read_key call. */
static char pending[4];
static int pending_count, pending_index;

static int set_error(const char *operation)
{
    char message[384] = "";
    DWORD code = GetLastError();
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0,
                   message, sizeof(message), NULL);
    message[strcspn(message, "\r\n")] = '\0';
    snprintf(error_text, sizeof(error_text), "%s: %s", operation, message);
    return 0;
}

const char *gsh_error(void) { return error_text; }

int gsh_term_open(void)
{
    input_handle = GetStdHandle(STD_INPUT_HANDLE);
    output_handle = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(input_handle, &original_input_mode) ||
        !GetConsoleMode(output_handle, &original_output_mode)) return 0;
    if (!SetConsoleMode(output_handle, original_output_mode | ENABLE_PROCESSED_OUTPUT |
                                           ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
        set_error("enable virtual terminal output (Windows 10 or later is required)");
        return 0;
    }
    original_output_cp = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);
    terminal_ready = 1;
    return 1;
}

int gsh_term_raw(int enable)
{
    DWORD mode;
    if (!terminal_ready) return 0;
    if (!enable) {
        if (!SetConsoleMode(input_handle, original_input_mode)) return set_error("restore console input");
        return 1;
    }
    mode = (original_input_mode | ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT) &
           ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT |
                    ENABLE_QUICK_EDIT_MODE | ENABLE_VIRTUAL_TERMINAL_INPUT);
    if (mouse_enabled) mode |= ENABLE_MOUSE_INPUT;
    else mode &= ~(DWORD)ENABLE_MOUSE_INPUT;
    if (!SetConsoleMode(input_handle, mode)) return set_error("set console input mode");
    return 1;
}

void gsh_term_close(void)
{
    if (!terminal_ready) return;
    SetConsoleMode(input_handle, original_input_mode);
    SetConsoleMode(output_handle, original_output_mode);
    if (original_output_cp) SetConsoleOutputCP(original_output_cp);
}

int gsh_term_size(int *columns, int *rows)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(output_handle, &info)) {
        *columns = 80;
        *rows = 24;
        return 0;
    }
    *columns = info.srWindow.Right - info.srWindow.Left + 1;
    *rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    return 1;
}

int gsh_term_read_key(int timeout_ms)
{
    uint64_t deadline = timeout_ms < 0 ? 0 : gsh_now_ms() + (uint64_t)timeout_ms;
    if (pending_index < pending_count) return (unsigned char)pending[pending_index++];
    for (;;) {
        INPUT_RECORD record;
        DWORD count, wait = INFINITE;
        if (timeout_ms >= 0) {
            uint64_t now = gsh_now_ms();
            wait = now >= deadline ? 0 : (DWORD)(deadline - now);
        }
        switch (WaitForSingleObject(input_handle, wait)) {
        case WAIT_OBJECT_0: break;
        case WAIT_TIMEOUT: return GSH_KEY_TIMEOUT;
        default: return GSH_KEY_ERROR;
        }
        if (!ReadConsoleInputW(input_handle, &record, 1, &count)) return GSH_KEY_ERROR;
        if (record.EventType == WINDOW_BUFFER_SIZE_EVENT) return GSH_KEY_RESIZE;
        if (record.EventType == MOUSE_EVENT) {
            if (mouse_enabled && record.Event.MouseEvent.dwButtonState) return GSH_KEY_MOUSE;
            continue;
        }
        if (record.EventType == KEY_EVENT && record.Event.KeyEvent.bKeyDown) {
            KEY_EVENT_RECORD *key = &record.Event.KeyEvent;
            int control = (key->dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
            int shift = (key->dwControlKeyState & SHIFT_PRESSED) != 0;
            WCHAR wide = key->uChar.UnicodeChar;
            switch (key->wVirtualKeyCode) {
            case VK_UP: return GSH_KEY_UP;
            case VK_DOWN: return GSH_KEY_DOWN;
            case VK_LEFT: return GSH_KEY_LEFT;
            case VK_RIGHT: return GSH_KEY_RIGHT;
            case VK_HOME: return control ? GSH_KEY_CTRL_HOME : GSH_KEY_HOME;
            case VK_END: return control ? GSH_KEY_CTRL_END : GSH_KEY_END;
            case VK_DELETE: return GSH_KEY_DELETE;
            case VK_PRIOR: return GSH_KEY_PAGE_UP;
            case VK_NEXT: return GSH_KEY_PAGE_DOWN;
            case VK_TAB: return shift ? GSH_KEY_BACKTAB : '\t';
            case VK_RETURN: return '\r';
            case VK_BACK: return 127;
            case VK_ESCAPE: return 27;
            default: break;
            }
            if (!wide) continue;
            pending_count = WideCharToMultiByte(CP_UTF8, 0, &wide, 1, pending, sizeof(pending),
                                                NULL, NULL);
            if (pending_count <= 0) { pending_count = pending_index = 0; continue; }
            pending_index = 1;
            return (unsigned char)pending[0];
        }
    }
}

int gsh_term_mouse(int enable)
{
    mouse_enabled = enable;
    return gsh_term_raw(1);
}

void gsh_term_write(const char *data, size_t length)
{
    DWORD written;
    while (length) {
        DWORD chunk = length > 65536 ? 65536 : (DWORD)length;
        if (!WriteFile(output_handle ? output_handle : GetStdHandle(STD_OUTPUT_HANDLE),
                       data, chunk, &written, NULL) || !written) return;
        data += written;
        length -= written;
    }
}

void gsh_term_puts(const char *text) { gsh_term_write(text, strlen(text)); }

int gsh_get_cwd(char *out, size_t size)
{
    DWORD length = GetCurrentDirectoryA((DWORD)size, out);
    if (!length) return set_error("read current directory");
    if (length >= size) {
        snprintf(error_text, sizeof(error_text), "current directory path is too long");
        return 0;
    }
    return 1;
}

int gsh_set_cwd(const char *path)
{
    if (!SetCurrentDirectoryA(path)) return set_error(path);
    return 1;
}

const char *gsh_home(void) { return getenv("USERPROFILE"); }

int gsh_full_path(const char *path, char *out, size_t size)
{
    DWORD length = GetFullPathNameA(path, (DWORD)size, out, NULL);
    if (!length) return set_error(path);
    if (length >= size) {
        snprintf(error_text, sizeof(error_text), "path is too long");
        return 0;
    }
    return 1;
}

int gsh_canonical_path(const char *path, char *out, size_t size)
{
    char final_path[GSH_PATH_MAX];
    HANDLE file = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD length;
    const char *result = final_path;
    if (file == INVALID_HANDLE_VALUE) return set_error(path);
    length = GetFinalPathNameByHandleA(file, final_path, sizeof(final_path), FILE_NAME_NORMALIZED);
    CloseHandle(file);
    if (!length || length >= sizeof(final_path)) return set_error(path);
    if (!strncmp(final_path, "\\\\?\\UNC\\", 8)) {
        final_path[6] = '\\';
        result = final_path + 6;
    } else if (!strncmp(final_path, "\\\\?\\", 4)) result = final_path + 4;
    if (strlen(result) >= size) {
        snprintf(error_text, sizeof(error_text), "path is too long");
        return 0;
    }
    strcpy(out, result);
    return 1;
}

int gsh_path_kind(const char *path)
{
    DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) return GSH_PATH_MISSING;
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) return GSH_PATH_LINK;
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) return GSH_PATH_DIRECTORY;
    return GSH_PATH_FILE;
}

int gsh_is_separator(char c) { return c == '\\' || c == '/'; }

int gsh_make_directory(const char *path)
{
    if (!CreateDirectoryA(path, NULL)) return set_error(path);
    return 1;
}

int gsh_touch(const char *path)
{
    FILETIME now;
    HANDLE file = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_ALWAYS, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (file == INVALID_HANDLE_VALUE) return set_error(path);
    GetSystemTimeAsFileTime(&now);
    if (!SetFileTime(file, NULL, &now, &now)) {
        set_error(path);
        CloseHandle(file);
        return 0;
    }
    CloseHandle(file);
    return 1;
}

int gsh_copy_file(const char *source, const char *destination)
{
    if (!CopyFileA(source, destination, TRUE)) return set_error("copy");
    return 1;
}

int gsh_move(const char *source, const char *destination)
{
    if (!MoveFileExA(source, destination, MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
        return set_error("move");
    return 1;
}

int gsh_remove_file(const char *path)
{
    if (!DeleteFileA(path)) return set_error(path);
    return 1;
}

int gsh_remove_directory(const char *path)
{
    if (!RemoveDirectoryA(path)) return set_error(path);
    return 1;
}

int gsh_list_directory(const char *path, GshDirectoryVisitor visit, void *context)
{
    char pattern[GSH_PATH_MAX];
    WIN32_FIND_DATAA entry;
    HANDLE search;
    size_t length = strlen(path);
    DWORD code;
    snprintf(pattern, sizeof(pattern), "%s%s*", path,
             length && gsh_is_separator(path[length - 1]) ? "" : "\\");
    search = FindFirstFileA(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return 1;
        return set_error(path);
    }
    do {
        int kind = entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? GSH_PATH_DIRECTORY : GSH_PATH_FILE;
        if (!strcmp(entry.cFileName, ".") || !strcmp(entry.cFileName, "..")) continue;
        if (!visit(entry.cFileName, kind, context)) { FindClose(search); return 1; }
    } while (FindNextFileA(search, &entry));
    code = GetLastError();
    FindClose(search);
    if (code != ERROR_NO_MORE_FILES) {
        SetLastError(code);
        return set_error(path);
    }
    return 1;
}

int gsh_executable_path(char *out, size_t size)
{
    DWORD length = GetModuleFileNameA(NULL, out, (DWORD)size);
    if (!length || length >= size) return set_error("resolve executable");
    return 1;
}

int gsh_is_executable(const char *path)
{
    const char *extension = strrchr(path, '.');
    if (gsh_path_kind(path) != GSH_PATH_FILE || !extension) return 0;
    return !_stricmp(extension, ".exe") || !_stricmp(extension, ".com");
}

int gsh_run_program(int argc, char **argv)
{
    char command[32768];
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    DWORD code = 1;
    if (!gsh_windows_command(argc, argv, command, sizeof(command))) {
        snprintf(error_text, sizeof(error_text), "command line is too long");
        return -1;
    }
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    if (!CreateProcessA(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        set_error(argv[0]);
        return -1;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return (int)code;
}

uint64_t gsh_now_ms(void) { return GetTickCount64(); }

void gsh_sleep_ms(unsigned milliseconds) { Sleep(milliseconds); }

#else
typedef int gsh_platform_win_unused;
#endif
