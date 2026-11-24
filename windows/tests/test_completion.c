#define WIN32_LEAN_AND_MEAN
#include "win_tools.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
static char root[MAX_PATH], original[GSH_PATH_MAX];
static unsigned limit_files;

static void cleanup(void)
{
    SetCurrentDirectoryA(original);
    {
        const char *names[] = {"alpha.txt", "alps.txt", "with space.txt", "o'brien.txt"};
        size_t i;
        char path[MAX_PATH + 32];
        for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            snprintf(path, sizeof(path), "%s\\%s", root, names[i]);
            DeleteFileA(path);
        }
        snprintf(path, sizeof(path), "%s\\folder space", root);
        RemoveDirectoryA(path);
        for (i = 0; i < limit_files; ++i) {
            snprintf(path, sizeof(path), "%s\\cap%04u", root, (unsigned)i);
            DeleteFileA(path);
        }
    }
    RemoveDirectoryA(root);
}

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { fprintf(stderr, "completion line %d failed: %s\n", __LINE__, #condition); exit(1); } \
} while (0)

static void parsed(const char *line, int argc, const char *path)
{
    char storage[GSH_LINE_MAX], error[256], *args[GSH_ARGS_MAX];
    CHECK(gsh_parse_command(line, storage, sizeof(storage), args, GSH_ARGS_MAX,
                            error, sizeof(error)) == argc);
    CHECK(!strcmp(args[1], path));
}

int main(void)
{
    char temp[MAX_PATH], line[GSH_LINE_MAX];
    const char *names[] = {"alpha.txt", "alps.txt", "with space.txt", "o'brien.txt"};
    size_t i, cursor;
    CHECK(GetCurrentDirectoryA(sizeof(original), original));
    CHECK(GetTempPathA(sizeof(temp), temp));
    CHECK(GetTempFileNameA(temp, "gsh", 0, root));
    CHECK(DeleteFileA(root));
    CHECK(CreateDirectoryA(root, NULL));
    atexit(cleanup);
    CHECK(SetCurrentDirectoryA(root));
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        FILE *file = fopen(names[i], "wb");
        CHECK(file != NULL);
        CHECK(fclose(file) == 0);
    }
    CHECK(CreateDirectoryA("folder space", NULL));
    strcpy(line, "cd");
    cursor = strlen(line);
    CHECK(gsh_complete(line, sizeof(line), &cursor, 1, 0, 0) == 2);
    parsed(line, 2, "folder space\\");
    CHECK(line[cursor] == '"');
    strcpy(line, "ls a");
    cursor = strlen(line);
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 0, 0) == 1);
    CHECK(!strcmp(line, "ls alp"));
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 1, 0) == 1);
    parsed(line, 2, "alpha.txt");
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 1, 1) == 1);
    parsed(line, 2, "alps.txt");
    strcpy(line, "ls 'with s");
    cursor = strlen(line);
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 0, 0) == 2);
    parsed(line, 2, "with space.txt");
    strcpy(line, "cp 'with s' destination");
    cursor = strlen("cp 'with s");
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 0, 0) == 2);
    parsed(line, 3, "with space.txt");
    CHECK(strstr(line, " destination") != NULL);
    strcpy(line, "ls o");
    cursor = strlen(line);
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 0, 0) == 2);
    parsed(line, 2, "o'brien.txt");
    strcpy(line, "ls AL");
    cursor = strlen(line);
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 0, 0) == 1);
    CHECK(!strcmp(line, "ls alp"));
    strcpy(line, "cd a");
    cursor = strlen(line);
    CHECK(gsh_complete(line, sizeof(line), &cursor, 1, 0, 0) == 0);
    CHECK(!strcmp(line, "cd a"));
    strcpy(line, "ls with");
    cursor = strlen(line);
    CHECK(!gsh_complete(line, 8, &cursor, 0, 0, 0));
    CHECK(!strcmp(line, "ls with"));
    strcpy(line, "ls 'folder space\\");
    cursor = strlen(line);
    CHECK(!gsh_complete(line, sizeof(line), &cursor, 0, 0, 0));
    CHECK(!strcmp(line, "ls 'folder space\\"));
    for (i = 0; i < 2049; ++i) {
        char name[32];
        HANDLE file;
        snprintf(name, sizeof(name), "cap%04u", (unsigned)i);
        file = CreateFileA(name, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        CHECK(file != INVALID_HANDLE_VALUE);
        ++limit_files;
        CHECK(CloseHandle(file));
    }
    strcpy(line, "ls cap");
    cursor = strlen(line);
    CHECK(!gsh_complete(line, sizeof(line), &cursor, 0, 0, 0));
    CHECK(!strcmp(line, "ls cap"));
    strcpy(line, "ls cap2048");
    cursor = strlen(line);
    CHECK(gsh_complete(line, sizeof(line), &cursor, 0, 0, 0) == 2);
    parsed(line, 2, "cap2048");
    printf("PASS: %u path completion unit checks\n", checks);
    return 0;
}
