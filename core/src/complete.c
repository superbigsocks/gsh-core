#include "gsh_shell.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* macOS and Windows filesystems are case-insensitive by default. */
static int prefix_match(const char *text, const char *prefix)
{
    for (; *prefix; ++text, ++prefix)
        if (tolower((unsigned char)*text) != tolower((unsigned char)*prefix)) return 0;
    return 1;
}

int gsh_token_at(const char *line, size_t cursor, int quote_style, GshToken *token)
{
    size_t i = 0, used = 0, words = 0;
    int in_token = 0;
    char quote = 0;
    memset(token, 0, sizeof(*token));
    for (i = 0; i < cursor && line[i]; ++i) {
        char c = line[i];
        if (!quote && (isspace((unsigned char)c) || strchr("|;&", c))) {
            if (in_token) ++words;
            if (strchr("|;&", c)) words = 0;
            in_token = 0;
            continue;
        }
        if (!in_token) {
            in_token = 1;
            token->start = i;
            token->quote = 0;
            used = 0;
        }
        if ((c == '"' || c == '\'') && (!quote || quote == c)) {
            if (!quote && used == 0 && token->start == i) token->quote = c;
            quote = quote ? 0 : c;
            continue;
        }
        if (c == '\\' && !quote && quote_style == GSH_QUOTE_POSIX && i + 1 < cursor) {
            c = line[++i];
        } else if (c == '\\' && quote == '"' && i + 1 < cursor && (line[i + 1] == '"' || line[i + 1] == '\\')) {
            c = line[++i];
        }
        if (used + 1 >= sizeof(token->word)) return 0;
        token->word[used++] = c;
    }
    if (!in_token) token->start = cursor;
    token->word[used] = '\0';
    token->first_word = words == 0;
    return 1;
}

typedef struct {
    const char *prefix;
    const char *directory_text;
    int directories_only;
    GshList *out;
    int failed;
} PathSearch;

static int add_path_match(const char *name, int kind, void *context)
{
    PathSearch *search = context;
    char candidate[GSH_PATH_MAX];
    int written;
    if (!prefix_match(name, search->prefix)) return 1;
    if (name[0] == '.' && search->prefix[0] != '.') return 1;
    if (search->directories_only && kind != GSH_PATH_DIRECTORY) return 1;
    written = snprintf(candidate, sizeof(candidate), "%s%s%s", search->directory_text, name,
                       kind == GSH_PATH_DIRECTORY ? GSH_SEPARATOR_TEXT : "");
    if (written < 0 || (size_t)written >= sizeof(candidate)) return 1;
    if (search->out->count >= GSH_COMPLETION_MAX || !gsh_list_add(search->out, candidate)) {
        search->failed = 1;
        return 0;
    }
    return 1;
}

int gsh_complete_paths(const char *word, int directories_only, GshList *out)
{
    char directory_text[GSH_PATH_MAX], directory[GSH_PATH_MAX];
    const char *slash = NULL, *cursor;
    PathSearch search;
    for (cursor = word; *cursor; ++cursor) if (gsh_is_separator(*cursor)) slash = cursor;
    if (slash) {
        size_t length = (size_t)(slash - word + 1);
        if (length >= sizeof(directory_text)) return 0;
        memcpy(directory_text, word, length);
        directory_text[length] = '\0';
        search.prefix = slash + 1;
    } else {
        directory_text[0] = '\0';
        search.prefix = word;
    }
    if (directory_text[0] == '~' && (gsh_is_separator(directory_text[1]))) {
        const char *home = gsh_home();
        snprintf(directory, sizeof(directory), "%s%s", home ? home : "", directory_text + 1);
    } else snprintf(directory, sizeof(directory), "%s", *directory_text ? directory_text : ".");
    search.directory_text = directory_text;
    search.directories_only = directories_only;
    search.out = out;
    search.failed = 0;
    if (!gsh_list_directory(directory, add_path_match, &search)) return 1;
    gsh_list_sort_unique(out);
    return !search.failed;
}

typedef struct {
    const char *prefix;
    const char *directory;
    GshList *out;
} CommandSearch;

static int add_command_match(const char *name, int kind, void *context)
{
    CommandSearch *search = context;
    char path[GSH_PATH_MAX], trimmed[GSH_PATH_MAX];
    if (kind == GSH_PATH_DIRECTORY || !prefix_match(name, search->prefix)) return 1;
    snprintf(path, sizeof(path), "%s%s%s", search->directory, GSH_SEPARATOR_TEXT, name);
    if (!gsh_is_executable(path)) return 1;
    snprintf(trimmed, sizeof(trimmed), "%s", name);
#ifdef _WIN32
    {
        char *extension = strrchr(trimmed, '.');
        if (extension && !_stricmp(extension, ".exe")) *extension = '\0';
    }
#endif
    return search->out->count < GSH_COMPLETION_MAX * 4 && gsh_list_add(search->out, trimmed);
}

int gsh_complete_commands(const char *word, GshList *out)
{
#ifdef _WIN32
    const char delimiter = ';';
#else
    const char delimiter = ':';
#endif
    const char *path = getenv("PATH"), *start;
    char directory[GSH_PATH_MAX];
    CommandSearch search;
    if (!path || !*word) return 1;
    search.prefix = word;
    search.out = out;
    for (start = path; *start;) {
        const char *end = strchr(start, delimiter);
        size_t length = end ? (size_t)(end - start) : strlen(start);
        if (length && length < sizeof(directory)) {
            memcpy(directory, start, length);
            directory[length] = '\0';
            search.directory = directory;
            gsh_list_directory(directory, add_command_match, &search);
        }
        if (!end) break;
        start = end + 1;
    }
    return 1;
}

int gsh_complete_words(const char *word, const char *const *words, size_t count, GshList *out)
{
    size_t i;
    for (i = 0; i < count; ++i)
        if (!strncmp(words[i], word, strlen(word)) && !gsh_list_add(out, words[i])) return 0;
    return 1;
}

size_t gsh_common_prefix(const GshList *list)
{
    size_t length, i;
    if (!list->count) return 0;
    length = strlen(list->items[0]);
    for (i = 1; i < list->count; ++i) {
        size_t j = 0;
        while (j < length && list->items[i][j] &&
               tolower((unsigned char)list->items[i][j]) == tolower((unsigned char)list->items[0][j])) ++j;
        length = j;
    }
    return length;
}

static int needs_quotes(const char *text, int quote_style)
{
    const char *special = quote_style == GSH_QUOTE_POSIX ? " \t'\"\\$`!&|;<>()[]{}*?#~=%^" : " \t'\"";
    for (; *text; ++text) if (strchr(special, *text)) return 1;
    return 0;
}

int gsh_complete_apply(char *line, size_t capacity, size_t *cursor, const GshToken *token,
                       const char *candidate, int final, int quote_style)
{
    char replacement[GSH_LINE_MAX * 2];
    size_t used = 0, tail_length = strlen(line + *cursor), length;
    size_t candidate_length = strlen(candidate);
    char quote = token->quote;
    int directory = candidate_length && gsh_is_separator(candidate[candidate_length - 1]);
    const char *c;
    if (!quote && needs_quotes(candidate, quote_style))
        quote = quote_style == GSH_QUOTE_POSIX ? 0 : (strchr(candidate, '\'') ? '"' : '\'');
    if (quote) replacement[used++] = quote;
    for (c = candidate; *c && used + 4 < sizeof(replacement); ++c) {
        if (!quote && quote_style == GSH_QUOTE_POSIX && strchr(" \t'\"\\$`!&|;<>()[]{}*?#=%^", *c))
            replacement[used++] = '\\';
        else if (!quote && quote_style == GSH_QUOTE_POSIX && *c == '~' && c != candidate)
            replacement[used++] = '\\';
        else if (quote == '"' && (*c == '"' || *c == '\\') &&
                 (quote_style == GSH_QUOTE_POSIX || *c == '"'))
            replacement[used++] = '\\';
        replacement[used++] = *c;
    }
    if (final && !directory) {
        if (quote) replacement[used++] = quote;
        replacement[used++] = ' ';
    }
    replacement[used] = '\0';
    length = token->start + used + tail_length;
    if (length >= capacity) return 0;
    memmove(line + token->start + used, line + *cursor, tail_length + 1);
    memcpy(line + token->start, replacement, used);
    *cursor = token->start + used;
    return 1;
}
