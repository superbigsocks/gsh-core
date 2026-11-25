#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "win_powershell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
static char fixture[MAX_PATH], original[GSH_PATH_MAX], file[MAX_PATH + 32];
static char subdirectory[MAX_PATH + 32], plain_directory[MAX_PATH + 32];

static void cleanup(void)
{
    gsh_ps_shutdown();
    SetCurrentDirectoryA(original);
    if (*file) DeleteFileA(file);
    if (*subdirectory) RemoveDirectoryA(subdirectory);
    if (*plain_directory) RemoveDirectoryA(plain_directory);
    if (*fixture) RemoveDirectoryA(fixture);
}

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { fprintf(stderr, "PowerShell line %d failed: %s\n", __LINE__, #condition); exit(1); } \
} while (0)

static void command(const char *text, int expected)
{
    int exiting = 0;
    int status = gsh_ps_execute(text, &exiting);
    if (status != expected)
        fprintf(stderr, "PowerShell status %d, expected %d for: %s\n", status, expected, text);
    CHECK(status == expected);
    CHECK(!exiting);
}

int main(int argc, char **argv)
{
    GshConfig config = {0};
    char temporary[MAX_PATH], script[GSH_LINE_MAX], current[GSH_PATH_MAX], contents[128];
    FILE *stream;
    int exiting = 0;
    CHECK(GetCurrentDirectoryA(sizeof(original), original));
    atexit(cleanup);
    strcpy(config.powershell_executable, "powershell.exe");
    if (argc == 2 && !strcmp(argv[1], "--missing")) {
        strcpy(config.powershell_executable, "gsh-no-such-powershell-30a9.exe");
        CHECK(!gsh_ps_start(&config));
        CHECK(!gsh_ps_start(&config));
        puts("PASS: missing backend is reported without a fallback");
        return 0;
    }
    CHECK(gsh_ps_start(&config));
    if (argc == 2 && !strcmp(argv[1], "--crash")) {
        CHECK(gsh_ps_execute("Stop-Process -Id $PID -Force", &exiting) == 1);
        CHECK(gsh_ps_execute("'must not restart a lost session'", &exiting) == 1);
        puts("PASS: failed backend is not silently restarted");
        return 0;
    }
    CHECK(GetTempPathA(sizeof(temporary), temporary));
    CHECK(GetTempFileNameA(temporary, "gsh", 0, fixture));
    CHECK(DeleteFileA(fixture));
    CHECK(CreateDirectoryA(fixture, NULL));
    snprintf(file, sizeof(file), "%s\\pipeline.txt", fixture);
    command("$gshNumber = 41", 0);
    command("$gshNumber++", 0);
    command("if ($gshNumber -ne 42) { throw 'lost variable' }", 0);
    command("function GshAnswer { 42 }", 0);
    command("if ((GshAnswer) -ne 42) { throw 'lost function' }", 0);
    command("Set-Alias gshdate Get-Date", 0);
    command("if ((Get-Command gshdate).Definition -ne 'Get-Date') { throw 'lost alias' }", 0);
    command("$env:GSH_BACKEND_TEST = 'persistent environment'", 0);
    command("cmd /c 'if not defined GSH_BACKEND_TEST exit 4'", 0);
    command("if ($env:GSH_BACKEND_TEST -ne 'persistent environment') { throw 'lost environment' }", 0);
    command("Import-Module Microsoft.PowerShell.Management", 0);
    command("cmd /c exit 37", 37);
    command("Get-Date | Out-Null", 0);
    command("Get-Item -LiteralPath 'gsh-file-not-present-742a'", 1);
    command("Write-Error 'expected test error'", 1);
    command("gsh-command-not-present-742a", 1);
    command("if (", 1);
    command("if ($gshNumber -ne 42) { throw 'lost state after error' }", 0);
    snprintf(script, sizeof(script), "Set-Location -LiteralPath '%s'", fixture);
    command(script, 0);
    CHECK(GetCurrentDirectoryA(sizeof(current), current));
    CHECK(!_stricmp(current, fixture));
    command("@('alpha', 'beta') | Where-Object { $_ -like 'a*' } | Set-Content -LiteralPath '.\\pipeline.txt'", 0);
    stream = fopen(file, "r");
    CHECK(stream != NULL);
    CHECK(fgets(contents, sizeof(contents), stream));
    CHECK(fclose(stream) == 0);
    CHECK(!strcmp(contents, "alpha\n"));
    {
        char line[GSH_LINE_MAX];
        size_t cursor;
        strcpy(line, "Get-Chi");
        cursor = strlen(line);
        CHECK(gsh_ps_complete(line, sizeof(line), &cursor, 0, 0) == 2);
        CHECK(!strcmp(line, "Get-ChildItem"));
        strcpy(line, "Get-ChildItem -Na");
        cursor = strlen(line);
        CHECK(gsh_ps_complete(line, sizeof(line), &cursor, 0, 0) == 2);
        CHECK(strstr(line, "-Name") != NULL);
        strcpy(line, "$gshNum");
        cursor = strlen(line);
        CHECK(gsh_ps_complete(line, sizeof(line), &cursor, 0, 0) == 2);
        CHECK(!strcmp(line, "$gshNumber"));
        strcpy(line, "Get-Content 'pipe' | Out-Null");
        cursor = strlen("Get-Content 'pipe");
        CHECK(gsh_ps_complete(line, sizeof(line), &cursor, 0, 0) == 2);
        CHECK(strstr(line, " | Out-Null") != NULL);
        command(line, 0);
        snprintf(subdirectory, sizeof(subdirectory), "%s\\folder space", fixture);
        CHECK(CreateDirectoryA(subdirectory, NULL));
        snprintf(plain_directory, sizeof(plain_directory), "%s\\plain", fixture);
        CHECK(CreateDirectoryA(plain_directory, NULL));
        strcpy(line, "cd");
        cursor = strlen(line);
        CHECK(gsh_ps_complete(line, sizeof(line), &cursor, 0, 0) == 1);
        CHECK(!strncmp(line, "cd ", 3));
        strcpy(line, "cd fold");
        cursor = strlen(line);
        CHECK(gsh_ps_complete(line, sizeof(line), &cursor, 0, 0) == 2);
        CHECK(strstr(line, "folder space") != NULL);
        command(line, 0);
        CHECK(GetCurrentDirectoryA(sizeof(current), current));
        CHECK(!_stricmp(current, subdirectory));
        command(script, 0);
    }
    command("'redirected content' > '.\\pipeline.txt'", 0);
    command("if ((Get-Content '.\\pipeline.txt') -ne 'redirected content') { throw 'bad redirection' }", 0);
    command("Set-Location HKCU:\\", 0);
    command("if ((Get-Location).Provider.Name -ne 'Registry') { throw 'lost provider' }", 0);
    snprintf(script, sizeof(script), "Set-Location -LiteralPath '%s'", fixture);
    command(script, 0);
    CHECK(gsh_ps_execute("'exit from PowerShell'; exit 23", &exiting) == 23);
    CHECK(exiting);
    gsh_ps_shutdown();
    printf("PASS: %u persistent PowerShell checks\n", checks);
    return 0;
}
