#define WIN32_LEAN_AND_MEAN
#include "win_tools.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MATCH_LIMIT 2048

typedef struct {
    char name[MAX_PATH];
    int directory;
} Match;

static Match matches[MATCH_LIMIT];
static size_t match_count, selection, token_start, token_end;
static char base[GSH_LINE_MAX], directory[GSH_PATH_MAX];

static int compare_matches(const void *a, const void *b)
{
    return _stricmp(((const Match *)a)->name, ((const Match *)b)->name);
}

static int replace_token(char *line, size_t capacity, size_t *cursor,
                         const char *name, int is_directory)
{
    char value[GSH_PATH_MAX], quoted[GSH_LINE_MAX];
    size_t used = 0, i, length, suffix = strlen(base + token_end);
    int written = snprintf(value, sizeof(value), "%s%s%s", directory, name, is_directory ? "\\" : "");
    int quote;
    if (written < 0 || (size_t)written >= sizeof(value)) {
        fprintf(stderr, "gsh: completion path is too long\n");
        return 0;
    }
    quote = strpbrk(value, " \t'\"") != NULL;
    if (quote) quoted[used++] = '"';
    for (i = 0; value[i]; ++i) {
        if (quote && (value[i] == '"' || value[i] == '\\')) {
            if (used + 2 >= sizeof(quoted)) break;
            quoted[used++] = '\\';
        }
        if (used + 1 >= sizeof(quoted)) break;
        quoted[used++] = value[i];
    }
    if (value[i] || used + 2 >= sizeof(quoted)) {
        fprintf(stderr, "gsh: quoted completion is too long\n");
        return 0;
    }
    if (quote) quoted[used++] = '"';
    quoted[used] = '\0';
    length = token_start + used + suffix;
    if (length >= capacity) { fprintf(stderr, "gsh: completion exceeds command limit\n"); return 0; }
    memcpy(line, base, token_start);
    memcpy(line + token_start, quoted, used);
    memcpy(line + token_start + used, base + token_end, suffix + 1);
    *cursor = token_start + used;
    /* Keep directory continuations inside the closing quote. */
    if (quote && is_directory) {
        --*cursor;
    }
    return 1;
}

int gsh_complete(char *line, size_t capacity, size_t *cursor, int directories_only,
                 int cycle, int reverse)
{
    char decoded[GSH_PATH_MAX], pattern[GSH_PATH_MAX], prefix[MAX_PATH];
    size_t i, used = 0, common;
    char quote = 0;
    WIN32_FIND_DATAA entry;
    HANDLE search;
    DWORD code;
    if (cycle && match_count) {
        if (reverse) selection = selection ? selection - 1 : match_count - 1;
        else selection = (selection + 1) % match_count;
        return replace_token(line, capacity, cursor, matches[selection].name, matches[selection].directory);
    }
    match_count = 0;
    if (*cursor >= sizeof(base) || strlen(line) >= sizeof(base)) return 0;
    strcpy(base, line);
    /* Bare "cd<Tab>" is equivalent to "cd <Tab>". */
    if (directories_only && *cursor == strlen(line) && !strpbrk(line, " \t")) {
        if (*cursor + 1 >= capacity) return 0;
        base[(*cursor)++] = ' ';
        base[*cursor] = '\0';
    }
    token_start = 0;
    for (i = 0; i < *cursor; ++i) {
        char c = base[i];
        if (c == '\\' && quote == '"' && (base[i + 1] == '"' || base[i + 1] == '\\')) {
            ++i;
            continue;
        }
        if ((c == '\'' || c == '"') && (!quote || c == quote)) quote = quote ? 0 : c;
        else if (!quote && isspace((unsigned char)c)) token_start = i + 1;
    }
    quote = 0;
    for (i = token_start; i < *cursor; ++i) {
        char c = base[i];
        if ((c == '\'' || c == '"') && (!quote || c == quote)) { quote = quote ? 0 : c; continue; }
        if (c == '\\' && quote == '"' && i + 1 < *cursor &&
            (base[i + 1] == '"' || base[i + 1] == '\\')) c = base[++i];
        if (used + 1 >= sizeof(decoded)) { fprintf(stderr, "gsh: completion prefix is too long\n"); return 0; }
        decoded[used++] = c;
    }
    decoded[used] = '\0';
    token_end = *cursor;
    while (base[token_end]) {
        char c = base[token_end];
        if (!quote && isspace((unsigned char)c)) break;
        if ((c == '\'' || c == '"') && (!quote || c == quote)) quote = quote ? 0 : c;
        else if (c == '\\' && quote == '"' &&
                 (base[token_end + 1] == '"' || base[token_end + 1] == '\\')) ++token_end;
        ++token_end;
    }
    {
        char *slash = strrchr(decoded, '\\'), *forward = strrchr(decoded, '/');
        if (forward && (!slash || forward > slash)) slash = forward;
        if (slash) {
            size_t path_length = (size_t)(slash - decoded + 1);
            memcpy(directory, decoded, path_length);
            directory[path_length] = '\0';
            if (strlen(slash + 1) >= sizeof(prefix)) return 0;
            strcpy(prefix, slash + 1);
        } else {
            directory[0] = '\0';
            if (strlen(decoded) >= sizeof(prefix)) return 0;
            strcpy(prefix, decoded);
            if (isalpha((unsigned char)decoded[0]) && decoded[1] == ':') {
                directory[0] = decoded[0];
                directory[1] = ':';
                directory[2] = '\0';
                strcpy(prefix, decoded + 2);
            }
        }
    }
    if (strpbrk(directory, "*?") || strpbrk(prefix, "*?")) {
        fprintf(stderr, "gsh: completion expects a path prefix, not a wildcard\n");
        return 0;
    }
    if (snprintf(pattern, sizeof(pattern), "%s*", *directory ? directory : ".\\") >= (int)sizeof(pattern))
        return 0;
    search = FindFirstFileA(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "gsh: cannot complete this directory (Windows error %lu)\n",
                (unsigned long)GetLastError());
        return 0;
    }
    do {
        if (!strcmp(entry.cFileName, ".") || !strcmp(entry.cFileName, "..") ||
            _strnicmp(entry.cFileName, prefix, strlen(prefix)) ||
            (directories_only && !(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))) continue;
        if (match_count == MATCH_LIMIT) {
            FindClose(search);
            fprintf(stderr, "gsh: more than %d matches; type a narrower prefix\n", MATCH_LIMIT);
            match_count = 0;
            return 0;
        }
        strcpy(matches[match_count].name, entry.cFileName);
        matches[match_count++].directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    } while (FindNextFileA(search, &entry));
    code = GetLastError();
    FindClose(search);
    if (code != ERROR_NO_MORE_FILES) {
        fprintf(stderr, "gsh: completion enumeration failed (Windows error %lu)\n", (unsigned long)code);
        match_count = 0;
        return 0;
    }
    if (!match_count) { puts("gsh: no matching paths"); return 0; }
    qsort(matches, match_count, sizeof(matches[0]), compare_matches);
    selection = reverse ? 0 : match_count - 1;
    if (match_count == 1)
        return replace_token(line, capacity, cursor, matches[0].name, matches[0].directory) ? 2 : 0;
    for (i = 0; i < match_count; ++i)
        printf("%s%s\n", matches[i].name, matches[i].directory ? "\\" : "");
    common = strlen(matches[0].name);
    for (i = 1; i < match_count; ++i) {
        size_t n = 0;
        while (n < common && tolower((unsigned char)matches[0].name[n]) ==
                             tolower((unsigned char)matches[i].name[n])) ++n;
        common = n;
    }
    if (common > strlen(prefix)) {
        char partial[MAX_PATH];
        memcpy(partial, matches[0].name, common);
        partial[common] = '\0';
        return replace_token(line, capacity, cursor, partial, 0);
    }
    strcpy(line, base);
    return 1;
}
