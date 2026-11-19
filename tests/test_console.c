#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <tlhelp32.h>

#include "gsh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char settings[MAX_PATH], theme_file[MAX_PATH], saver_file[MAX_PATH], icon_file[MAX_PATH];
static HANDLE child, input, report;
static unsigned checks;
static int report_is_console;
static unsigned history_size = 2;
static const char *test_backend = "native";
static char listing_directory[MAX_PATH], listing_file[MAX_PATH + 32];
static char editor_file[MAX_PATH], completion_a[MAX_PATH + 16], completion_b[MAX_PATH + 16];

static void write_report(const char *message)
{
    DWORD written;
    if (report_is_console) {
        FreeConsole();
        if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
            fprintf(stderr, "Cannot reattach to the parent console for test reporting\n");
            return;
        }
        report = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    if (!WriteFile(report, message, (DWORD)strlen(message), &written, NULL))
        fprintf(stderr, "Cannot write console-test report (Windows error %lu)\n",
                (unsigned long)GetLastError());
}

static void cleanup(void)
{
    if (child) {
        if (WaitForSingleObject(child, 0) == WAIT_TIMEOUT) {
            /* Only the exact child process created by this test is terminated. */
            TerminateProcess(child, 1);
            WaitForSingleObject(child, 5000);
        }
        CloseHandle(child);
    }
    if (*settings) DeleteFileA(settings);
    if (*theme_file) DeleteFileA(theme_file);
    if (*saver_file) DeleteFileA(saver_file);
    if (*icon_file) DeleteFileA(icon_file);
    if (*listing_file) DeleteFileA(listing_file);
    if (*editor_file) {
        SetFileAttributesA(editor_file, FILE_ATTRIBUTE_NORMAL);
        DeleteFileA(editor_file);
    }
    if (*completion_a) RemoveDirectoryA(completion_a);
    if (*completion_b) RemoveDirectoryA(completion_b);
    if (*listing_directory) RemoveDirectoryA(listing_directory);
    FreeConsole();
}

static void check(int condition, const char *expression, int line)
{
    ++checks;
    if (!condition) {
        char message[512];
        snprintf(message, sizeof(message), "console test line %d failed: %s (Windows error %lu)\n",
                 line, expression, (unsigned long)GetLastError());
        write_report(message);
        exit(1);
    }
}

#define CHECK(condition) check(!!(condition), #condition, __LINE__)

static void make_temp(char *path)
{
    char directory[MAX_PATH];
    DWORD length = GetTempPathA(sizeof(directory), directory);
    CHECK(length && length < sizeof(directory));
    CHECK(GetTempFileNameA(directory, "gsh", 0, path));
}

static void write_saver(const char *style)
{
    FILE *file = fopen(saver_file, "wb");
    CHECK(file != NULL);
    CHECK(fprintf(file, "style=%s\nmessage=SAVER-ACTIVE\nframe_ms=30\ncolor=10\n", style) > 0);
    CHECK(fclose(file) == 0);
}

static void write_settings(const char *title, unsigned idle)
{
    FILE *file = fopen(settings, "wb");
    CHECK(file != NULL);
    CHECK(fprintf(file, "title=%s\nprompt=TEST>\ntheme_file=%s\nsaver_file=%s\n"
                        "idle_seconds=%u\nicon_file=%s\nhistory_size=%u\nexecution_backend=%s\n",
                        title, theme_file, saver_file, idle, icon_file, history_size, test_backend) > 0);
    CHECK(fclose(file) == 0);
}

static int screen_contains(const char *text)
{
    HANDLE active = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    CONSOLE_SCREEN_BUFFER_INFO info;
    char *buffer;
    DWORD cells, read;
    COORD home = {0, 0};
    int found = 0;
    if (active == INVALID_HANDLE_VALUE) return 0;
    if (!GetConsoleScreenBufferInfo(active, &info)) { CloseHandle(active); return 0; }
    cells = (DWORD)info.dwSize.X * (DWORD)info.dwSize.Y;
    buffer = (char *)malloc((size_t)cells + 1);
    CHECK(buffer != NULL);
    if (ReadConsoleOutputCharacterA(active, buffer, cells, home, &read)) {
        buffer[read] = '\0';
        found = strstr(buffer, text) != NULL;
    }
    free(buffer);
    CloseHandle(active);
    return found;
}

static int wait_for_text(const char *text)
{
    ULONGLONG deadline = GetTickCount64() + 5000;
    do {
        if (screen_contains(text)) return 1;
        if (WaitForSingleObject(child, 0) != WAIT_TIMEOUT) return 0;
        Sleep(20);
    } while (GetTickCount64() < deadline);
    return 0;
}

static int wait_for_input(const char *expected)
{
    ULONGLONG deadline = GetTickCount64() + 5000;
    do {
        HANDLE active = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        CONSOLE_SCREEN_BUFFER_INFO info;
        char buffer[GSH_LINE_MAX + 128];
        DWORD read;
        int matches = 0;
        if (active != INVALID_HANDLE_VALUE) {
            if (GetConsoleScreenBufferInfo(active, &info)) {
                COORD row = {0, info.dwCursorPosition.Y};
                if (info.dwSize.X < (SHORT)sizeof(buffer) &&
                    ReadConsoleOutputCharacterA(active, buffer, (DWORD)info.dwSize.X, row, &read)) {
                    while (read && buffer[read - 1] == ' ') --read;
                    buffer[read] = '\0';
                    matches = !strcmp(buffer, expected);
                }
            }
            CloseHandle(active);
        }
        if (matches) return 1;
        if (WaitForSingleObject(child, 0) != WAIT_TIMEOUT) return 0;
        Sleep(20);
    } while (GetTickCount64() < deadline);
    return 0;
}

static void key(WORD virtual_key, char character, DWORD controls)
{
    INPUT_RECORD records[2] = {0};
    DWORD written;
    records[0].EventType = KEY_EVENT;
    records[0].Event.KeyEvent.bKeyDown = TRUE;
    records[0].Event.KeyEvent.wRepeatCount = 1;
    records[0].Event.KeyEvent.wVirtualKeyCode = virtual_key;
    records[0].Event.KeyEvent.uChar.AsciiChar = character;
    records[0].Event.KeyEvent.dwControlKeyState = controls;
    records[1] = records[0];
    records[1].Event.KeyEvent.bKeyDown = FALSE;
    CHECK(WriteConsoleInputA(input, records, 2, &written));
    CHECK(written == 2);
}

static void type_text(const char *text)
{
    while (*text) {
        char character = *text++;
        SHORT scan = VkKeyScanA(character);
        DWORD controls = 0;
        if (scan != -1) {
            if (scan & 0x100) controls |= SHIFT_PRESSED;
            if (scan & 0x200) controls |= LEFT_CTRL_PRESSED;
            if (scan & 0x400) controls |= LEFT_ALT_PRESSED;
        }
        if (character == '\n') controls = 0;
        key(character == '\n' ? VK_RETURN : scan == -1 ? 0 : (WORD)(scan & 0xff),
            character == '\n' ? '\r' : character, controls);
    }
}

static void wheel(int delta)
{
    INPUT_RECORD record = {0};
    DWORD written;
    record.EventType = MOUSE_EVENT;
    record.Event.MouseEvent.dwEventFlags = MOUSE_WHEELED;
    record.Event.MouseEvent.dwButtonState = (DWORD)(WORD)(SHORT)delta << 16;
    CHECK(WriteConsoleInputA(input, &record, 1, &written));
    CHECK(written == 1);
}

static void test_scrolling(HANDLE output)
{
    CONSOLE_SCREEN_BUFFER_INFO before, after;
    DWORD mode;
    CHECK(GetConsoleMode(input, &mode));
    CHECK(!(mode & ENABLE_MOUSE_INPUT));
    type_text("scroll-draft");
    CHECK(wait_for_input("TEST> scroll-draft"));
    CHECK(GetConsoleScreenBufferInfo(output, &before));
    wheel(WHEEL_DELTA / 2);
    wheel(WHEEL_DELTA / 2);
    wheel(-WHEEL_DELTA);
    key(VK_LEFT, 0, 0);
    type_text("!");
    CHECK(wait_for_input("TEST> scroll-draf!t"));
    CHECK(GetConsoleScreenBufferInfo(output, &after));
    CHECK(after.dwCursorPosition.X == before.dwCursorPosition.X);
    CHECK(after.dwCursorPosition.Y == before.dwCursorPosition.Y);
    key(VK_BACK, '\b', 0);
    CHECK(wait_for_input("TEST> scroll-draft"));
    key('G', 7, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("SAVER-ACTIVE"));
    CHECK(GetConsoleMode(input, &mode));
    CHECK(mode & ENABLE_MOUSE_INPUT);
    {
        INPUT_RECORD record = {0};
        DWORD written;
        record.EventType = MOUSE_EVENT;
        record.Event.MouseEvent.dwButtonState = FROM_LEFT_1ST_BUTTON_PRESSED;
        CHECK(WriteConsoleInputA(input, &record, 1, &written));
        CHECK(written == 1);
    }
    type_text("?");
    CHECK(wait_for_input("TEST> scroll-draf?t"));
    CHECK(GetConsoleMode(input, &mode));
    CHECK(!(mode & ENABLE_MOUSE_INPUT));
    key('C', 3, LEFT_CTRL_PRESSED);
    type_text("done");
    CHECK(wait_for_input("TEST> done"));
    key('C', 3, LEFT_CTRL_PRESSED);
}

static void check_session_command(const char *command, int expected, const char *output)
{
    HANDLE active;
    CONSOLE_SCREEN_BUFFER_INFO info;
    COORD row;
    char buffer[64], status[16];
    DWORD read;
    type_text(command);
    type_text("\nstatus\ncommand-check");
    CHECK(wait_for_input("TEST> command-check"));
    active = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(active != INVALID_HANDLE_VALUE);
    CHECK(GetConsoleScreenBufferInfo(active, &info));
    row.X = 0;
    row.Y = (SHORT)(info.dwCursorPosition.Y - 1);
    CHECK(ReadConsoleOutputCharacterA(active, buffer, sizeof(buffer) - 1, row, &read));
    CloseHandle(active);
    while (read && buffer[read - 1] == ' ') --read;
    buffer[read] = '\0';
    snprintf(status, sizeof(status), "%d", expected);
    if (strcmp(buffer, status)) {
        char detail[GSH_LINE_MAX + 256];
        snprintf(detail, sizeof(detail), "Expected status '%s', saw '%s' after '%s'\n", status, buffer, command);
        write_report(detail);
    }
    CHECK(!strcmp(buffer, status));
    if (output && !screen_contains(output)) {
        char detail[GSH_LINE_MAX + 256];
        snprintf(detail, sizeof(detail), "Missing output '%s' after '%s'\n", output, command);
        write_report(detail);
        CHECK(0);
    }
    key('C', 3, LEFT_CTRL_PRESSED);
    CHECK(wait_for_input("TEST>"));
}

static void test_shell_commands(void)
{
    char original[GSH_PATH_MAX], command[GSH_LINE_MAX];
    DWORD length = GetCurrentDirectoryA(sizeof(original), original);
    FILE *file;
    int written;
    CHECK(length && length < sizeof(original));
    make_temp(listing_directory);
    CHECK(DeleteFileA(listing_directory));
    CHECK(CreateDirectoryA(listing_directory, NULL));
    written = snprintf(listing_file, sizeof(listing_file), "%s\\unique listing marker.txt", listing_directory);
    CHECK(written > 0 && (size_t)written < sizeof(listing_file));
    file = fopen(listing_file, "wb");
    CHECK(file != NULL);
    CHECK(fclose(file) == 0);
    check_session_command("cd -", 1, NULL);
    check_session_command("alias where=pwd", 0, NULL);
    snprintf(command, sizeof(command), "cd '%s'", listing_directory);
    check_session_command(command, 0, NULL);
    check_session_command("where", 0, listing_directory);
    check_session_command("ls", 0, "unique listing marker.txt");
    check_session_command("ll", 0, "unique listing marker.txt");
    snprintf(command, sizeof(command), "cd '%s\\missing-directory'", listing_directory);
    check_session_command(command, 1, NULL);
    check_session_command("cd -", 0, original);
    check_session_command("cd -", 0, listing_directory);
    check_session_command("where", 0, listing_directory);
    check_session_command("cd -", 0, original);
    check_session_command("alias browse=ll", 0, NULL);
    snprintf(command, sizeof(command), "browse '%s'", listing_directory);
    check_session_command(command, 0, "unique listing marker.txt");
    snprintf(command, sizeof(command), "browse '%s'", listing_file);
    check_session_command(command, 0, "unique listing marker.txt");
    check_session_command("alias ret='cmd /c'", 0, NULL);
    check_session_command("ret 'exit 37'", 37, NULL);
    check_session_command("unalias ret", 0, NULL);
    snprintf(command, sizeof(command), "alias fixed='ls \"%s\"'", listing_directory);
    check_session_command(command, 0, NULL);
    check_session_command("fixed", 0, "unique listing marker.txt");
    check_session_command("alias fixed=pwd", 0, NULL);
    check_session_command("fixed", 0, original);
    check_session_command("alias loop=loop", 0, NULL);
    check_session_command("loop", 2, NULL);
    check_session_command("unalias loop", 0, NULL);
    check_session_command("unalias fixed", 0, NULL);
    check_session_command("alias fixed", 1, NULL);
}

static void test_completion_and_text(void)
{
    char command[GSH_LINE_MAX], expected[GSH_LINE_MAX], original[MAX_PATH];
    FILE *file;
    char contents[128];
    size_t count;
    CHECK(GetCurrentDirectoryA(sizeof(original), original));
    snprintf(completion_a, sizeof(completion_a), "%s\\alpha one", listing_directory);
    snprintf(completion_b, sizeof(completion_b), "%s\\alpha two", listing_directory);
    CHECK(CreateDirectoryA(completion_a, NULL));
    CHECK(CreateDirectoryA(completion_b, NULL));
    snprintf(command, sizeof(command), "cd '%s'", listing_directory);
    check_session_command(command, 0, NULL);
    type_text("cd");
    key(VK_TAB, '\t', 0);
    CHECK(wait_for_input("TEST> cd \"alpha \""));
    CHECK(screen_contains("alpha one\\"));
    CHECK(screen_contains("alpha two\\"));
    CHECK(!screen_contains("unique listing marker.txt\\"));
    key(VK_TAB, '\t', 0);
    CHECK(wait_for_input("TEST> cd \"alpha one\\\\\""));
    key(VK_TAB, '\t', SHIFT_PRESSED);
    CHECK(wait_for_input("TEST> cd \"alpha two\\\\\""));
    key('C', 3, LEFT_CTRL_PRESSED);
    type_text("cd 'alpha o");
    key(VK_TAB, '\t', 0);
    CHECK(wait_for_input("TEST> cd \"alpha one\\\\\""));
    type_text("\n");
    CHECK(wait_for_input("TEST>"));
    check_session_command("pwd", 0, completion_a);
    snprintf(command, sizeof(command), "cd '%s'", original);
    check_session_command(command, 0, NULL);
    make_temp(editor_file);
    file = fopen(editor_file, "wb");
    CHECK(file != NULL);
    CHECK(fputs("first\r\nlast\r\n", file) >= 0);
    CHECK(fclose(file) == 0);
    snprintf(command, sizeof(command), "edit '%s'\n", editor_file);
    type_text(command);
    CHECK(wait_for_text("Ctrl+S save"));
    CHECK(screen_contains("first"));
    key(VK_END, 0, LEFT_CTRL_PRESSED);
    type_text("saved text");
    key('S', 19, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Saved"));
    key('Q', 17, LEFT_CTRL_PRESSED);
    CHECK(wait_for_input("TEST>"));
    file = fopen(editor_file, "rb");
    CHECK(file != NULL);
    count = fread(contents, 1, sizeof(contents) - 1, file);
    contents[count] = '\0';
    CHECK(fclose(file) == 0);
    CHECK(!strcmp(contents, "first\r\nlast\r\nsaved text"));
    snprintf(command, sizeof(command), "vi '%s'\n", editor_file);
    type_text(command);
    CHECK(wait_for_text("Ctrl+S save"));
    type_text("discard");
    key('Q', 17, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Discard unsaved"));
    type_text("n");
    CHECK(wait_for_text("Ctrl+S save"));
    key('Q', 17, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Discard unsaved"));
    type_text("y");
    CHECK(wait_for_input("TEST>"));
    file = fopen(editor_file, "rb");
    CHECK(file != NULL);
    count = fread(contents, 1, sizeof(contents) - 1, file);
    contents[count] = '\0';
    CHECK(fclose(file) == 0);
    CHECK(!strcmp(contents, "first\r\nlast\r\nsaved text"));
    snprintf(command, sizeof(command), "less '%s'\n", editor_file);
    type_text(command);
    CHECK(wait_for_text("LESS"));
    type_text("/saved\n");
    key(VK_NEXT, 0, 0);
    type_text("q");
    CHECK(wait_for_input("TEST>"));
    CHECK(screen_contains("TEST> vi"));
    /* External edits must not be overwritten by Ctrl+S. */
    snprintf(command, sizeof(command), "edit '%s'\n", editor_file);
    type_text(command);
    CHECK(wait_for_text("Ctrl+S save"));
    type_text("pending");
    file = fopen(editor_file, "wb");
    CHECK(file != NULL);
    CHECK(fputs("external edit", file) >= 0);
    CHECK(fclose(file) == 0);
    key('S', 19, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Save refused"));
    key('Q', 17, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Discard unsaved"));
    type_text("y");
    CHECK(wait_for_input("TEST>"));
    file = fopen(editor_file, "rb");
    CHECK(file != NULL);
    count = fread(contents, 1, sizeof(contents) - 1, file);
    contents[count] = '\0';
    CHECK(fclose(file) == 0);
    CHECK(!strcmp(contents, "external edit"));
    CHECK(DeleteFileA(editor_file));
    snprintf(command, sizeof(command), "edit '%s'\n", editor_file);
    type_text(command);
    CHECK(wait_for_text("Ctrl+S save"));
    type_text("new file\n");
    key('S', 19, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Saved"));
    key('Q', 17, LEFT_CTRL_PRESSED);
    CHECK(wait_for_input("TEST>"));
    file = fopen(editor_file, "rb");
    CHECK(file != NULL);
    count = fread(contents, 1, sizeof(contents) - 1, file);
    contents[count] = '\0';
    CHECK(fclose(file) == 0);
    CHECK(!strcmp(contents, "new file\n"));
    CHECK(SetFileAttributesA(editor_file, FILE_ATTRIBUTE_READONLY));
    snprintf(command, sizeof(command), "edit '%s'\n", editor_file);
    type_text(command);
    CHECK(wait_for_text("Ctrl+S save"));
    type_text("must not save");
    key('S', 19, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Save refused: read-only"));
    key('Q', 17, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Discard unsaved"));
    type_text("y");
    CHECK(wait_for_input("TEST>"));
    CHECK(SetFileAttributesA(editor_file, FILE_ATTRIBUTE_NORMAL));
    file = fopen(editor_file, "rb");
    CHECK(file != NULL);
    count = fread(contents, 1, sizeof(contents) - 1, file);
    contents[count] = '\0';
    CHECK(fclose(file) == 0);
    CHECK(!strcmp(contents, "new file\n"));
    file = fopen(editor_file, "wb");
    CHECK(file != NULL);
    CHECK(fwrite("x\0y", 1, 3, file) == 3);
    CHECK(fclose(file) == 0);
    snprintf(command, sizeof(command), "less '%s'", editor_file);
    check_session_command(command, 1, "binary/UTF-16");
    {
        char chunk[4096];
        size_t i;
        memset(chunk, 'a', sizeof(chunk));
        file = fopen(editor_file, "wb");
        CHECK(file != NULL);
        for (i = 0; i < 4096; ++i) CHECK(fwrite(chunk, 1, sizeof(chunk), file) == sizeof(chunk));
        CHECK(fclose(file) == 0);
        snprintf(command, sizeof(command), "less '%s'\n", editor_file);
        type_text(command);
        CHECK(wait_for_text("LESS"));
        type_text("q");
        CHECK(wait_for_input("TEST>"));
        file = fopen(editor_file, "ab");
        CHECK(file != NULL);
        CHECK(fputc('a', file) != EOF);
        CHECK(fclose(file) == 0);
        snprintf(command, sizeof(command), "less '%s'", editor_file);
        check_session_command(command, 1, "up to 16 MiB");
    }
    snprintf(expected, sizeof(expected), "TEST>");
    CHECK(wait_for_input(expected));
}

static void test_powershell_session(void)
{
    char command[GSH_LINE_MAX], contents[128];
    FILE *file;
    size_t count;
    write_settings("GSH-POWERSHELL", 0);
    check_session_command("reload", 0, NULL);
    check_session_command("$gshNumber = 41", 0, NULL);
    check_session_command("$gshNumber++; 'GSH-PS-' + $gshNumber", 0, "GSH-PS-42");
    type_text("Get-Chi");
    key(VK_TAB, '\t', 0);
    CHECK(wait_for_input("TEST> Get-ChildItem"));
    key('C', 3, LEFT_CTRL_PRESSED);
    CHECK(wait_for_input("TEST>"));
    type_text("$gshNum");
    key(VK_TAB, '\t', 0);
    CHECK(wait_for_input("TEST> $gshNumber"));
    key('C', 3, LEFT_CTRL_PRESSED);
    CHECK(wait_for_input("TEST>"));
    check_session_command("function GshValue { 'GSH-FUNCTION-' + 42 }", 0, NULL);
    check_session_command("GshValue", 0, "GSH-FUNCTION-42");
    check_session_command("$env:GSH_SHELL_TEST = 'persistent'", 0, NULL);
    check_session_command("if ($env:GSH_SHELL_TEST -ne 'persistent') { throw 'lost environment' }", 0, NULL);
    check_session_command("Import-Module Microsoft.PowerShell.Archive -ErrorAction Stop", 0, NULL);
    check_session_command("Set-Alias ll Get-Location", 0, NULL);
    check_session_command("if ((Get-Command ll).Definition -ne 'Get-Location') { throw 'alias not replaceable' }", 0, NULL);
    check_session_command("Set-Alias ll Get-ChildItem", 0, NULL);
    check_session_command("alias ll", 0, "Get-ChildItem");
    check_session_command("gsh alias announce='Write-Output GSH-MACRO'", 0, NULL);
    check_session_command("announce | ForEach-Object { $_ + '-OK' }", 0, "GSH-MACRO-OK");
    check_session_command("cmd /c exit 37", 37, NULL);
    check_session_command("Get-Date | Out-Null", 0, NULL);
    check_session_command("Get-Item -LiteralPath '.\\gsh-missing-file-782ab'", 1, NULL);
    check_session_command("if ($gshNumber -ne 42) { throw 'state lost after error' }", 0, NULL);
    make_temp(listing_directory);
    CHECK(DeleteFileA(listing_directory));
    CHECK(CreateDirectoryA(listing_directory, NULL));
    snprintf(listing_file, sizeof(listing_file), "%s\\marker.txt", listing_directory);
    snprintf(command, sizeof(command), "Set-Location -LiteralPath '%s'", listing_directory);
    check_session_command(command, 0, NULL);
    check_session_command("'first' > '.\\marker.txt'; Get-Content '.\\marker.txt'", 0, "first");
    check_session_command("ll -Name | Where-Object { $_ -like '*.txt' }", 0, "marker.txt");
    type_text("Get-Content '.\\mar");
    key(VK_TAB, '\t', 0);
    type_text("\n");
    CHECK(wait_for_input("TEST>"));
    check_session_command("status", 0, NULL);
    check_session_command("Set-Content -LiteralPath '.\\marker.txt' -Value 'before' -Encoding Ascii", 0, NULL);
    type_text("edit '.\\marker.txt'\n");
    CHECK(wait_for_text("Ctrl+S save"));
    key(VK_END, 0, LEFT_CTRL_PRESSED);
    type_text("after");
    key('S', 19, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("Saved"));
    key('Q', 17, LEFT_CTRL_PRESSED);
    CHECK(wait_for_input("TEST>"));
    file = fopen(listing_file, "rb");
    CHECK(file != NULL);
    count = fread(contents, 1, sizeof(contents) - 1, file);
    contents[count] = '\0';
    CHECK(fclose(file) == 0);
    CHECK(!strcmp(contents, "before\r\nafter"));
    check_session_command("if ($gshNumber -ne 42) { throw 'state lost after editor' }", 0, NULL);
    type_text("$gshInput = Read-Host ('GSH-' + 'READ')\n");
    CHECK(wait_for_text("GSH-READ:"));
    type_text("answer\n");
    CHECK(wait_for_input("TEST>"));
    check_session_command("if ($gshInput -ne 'answer') { throw 'Read-Host failed' }", 0, NULL);
    {
        char executable[GSH_PATH_MAX], probe[GSH_PATH_MAX];
        int written;
        DWORD length = GetModuleFileNameA(NULL, executable, sizeof(executable));
        CHECK(length && length < sizeof(executable));
        CHECK(gsh_resolve_path(executable, "argv-probe.exe", probe, sizeof(probe)));
        written = snprintf(command, sizeof(command), "& '%s' --read-input\n", probe);
        CHECK(written > 0 && (size_t)written < sizeof(command));
        type_text(command);
        CHECK(wait_for_text("GSH-NATIVE-INPUT:"));
        type_text("answer\n");
        CHECK(wait_for_input("TEST>"));
        CHECK(screen_contains("GSH-NATIVE-OK"));
        check_session_command("status", 0, NULL);
    }
    type_text("Write-Output ('GSH-' + 'RUNNING'); Start-Sleep 30\n");
    CHECK(wait_for_text("GSH-RUNNING"));
    CHECK(SetConsoleCtrlHandler(NULL, TRUE));
    CHECK(GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0));
    CHECK(wait_for_input("TEST>"));
    check_session_command("if ($gshNumber -ne 42) { throw 'state lost after Ctrl+C' }", 0, NULL);
    type_text("gsh alias marker='Write-Output GSH-ALIVE'\n");
    CHECK(wait_for_input("TEST>"));
    test_backend = "native";
    write_settings("GSH-NOT-APPLIED", 0);
    check_session_command("reload", 1, "require restarting");
    test_backend = "powershell";
    write_settings("GSH-POWERSHELL", 0);
    check_session_command("marker", 0, "GSH-ALIVE");
}

static DWORD find_window_child(DWORD parent)
{
    ULONGLONG deadline = GetTickCount64() + 5000;
    do {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32 entry = {0};
        entry.dwSize = sizeof(entry);
        if (snapshot != INVALID_HANDLE_VALUE) {
            if (Process32First(snapshot, &entry)) {
                do {
                    if (entry.th32ParentProcessID == parent &&
                        !strcmp(entry.szExeFile, "gsh.exe")) {
                        DWORD pid = entry.th32ProcessID;
                        CloseHandle(snapshot);
                        return pid;
                    }
                } while (Process32Next(snapshot, &entry));
            }
            CloseHandle(snapshot);
        }
        Sleep(20);
    } while (GetTickCount64() < deadline);
    return 0;
}

int main(int argc, char **argv)
{
    char command[GSH_PATH_MAX * 3], title[256], result[256];
    char *arguments[4];
    CONSOLE_SCREEN_BUFFER_INFOEX baseline = {0}, current = {0};
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process;
    HANDLE original_output;
    FILE *file;
    DWORD mode, baseline_mode, code;
    int powershell = argc == 3 && (!strcmp(argv[2], "--powershell") || !strcmp(argv[2], "--powershell-window"));
    int own_window = argc == 3 && (!strcmp(argv[2], "--window") || !strcmp(argv[2], "--powershell-window"));
    report = GetStdHandle(STD_OUTPUT_HANDLE);
    report_is_console = GetConsoleMode(report, &mode) != 0;
    if (argc != 2 && !own_window && !powershell) {
        fprintf(stderr, "Usage: gsh-console-tests gsh.exe [--window|--powershell|--powershell-window]\n");
        return 2;
    }
    if (powershell) test_backend = "powershell";
    atexit(cleanup);
    /* Isolate the test from a user's terminal, even when launched interactively. */
    FreeConsole();
    CHECK(AllocConsole());
    ShowWindow(GetConsoleWindow(), SW_HIDE);
    input = GetStdHandle(STD_INPUT_HANDLE);
    original_output = GetStdHandle(STD_OUTPUT_HANDLE);
    CHECK(GetConsoleMode(input, &baseline_mode));
    baseline.cbSize = sizeof(baseline);
    CHECK(GetConsoleScreenBufferInfoEx(original_output, &baseline));
    make_temp(settings);
    make_temp(theme_file);
    make_temp(saver_file);
    make_temp(icon_file);
    {
        /* One 1x1 RGBA icon: ICONDIR, directory entry, DIB header, pixel, AND mask. */
        const unsigned char icon[] = {
            0,0,1,0,1,0, 1,1,0,0,1,0,32,0,48,0,0,0,22,0,0,0,
            40,0,0,0,1,0,0,0,2,0,0,0,1,0,32,0,0,0,0,0,8,0,0,0,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x56,0x34,0x12,0xff,0,0,0,0
        };
        file = fopen(icon_file, "wb");
        CHECK(file != NULL);
        CHECK(fwrite(icon, 1, sizeof(icon), file) == sizeof(icon));
        CHECK(fclose(file) == 0);
    }
    file = fopen(theme_file, "wb");
    CHECK(file != NULL);
    CHECK(fputs("background=#123456\nforeground=#abcdef\n", file) >= 0);
    CHECK(fclose(file) == 0);
    write_saver("bounce");
    write_settings("GSH-CONSOLE-TEST", 1);
    arguments[0] = argv[1];
    arguments[1] = "--config";
    arguments[2] = settings;
    arguments[3] = "--window";
    CHECK(gsh_windows_command(own_window ? 4 : 3, arguments, command, sizeof(command)));
    startup.cb = sizeof(startup);
    CHECK(CreateProcessA(argv[1], command, NULL, NULL, FALSE, 0,
                         NULL, NULL, &startup, &process));
    child = process.hProcess;
    CloseHandle(process.hThread);
    if (own_window) {
        DWORD pid = find_window_child(process.dwProcessId);
        CHECK(pid != 0);
        CHECK(WaitForSingleObject(child, 5000) == WAIT_OBJECT_0);
        CHECK(GetExitCodeProcess(child, &code) && code == 0);
        CloseHandle(child);
        child = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION |
                             PROCESS_TERMINATE, FALSE, pid);
        CHECK(child != NULL);
        FreeConsole();
        {
            ULONGLONG deadline = GetTickCount64() + 5000;
            int attached = 0;
            do {
                if (AttachConsole(pid)) { attached = 1; break; }
                if (WaitForSingleObject(child, 0) != WAIT_TIMEOUT) break;
                Sleep(20);
            } while (GetTickCount64() < deadline);
            CHECK(attached);
        }
        ShowWindow(GetConsoleWindow(), SW_HIDE);
        input = GetStdHandle(STD_INPUT_HANDLE);
        original_output = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    CHECK(wait_for_text("TEST>"));
    GetConsoleTitleA(title, sizeof(title));
    CHECK(!strcmp(title, "GSH-CONSOLE-TEST"));
    CHECK(SendMessageA(GetConsoleWindow(), WM_GETICON, ICON_BIG, 0) != 0);
    current.cbSize = sizeof(current);
    CHECK(GetConsoleScreenBufferInfoEx(original_output, &current));
    CHECK(current.ColorTable[0] == RGB(0x12, 0x34, 0x56));
    CHECK(current.ColorTable[7] == RGB(0xab, 0xcd, 0xef));
    CHECK(GetConsoleMode(input, &mode));
    CHECK(!(mode & (ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_QUICK_EDIT_MODE | ENABLE_MOUSE_INPUT)));
    if (powershell) {
        test_powershell_session();
        type_text("exit 0\n");
        CHECK(WaitForSingleObject(child, 10000) == WAIT_OBJECT_0);
        CHECK(GetExitCodeProcess(child, &code) && code == 0);
        CHECK(GetConsoleMode(input, &mode));
        if (!own_window) CHECK(mode == baseline_mode);
        CHECK(GetConsoleScreenBufferInfoEx(original_output, &current));
        if (!own_window) {
            CHECK(current.ColorTable[0] == baseline.ColorTable[0]);
            CHECK(current.ColorTable[7] == baseline.ColorTable[7]);
        }
        snprintf(result, sizeof(result), "PASS: %u PowerShell console checks (%s, state, aliases, raw syntax, editor, Read-Host, Ctrl+C)\n",
                 checks, own_window ? "own window" : "existing console");
        write_report(result);
        return 0;
    }
    key(VK_UP, 0, 0);
    key(VK_DOWN, 0, 0);
    CHECK(wait_for_input("TEST>"));
    type_text("sta");
    CHECK(wait_for_text("TEST> sta"));
    CHECK(wait_for_text("SAVER-ACTIVE"));
    key('X', 'x', 0);
    CHECK(wait_for_text("TEST> sta"));
    CHECK(!screen_contains("TEST> stax"));
    type_text("tus\n");
    CHECK(wait_for_text("TEST> status"));
    /* Disable idle while testing explicit activation and live reloading. */
    write_settings("GSH-RELOADED", 0);
    type_text("reload\n");
    {
        ULONGLONG deadline = GetTickCount64() + 5000;
        do {
            GetConsoleTitleA(title, sizeof(title));
            if (!strcmp(title, "GSH-RELOADED")) break;
            Sleep(20);
        } while (GetTickCount64() < deadline);
    }
    CHECK(!strcmp(title, "GSH-RELOADED"));
    test_shell_commands();
    test_completion_and_text();
    test_scrolling(original_output);
    key('G', 7, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("SAVER-ACTIVE"));
    key('X', 'x', 0);
    CHECK(wait_for_input("TEST>"));
    write_saver("stars");
    type_text("reload\n");
    Sleep(100);
    key('G', 7, LEFT_CTRL_PRESSED);
    CHECK(wait_for_text("*"));
    CHECK(!screen_contains("SAVER-ACTIVE"));
    key('X', 'x', 0);
    CHECK(wait_for_input("TEST>"));
    type_text("pwd\nstatus\npwd\ndraft");
    CHECK(wait_for_input("TEST> draft"));
    key(VK_LEFT, 0, 0);
    key(VK_UP, 0, 0);
    CHECK(wait_for_input("TEST> pwd"));
    key(VK_DOWN, 0, 0);
    CHECK(wait_for_input("TEST> draft"));
    type_text("!");
    CHECK(wait_for_input("TEST> draf!t"));
    key(VK_BACK, '\b', 0);
    key(VK_RIGHT, 0, 0);
    key(VK_UP, 0, 0);
    key(VK_UP, 0, 0);
    CHECK(wait_for_input("TEST> status"));
    key(VK_UP, 0, 0);
    CHECK(wait_for_input("TEST> status"));
    key(VK_DOWN, 0, 0);
    key(VK_DOWN, 0, 0);
    CHECK(wait_for_input("TEST> draft"));
    key('C', 3, LEFT_CTRL_PRESSED);
    type_text("\n \nmarker");
    CHECK(wait_for_input("TEST> marker"));
    key(VK_UP, 0, 0);
    CHECK(wait_for_input("TEST> pwd"));
    type_text(" extra");
    CHECK(wait_for_input("TEST> pwd extra"));
    key('C', 3, LEFT_CTRL_PRESSED);
    key(VK_UP, 0, 0);
    CHECK(wait_for_input("TEST> pwd"));
    key('C', 3, LEFT_CTRL_PRESSED);
    history_size = 1;
    write_settings("GSH-HISTORY-ONE", 0);
    type_text("reload\nready");
    CHECK(wait_for_input("TEST> ready"));
    key(VK_UP, 0, 0);
    CHECK(wait_for_input("TEST> reload"));
    key(VK_UP, 0, 0);
    CHECK(wait_for_input("TEST> reload"));
    key('C', 3, LEFT_CTRL_PRESSED);
    history_size = 0;
    write_settings("GSH-HISTORY-OFF", 0);
    type_text("reload\nno-history");
    CHECK(wait_for_input("TEST> no-history"));
    key(VK_UP, 0, 0);
    key(VK_DOWN, 0, 0);
    CHECK(wait_for_input("TEST> no-history"));
    key('C', 3, LEFT_CTRL_PRESSED);
    type_text("exit 0\n");
    CHECK(WaitForSingleObject(child, 5000) == WAIT_OBJECT_0);
    CHECK(GetExitCodeProcess(child, &code) && code == 0);
    CHECK(GetConsoleMode(input, &mode));
    if (!own_window) CHECK(mode == baseline_mode);
    CHECK(GetConsoleScreenBufferInfoEx(original_output, &current));
    if (!own_window) {
        CHECK(current.ColorTable[0] == baseline.ColorTable[0]);
        CHECK(current.ColorTable[7] == baseline.ColorTable[7]);
    }
    snprintf(result, sizeof(result), "PASS: %u native console checks (%s, idle, shortcut, restore, reload, colors, icon, history, scrolling, commands)\n",
             checks, own_window ? "own window" : "existing console");
    write_report(result);
    return 0;
}
