#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "gsh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

static unsigned checks;
static char fixture[GSH_PATH_MAX];
static char error[GSH_PATH_MAX + 512];

#define CHECK(expression) do { \
    ++checks; \
    if (!(expression)) { \
        fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expression); \
        remove(fixture); \
        exit(1); \
    } \
} while (0)

static void write_fixture(const char *content)
{
    FILE *file = fopen(fixture, "wb");
    CHECK(file != NULL);
    CHECK(fputs(content, file) >= 0);
    CHECK(fclose(file) == 0);
}

/* Paths come back with native separators: '\\' on Windows, '/' elsewhere. */
static int same_path(const char *actual, const char *windows_form)
{
    char expected[GSH_PATH_MAX];
    size_t i;
    if (strlen(windows_form) >= sizeof(expected)) return 0;
    for (i = 0; windows_form[i]; ++i) {
#ifdef _WIN32
        expected[i] = windows_form[i];
#else
        expected[i] = windows_form[i] == '\\' ? '/' : windows_form[i];
#endif
    }
    expected[i] = '\0';
    return !strcmp(actual, expected);
}

static int create_fixture(void)
{
#ifdef _WIN32
    char directory[MAX_PATH];
    DWORD length = GetTempPathA(sizeof(directory), directory);
    return length && length < sizeof(directory) && GetTempFileNameA(directory, "gsh", 0, fixture);
#else
    const char *directory = getenv("TMPDIR");
    int descriptor;
    if (!directory || !*directory) directory = "/tmp";
    if (snprintf(fixture, sizeof(fixture), "%s/gsh-test.XXXXXX", directory) >= (int)sizeof(fixture))
        return 0;
    descriptor = mkstemp(fixture);
    if (descriptor < 0) return 0;
    close(descriptor);
    return 1;
#endif
}

static void test_parser(void)
{
    char storage[256], *args[16], tiny[2], *few[2];
    int count;
    CHECK(gsh_parse_command(" \t ", storage, sizeof(storage), args, 16, error, sizeof(error)) == 0);
    CHECK(args[0] == NULL);
    count = gsh_parse_command("cd \"C:\\Program Files\" 'two words' \"\" ab\"cd\"",
                             storage, sizeof(storage), args, 16, error, sizeof(error));
    CHECK(count == 5);
    CHECK(!strcmp(args[0], "cd"));
    CHECK(!strcmp(args[1], "C:\\Program Files"));
    CHECK(!strcmp(args[2], "two words"));
    CHECK(!strcmp(args[3], ""));
    CHECK(!strcmp(args[4], "abcd"));
    CHECK(args[5] == NULL);
    CHECK(gsh_parse_command("\"say \\\"hello\\\"\"", storage, sizeof(storage), args, 16,
                             error, sizeof(error)) == 1);
    CHECK(!strcmp(args[0], "say \"hello\""));
    CHECK(gsh_parse_command("'broken", storage, sizeof(storage), args, 16, error, sizeof(error)) == -1);
    CHECK(strstr(error, "quote") != NULL);
    CHECK(gsh_parse_command("abc", tiny, sizeof(tiny), args, 16, error, sizeof(error)) == -1);
    CHECK(gsh_parse_command("a b", storage, sizeof(storage), few, 2, error, sizeof(error)) == -1);
    CHECK(gsh_parse_command("", storage, 0, args, 16, error, sizeof(error)) == -1);
    CHECK(gsh_parse_command("", storage, sizeof(storage), args, 0, error, sizeof(error)) == -1);
    CHECK(gsh_parse_command("a", tiny, sizeof(tiny), args, 16, error, sizeof(error)) == 1);
}

static void test_windows_quoting(void)
{
    char output[256];
    char *args[] = {"app.exe", "two words", "", "C:\\tail\\", "a\"b"};
    CHECK(gsh_windows_command(5, args, output, sizeof(output)));
    CHECK(!strcmp(output, "app.exe \"two words\" \"\" C:\\tail\\ \"a\\\"b\""));
    CHECK(!gsh_windows_command(5, args, output, 5));
    CHECK(!gsh_windows_command(5, args, output, 0));
    CHECK(gsh_windows_command(0, args, output, sizeof(output)));
    CHECK(!strcmp(output, ""));
    {
        char *trailing[] = {"C:\\two words\\"};
        CHECK(gsh_windows_command(1, trailing, output, sizeof(output)));
        CHECK(!strcmp(output, "\"C:\\two words\\\\\""));
    }
}

static void test_paths(void)
{
    char path[128];
    CHECK(gsh_resolve_path("C:\\settings\\shell.ini", "..\\themes\\dark.ini", path, sizeof(path)));
    CHECK(same_path(path, "C:\\settings\\..\\themes\\dark.ini"));
    CHECK(gsh_resolve_path("C:\\settings\\shell.ini", "D:\\theme.ini", path, sizeof(path)));
    CHECK(same_path(path, "D:\\theme.ini"));
    CHECK(gsh_resolve_path("settings/shell.ini", "../themes/dark.ini", path, sizeof(path)));
    CHECK(!strcmp(path, "settings/../themes/dark.ini"));
    CHECK(gsh_resolve_path("shell.ini", "theme.ini", path, sizeof(path)));
    CHECK(!strcmp(path, "theme.ini"));
    CHECK(gsh_resolve_path("C:\\settings\\shell.ini", "\\\\host\\share\\theme.ini", path, sizeof(path)));
    CHECK(same_path(path, "\\\\host\\share\\theme.ini"));
    CHECK(gsh_resolve_path("C:\\settings\\shell.ini", "", path, sizeof(path)));
    CHECK(!strcmp(path, ""));
    CHECK(!gsh_resolve_path("folder\\config.ini", "long.ini", path, 4));
}

static void test_config(void)
{
    GshConfig config, before;
    char expected[GSH_PATH_MAX];
    write_fixture("# comment\r\n title = My Shell \r\nprompt=gsh>\n"
                  "theme_file=..\\themes\\dark.ini\nsaver_file=..\\savers\\stars.ini\n"
                  "idle_seconds=0\nicon_file=art\\shell.ico\n");
    CHECK(gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(!strcmp(config.title, "My Shell"));
    CHECK(config.idle_seconds == 0);
    CHECK(gsh_resolve_path(fixture, "..\\themes\\dark.ini", expected, sizeof(expected)));
    CHECK(!strcmp(config.theme_file, expected));
    CHECK(gsh_resolve_path(fixture, "art\\shell.ico", expected, sizeof(expected)));
    CHECK(!strcmp(config.icon_file, expected));
    before = config;
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nidle_seconds=-1\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(!memcmp(&config, &before, sizeof(config)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nidle_seconds=86401\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nidle_seconds=86400\n");
    CHECK(gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(config.idle_seconds == 86400);
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\n");
    CHECK(gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(config.idle_seconds == 300);
    CHECK(config.history_size == 20);
    CHECK(!strcmp(config.execution_backend, "native"));
    CHECK(!strcmp(config.powershell_executable, "powershell.exe"));
    CHECK(config.powershell_profile == 0);
    CHECK(!strcmp(config.zsh_executable, "/bin/zsh"));
    CHECK(config.zsh_profile == 0);
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nexecution_backend=zsh\n"
                  "zsh_executable=/opt/zsh\nzsh_profile=1\n");
    CHECK(gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(!strcmp(config.execution_backend, "zsh"));
    CHECK(!strcmp(config.zsh_executable, "/opt/zsh"));
    CHECK(config.zsh_profile == 1);
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nzsh_executable=\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nzsh_profile=2\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nexecution_backend=powershell\n"
                  "powershell_executable=pwsh.exe\npowershell_profile=1\n");
    CHECK(gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(!strcmp(config.execution_backend, "powershell"));
    CHECK(!strcmp(config.powershell_executable, "pwsh.exe"));
    CHECK(config.powershell_profile == 1);
    before = config;
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nexecution_backend=typo\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(!memcmp(&config, &before, sizeof(config)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\npowershell_executable=\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\npowershell_profile=2\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nhistory_size=0\n");
    CHECK(gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(config.history_size == 0);
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nhistory_size=1000\n");
    CHECK(gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(config.history_size == GSH_HISTORY_MAX);
    before = config;
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nhistory_size=1001\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(!memcmp(&config, &before, sizeof(config)));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\nhistory_size=-1\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    CHECK(!strcmp(config.title, "GSH"));
    write_fixture("theme_file=t.ini\nsaver_file=s.ini\ntitle=\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
    write_fixture("theme_file=t.ini\n");
    CHECK(!gsh_load_config(fixture, &config, error, sizeof(error)));
}

static void test_theme_and_errors(void)
{
    GshTheme theme = {1, 2}, before;
    FILE *file;
    size_t i;
    write_fixture("background=#112233\nforeground=ABCDEF\n");
    CHECK(gsh_load_theme(fixture, &theme, error, sizeof(error)));
    CHECK(theme.background == 0x112233);
    CHECK(theme.foreground == 0xabcdef);
    before = theme;
    write_fixture("background=#000000\nforeground=#nope00\n");
    CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    CHECK(!memcmp(&theme, &before, sizeof(theme)));
    write_fixture("background=#fff\n");
    CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    write_fixture("background=0x1234\n");
    CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    write_fixture("unknown=1\n");
    CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    CHECK(strstr(error, "unknown key") != NULL);
    write_fixture("background=123456\nbackground=123456\n");
    CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    CHECK(strstr(error, "duplicate") != NULL);
    write_fixture("not an assignment\n");
    CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    write_fixture("; comment\n\n");
    CHECK(gsh_load_theme(fixture, &theme, error, sizeof(error)));
    CHECK(theme.background == 0x101218);
    file = fopen(fixture, "wb");
    CHECK(file != NULL);
    for (i = 0; i < GSH_PATH_MAX + 1024; ++i) {
        if (fputc('x', file) == EOF) {
            fclose(file);
            CHECK(0);
        }
    }
    CHECK(fclose(file) == 0);
    CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    CHECK(strstr(error, "too long") != NULL);
}

static void test_saver(void)
{
    GshSaver saver, before;
    write_fixture("style=stars\nframe_ms=16\ncolor=15\nmessage=hello\n");
    CHECK(gsh_load_saver(fixture, &saver, error, sizeof(error)));
    CHECK(!strcmp(saver.style, "stars"));
    CHECK(saver.frame_ms == 16 && saver.color == 15);
    before = saver;
    write_fixture("style=unknown\n");
    CHECK(!gsh_load_saver(fixture, &saver, error, sizeof(error)));
    CHECK(!memcmp(&saver, &before, sizeof(saver)));
    write_fixture("frame_ms=15\n");
    CHECK(!gsh_load_saver(fixture, &saver, error, sizeof(error)));
    write_fixture("frame_ms=1001\n");
    CHECK(!gsh_load_saver(fixture, &saver, error, sizeof(error)));
    write_fixture("color=16\n");
    CHECK(!gsh_load_saver(fixture, &saver, error, sizeof(error)));
    write_fixture("message=\n");
    CHECK(!gsh_load_saver(fixture, &saver, error, sizeof(error)));
    write_fixture("frame_ms=9999999999999999999999999999999\n");
    CHECK(!gsh_load_saver(fixture, &saver, error, sizeof(error)));
    write_fixture("");
    CHECK(gsh_load_saver(fixture, &saver, error, sizeof(error)));
    CHECK(!strcmp(saver.style, "bounce") && saver.frame_ms == 80);
}

static void test_idle(void)
{
    CHECK(!gsh_idle_due(999, 0, 1));
    CHECK(gsh_idle_due(1000, 0, 1));
    CHECK(gsh_idle_due(1001, 0, 1));
    CHECK(!gsh_idle_due(100000, 0, 0));
    CHECK(!gsh_idle_due(10, 20, 1));
    CHECK(!gsh_idle_due(86400009, 10, 86400));
    CHECK(gsh_idle_due(86400010, 10, 86400));
    CHECK(gsh_idle_due(UINT64_MAX, UINT64_MAX - 1000, 1));
}

int main(void)
{
    if (!create_fixture()) {
        fprintf(stderr, "Cannot create a test fixture\n");
        return 1;
    }
    test_parser();
    test_windows_quoting();
    test_paths();
    test_config();
    test_theme_and_errors();
    test_saver();
    test_idle();
    CHECK(remove(fixture) == 0);
    {
        GshTheme theme;
        CHECK(!gsh_load_theme(fixture, &theme, error, sizeof(error)));
    }
    printf("PASS: %u checks across 7 unit-test groups\n", checks);
    return 0;
}
