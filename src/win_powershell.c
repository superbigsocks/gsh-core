#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <bcrypt.h>
#include "win_powershell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HANDLE pipe_handle = INVALID_HANDLE_VALUE, process_handle;
static int registered_cleanup, failed, worker_exiting;
static int transfer(void *buffer, DWORD size, int writing, DWORD timeout);
static char *completion_data, *completion_prefix, *completion_suffix;
static char *completion_matches[2048];
static size_t completion_count, completion_selection;

static int report_error(const char *operation)
{
    fprintf(stderr, "gsh: PowerShell %s failed (Windows error %lu). Session state was not reset.\n",
            operation, (unsigned long)GetLastError());
    failed = 1;
    return 0;
}

void gsh_ps_shutdown(void)
{
    free(completion_data);
    completion_data = NULL;
    completion_count = 0;
    if (pipe_handle != INVALID_HANDLE_VALUE && process_handle && !failed && !worker_exiting &&
        WaitForSingleObject(process_handle, 0) == WAIT_TIMEOUT) {
        DWORD shutdown[2] = {0, 0};
        transfer(shutdown, sizeof(shutdown), 1, 2000);
    }
    if (process_handle) {
        if (WaitForSingleObject(process_handle, 5000) == WAIT_TIMEOUT) {
            fprintf(stderr, "gsh: PowerShell did not close after disconnect; terminating this session's backend\n");
            TerminateProcess(process_handle, 1);
            WaitForSingleObject(process_handle, 5000);
        }
        CloseHandle(process_handle);
        process_handle = NULL;
    }
    if (pipe_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe_handle);
        pipe_handle = INVALID_HANDLE_VALUE;
    }
}

static int transfer(void *buffer, DWORD size, int writing, DWORD timeout)
{
    DWORD total = 0;
    while (total < size) {
        OVERLAPPED overlapped = {0};
        DWORD done = 0, code;
        HANDLE waits[2];
        int success;
        overlapped.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
        if (!overlapped.hEvent) return report_error("create transport event");
        success = writing ? WriteFile(pipe_handle, (char *)buffer + total, size - total, &done, &overlapped) :
                            ReadFile(pipe_handle, (char *)buffer + total, size - total, &done, &overlapped);
        code = GetLastError();
        if (!success && code == ERROR_IO_PENDING) {
            waits[0] = overlapped.hEvent;
            waits[1] = process_handle;
            if (WaitForMultipleObjects(2, waits, FALSE, timeout) == WAIT_OBJECT_0)
                success = GetOverlappedResult(pipe_handle, &overlapped, &done, FALSE);
            else {
                CancelIoEx(pipe_handle, &overlapped);
                GetOverlappedResult(pipe_handle, &overlapped, &done, TRUE);
                SetLastError(ERROR_BROKEN_PIPE);
            }
        } else if (!success) SetLastError(code);
        if (!success || !done) {
            code = GetLastError();
            CloseHandle(overlapped.hEvent);
            SetLastError(code);
            return report_error(writing ? "send command" : "receive result");
        }
        CloseHandle(overlapped.hEvent);
        total += done;
    }
    return 1;
}

static int read_reply(int *status, int *exit_requested, DWORD timeout)
{
    DWORD header[3];
    char utf8[GSH_PATH_MAX * 4], path[GSH_PATH_MAX];
    WCHAR wide[GSH_PATH_MAX];
    int count;
    if (!transfer(header, sizeof(header), 0, timeout)) return 0;
    if (header[1] > 1 || header[2] >= sizeof(utf8)) {
        SetLastError(ERROR_INVALID_DATA);
        return report_error("validate result");
    }
    if (!transfer(utf8, header[2], 0, timeout)) return 0;
    utf8[header[2]] = '\0';
    count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide, GSH_PATH_MAX);
    if (!count || !WideCharToMultiByte(CP_ACP, 0, wide, -1, path, sizeof(path), NULL, NULL))
        return report_error("decode working directory");
    if (!SetCurrentDirectoryA(path)) return report_error("synchronize working directory");
    *status = (int)header[0];
    *exit_requested = (int)header[1];
    worker_exiting = *exit_requested;
    return 1;
}

static int powershell_literal(const char *value, char *out, size_t size)
{
    size_t used = 0;
    if (size < 3) return 0;
    out[used++] = '\'';
    while (*value) {
        if (used + 3 >= size) return 0;
        if (*value == '\'') out[used++] = '\'';
        out[used++] = *value++;
    }
    out[used++] = '\'';
    out[used] = '\0';
    return 1;
}

int gsh_ps_start(const GshConfig *config)
{
    char name[128], full_name[160], executable[GSH_PATH_MAX], host[GSH_PATH_MAX];
    char module[GSH_PATH_MAX], directory[GSH_PATH_MAX], command[32768], bootstrap[GSH_PATH_MAX * 4 + 512];
    char quoted_host[GSH_PATH_MAX * 2 + 4], quoted_directory[GSH_PATH_MAX * 2 + 4];
    unsigned char random[16];
    char *arguments[5];
    DWORD length, code;
    OVERLAPPED connection = {0};
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process;
    HANDLE waits[2];
    int status, exiting;
    if (failed) { fprintf(stderr, "gsh: PowerShell backend is unavailable; restart GSH to create a new session\n"); return 0; }
    if (process_handle) return 1;
    if (BCryptGenRandom(NULL, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        SetLastError(ERROR_GEN_FAILURE);
        return report_error("generate pipe identity");
    }
    snprintf(name, sizeof(name), "gsh-%lu-%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x",
             (unsigned long)GetCurrentProcessId(), random[0], random[1], random[2], random[3],
             random[4], random[5], random[6], random[7], random[8], random[9], random[10],
             random[11], random[12], random[13], random[14], random[15]);
    snprintf(full_name, sizeof(full_name), "\\\\.\\pipe\\%s", name);
    length = SearchPathA(NULL, config->powershell_executable, NULL, sizeof(executable), executable, NULL);
    if (!length || length >= sizeof(executable)) return report_error("find configured executable");
    length = GetModuleFileNameA(NULL, module, sizeof(module));
    if (!length || length >= sizeof(module) ||
        !gsh_resolve_path(module, "powershell-host.cs", host, sizeof(host))) {
        SetLastError(ERROR_BAD_PATHNAME);
        return report_error("locate host script");
    }
    if (!GetCurrentDirectoryA(sizeof(directory), directory)) return report_error("read working directory");
    pipe_handle = CreateNamedPipeA(full_name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
                                   FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE |
                                   PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, NULL);
    if (pipe_handle == INVALID_HANDLE_VALUE) return report_error("create local control pipe");
    connection.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!connection.hEvent) { gsh_ps_shutdown(); return report_error("create connection event"); }
    if (ConnectNamedPipe(pipe_handle, &connection) || GetLastError() != ERROR_IO_PENDING) {
        CloseHandle(connection.hEvent);
        gsh_ps_shutdown();
        SetLastError(ERROR_INVALID_STATE);
        return report_error("prepare connection");
    }
    if (!powershell_literal(host, quoted_host, sizeof(quoted_host)) ||
        !powershell_literal(directory, quoted_directory, sizeof(quoted_directory))) {
        CancelIoEx(pipe_handle, &connection);
        GetOverlappedResult(pipe_handle, &connection, &code, TRUE);
        CloseHandle(connection.hEvent);
        gsh_ps_shutdown();
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return report_error("quote host paths");
    }
    snprintf(bootstrap, sizeof(bootstrap),
             "try { Add-Type -Path %s -ErrorAction Stop; "
             "[GshPowerShellHost]::Run('%s', %s, $Host, $PROFILE, $%s) } "
             "catch { [Console]::Error.WriteLine($_.Exception.ToString()); exit 1 }",
             quoted_host, name, quoted_directory, config->powershell_profile ? "true" : "false");
    arguments[0] = executable; arguments[1] = "-NoLogo"; arguments[2] = "-NoProfile";
    arguments[3] = "-Command"; arguments[4] = bootstrap;
    if (!gsh_windows_command(5, arguments, command, sizeof(command))) {
        CancelIoEx(pipe_handle, &connection);
        GetOverlappedResult(pipe_handle, &connection, &code, TRUE);
        CloseHandle(connection.hEvent);
        gsh_ps_shutdown();
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return report_error("construct host command");
    }
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessA(executable, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        code = GetLastError();
        CancelIoEx(pipe_handle, &connection);
        GetOverlappedResult(pipe_handle, &connection, &length, TRUE);
        CloseHandle(connection.hEvent);
        gsh_ps_shutdown();
        SetLastError(code);
        return report_error("launch host");
    }
    process_handle = process.hProcess;
    CloseHandle(process.hThread);
    if (!registered_cleanup) { atexit(gsh_ps_shutdown); registered_cleanup = 1; }
    waits[0] = connection.hEvent; waits[1] = process_handle;
    if (WaitForMultipleObjects(2, waits, FALSE, 30000) != WAIT_OBJECT_0 ||
        !GetOverlappedResult(pipe_handle, &connection, &length, FALSE)) {
        CancelIoEx(pipe_handle, &connection);
        GetOverlappedResult(pipe_handle, &connection, &length, TRUE);
        CloseHandle(connection.hEvent);
        gsh_ps_shutdown();
        SetLastError(ERROR_BROKEN_PIPE);
        return report_error("connect host");
    }
    CloseHandle(connection.hEvent);
    if (!read_reply(&status, &exiting, 30000) || status || exiting) {
        gsh_ps_shutdown();
        return 0;
    }
    return 1;
}

int gsh_ps_execute(const char *line, int *exit_requested)
{
    WCHAR wide[GSH_LINE_MAX];
    char utf8[GSH_LINE_MAX * 4];
    DWORD header[2] = {1, 0};
    int count, status;
    if (failed || !process_handle) {
        fprintf(stderr, "gsh: PowerShell session is unavailable; restart GSH rather than losing state silently\n");
        return 1;
    }
    count = MultiByteToWideChar(CP_ACP, 0, line, -1, wide, GSH_LINE_MAX);
    if (!count) { report_error("decode command"); return 1; }
    count = WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, sizeof(utf8), NULL, NULL);
    if (!count) { report_error("encode command"); return 1; }
    header[1] = (DWORD)count - 1;
    if (!transfer(header, sizeof(header), 1, INFINITE) ||
        !transfer(utf8, header[1], 1, INFINITE) || !read_reply(&status, exit_requested, INFINITE)) return 1;
    return status;
}

static int apply_completion(char *line, size_t capacity, size_t *cursor, const char *text, int directory)
{
    size_t before = strlen(completion_prefix), match = strlen(text), after = strlen(completion_suffix);
    if (before + match + after >= capacity) {
        fprintf(stderr, "gsh: PowerShell completion exceeds the input limit\n");
        return 0;
    }
    memcpy(line, completion_prefix, before);
    memcpy(line + before, text, match);
    memcpy(line + before + match, completion_suffix, after + 1);
    *cursor = before + match;
    if (directory && match && (text[match - 1] == '\'' || text[match - 1] == '"')) --*cursor;
    return 1;
}

int gsh_ps_complete(char *line, size_t capacity, size_t *cursor, int cycle, int reverse)
{
    WCHAR wide[GSH_LINE_MAX], *wide_reply;
    char request[GSH_LINE_MAX], utf8[GSH_LINE_MAX * 4], *raw, *decoded, *position, *end;
    DWORD header[2] = {2, 0}, response[3], wide_cursor;
    size_t i, common, original_token;
    int count, bytes, bare_cd;
    if (failed || !process_handle) {
        fprintf(stderr, "gsh: PowerShell completion unavailable; session was not restarted\n");
        return 0;
    }
    if (cycle && completion_count) {
        completion_selection = reverse ?
            (completion_selection ? completion_selection - 1 : completion_count - 1) :
            (completion_selection + 1) % completion_count;
        position = completion_matches[completion_selection];
        return apply_completion(line, capacity, cursor, position + 1, *position == 'D');
    }
    if (strlen(line) >= sizeof(request) || *cursor > strlen(line)) return 0;
    strcpy(request, line);
    bare_cd = !strcmp(request, "cd") && *cursor == 2;
    if (bare_cd) strcat(request, " ");
    wide_cursor = (DWORD)MultiByteToWideChar(CP_ACP, 0, request,
                  (int)*cursor + bare_cd, wide, GSH_LINE_MAX);
    count = MultiByteToWideChar(CP_ACP, 0, request, -1, wide, GSH_LINE_MAX);
    if (!count) { report_error("decode completion"); return 0; }
    count = WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, sizeof(utf8), NULL, NULL);
    if (!count) { report_error("encode completion"); return 0; }
    header[1] = (DWORD)count - 1 + sizeof(wide_cursor);
    if (!transfer(header, sizeof(header), 1, INFINITE) ||
        !transfer(&wide_cursor, sizeof(wide_cursor), 1, INFINITE) ||
        !transfer(utf8, (DWORD)count - 1, 1, INFINITE) ||
        !transfer(response, sizeof(response), 0, INFINITE)) return 0;
    if (response[1] || !response[2] || response[2] > 1024 * 1024) {
        SetLastError(ERROR_INVALID_DATA); report_error("validate completion"); return 0;
    }
    raw = malloc(response[2]);
    if (!raw) { fprintf(stderr, "gsh: cannot allocate completion reply\n"); failed = 1; return 0; }
    if (!transfer(raw, response[2], 0, INFINITE)) { free(raw); return 0; }
    if (raw[response[2] - 1]) {
        free(raw); SetLastError(ERROR_INVALID_DATA); report_error("validate completion strings"); return 0;
    }
    wide_reply = malloc((size_t)response[2] * sizeof(*wide_reply));
    if (!wide_reply) { free(raw); fprintf(stderr, "gsh: cannot allocate Unicode completions\n"); return 0; }
    count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw, (int)response[2],
                                wide_reply, (int)response[2]);
    free(raw);
    if (!count) { free(wide_reply); report_error("decode completion reply"); return 0; }
    bytes = WideCharToMultiByte(CP_ACP, 0, wide_reply, count, NULL, 0, NULL, NULL);
    decoded = malloc((size_t)bytes);
    if (!bytes || !decoded) {
        free(wide_reply); free(decoded); fprintf(stderr, "gsh: cannot allocate decoded completions\n"); return 0;
    }
    if (!WideCharToMultiByte(CP_ACP, 0, wide_reply, count, decoded, bytes, NULL, NULL)) {
        free(wide_reply); free(decoded); report_error("convert completions"); return 0;
    }
    free(wide_reply);
    if (response[0]) { fprintf(stderr, "gsh: PowerShell completion: %s\n", decoded); free(decoded); return 0; }
    free(completion_data);
    completion_data = decoded;
    completion_count = 0;
    end = decoded + bytes;
    completion_prefix = decoded;
    position = decoded + strlen(decoded) + 1;
    if (position >= end) { SetLastError(ERROR_INVALID_DATA); report_error("validate completion suffix"); return 0; }
    completion_suffix = position;
    position += strlen(position) + 1;
    while (position < end) {
        if (completion_count == 2048 || (*position != 'D' && *position != 'F')) {
            SetLastError(ERROR_INVALID_DATA); report_error("validate completion match"); return 0;
        }
        completion_matches[completion_count++] = position;
        position += strlen(position) + 1;
    }
    if (!completion_count) { puts("gsh: no PowerShell completion matches"); return 0; }
    completion_selection = reverse ? 0 : completion_count - 1;
    if (completion_count == 1) {
        position = completion_matches[0];
        return apply_completion(line, capacity, cursor, position + 1, *position == 'D') ? 2 : 0;
    }
    common = strlen(completion_matches[0] + 1);
    for (i = 0; i < completion_count; ++i) {
        size_t n = 0;
        printf("%s\n", completion_matches[i] + 1);
        while (n < common && completion_matches[0][n + 1] == completion_matches[i][n + 1]) ++n;
        common = n;
    }
    if (strlen(completion_prefix) + strlen(completion_suffix) > strlen(request)) {
        SetLastError(ERROR_INVALID_DATA); report_error("validate replacement span"); return 0;
    }
    original_token = strlen(request) - strlen(completion_prefix) - strlen(completion_suffix);
    if (common > original_token) {
        char partial[GSH_LINE_MAX];
        if (common >= sizeof(partial)) { fprintf(stderr, "gsh: common completion is too long\n"); return 0; }
        memcpy(partial, completion_matches[0] + 1, common);
        partial[common] = '\0';
        return apply_completion(line, capacity, cursor, partial, 0);
    }
    if (bare_cd) {
        if (strlen(request) >= capacity) return 0;
        strcpy(line, request);
        ++*cursor;
    }
    return 1;
}
