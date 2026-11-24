#include "gsh_shell.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(char *error, size_t size, const char *message)
{
    if (size) snprintf(error, size, "%s", message);
    return 0;
}

int gsh_list_add(GshList *list, const char *text)
{
    char *copy;
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 32;
        char **items = realloc(list->items, capacity * sizeof(*items));
        if (!items) return 0;
        list->items = items;
        list->capacity = capacity;
    }
    copy = malloc(strlen(text) + 1);
    if (!copy) return 0;
    strcpy(copy, text);
    list->items[list->count++] = copy;
    return 1;
}

static int compare_text(const void *left, const void *right)
{
    return strcmp(*(char *const *)left, *(char *const *)right);
}

void gsh_list_sort_unique(GshList *list)
{
    size_t read, write = 0;
    if (!list->count) return;
    qsort(list->items, list->count, sizeof(list->items[0]), compare_text);
    for (read = 0; read < list->count; ++read) {
        if (write && !strcmp(list->items[write - 1], list->items[read])) free(list->items[read]);
        else list->items[write++] = list->items[read];
    }
    list->count = write;
}

void gsh_list_free(GshList *list)
{
    size_t i;
    for (i = 0; i < list->count; ++i) free(list->items[i]);
    free(list->items);
    list->items = NULL;
    list->count = list->capacity = 0;
}

static void history_remove(GshHistory *history, size_t index)
{
    free(history->entries[index]);
    --history->count;
    memmove(history->entries + index, history->entries + index + 1,
            (history->count - index) * sizeof(history->entries[0]));
}

void gsh_history_set_limit(GshHistory *history, size_t limit)
{
    if (limit > GSH_HISTORY_MAX) limit = GSH_HISTORY_MAX;
    history->limit = limit;
    while (history->count > limit) history_remove(history, 0);
}

void gsh_history_add(GshHistory *history, const char *line)
{
    const char *content = line;
    char *entry;
    size_t index;
    while (isspace((unsigned char)*content)) ++content;
    if (!*content || !history->limit) return;
    for (index = 0; index < history->count; ++index) {
        if (!strcmp(history->entries[index], line)) {
            entry = history->entries[index];
            memmove(history->entries + index, history->entries + index + 1,
                    (history->count - index - 1) * sizeof(history->entries[0]));
            history->entries[history->count - 1] = entry;
            return;
        }
    }
    entry = malloc(strlen(line) + 1);
    if (!entry) return;
    strcpy(entry, line);
    if (history->count == history->limit) history_remove(history, 0);
    history->entries[history->count++] = entry;
}

void gsh_history_clear(GshHistory *history)
{
    while (history->count) history_remove(history, history->count - 1);
}

int gsh_alias_valid_name(const char *name)
{
    size_t i;
    if (!*name || strlen(name) >= sizeof(((GshAlias *)0)->name) ||
        !(isalpha((unsigned char)*name) || *name == '_')) return 0;
    for (i = 0; name[i]; ++i)
        if (!(isalnum((unsigned char)name[i]) || name[i] == '_' || name[i] == '-')) return 0;
    return 1;
}

GshAlias *gsh_alias_find(GshAliases *aliases, const char *name)
{
    size_t i;
    for (i = 0; i < aliases->count; ++i)
        if (!strcmp(aliases->items[i].name, name)) return &aliases->items[i];
    return NULL;
}

int gsh_alias_set(GshAliases *aliases, const char *name, const char *command,
                  char *error, size_t error_size)
{
    GshAlias *alias;
    const char *content = command;
    if (!gsh_alias_valid_name(name)) return fail(error, error_size, "invalid alias name");
    while (isspace((unsigned char)*content)) ++content;
    if (!*content) return fail(error, error_size, "alias must contain a nonempty command");
    if (strlen(command) >= sizeof(aliases->items[0].command))
        return fail(error, error_size, "alias command is too long");
    alias = gsh_alias_find(aliases, name);
    if (!alias) {
        if (aliases->count == GSH_ALIASES_MAX) return fail(error, error_size, "alias limit is 64");
        alias = &aliases->items[aliases->count++];
        strcpy(alias->name, name);
    }
    strcpy(alias->command, command);
    return 1;
}

int gsh_alias_remove(GshAliases *aliases, const char *name)
{
    GshAlias *alias = gsh_alias_find(aliases, name);
    size_t index;
    if (!alias) return 0;
    index = (size_t)(alias - aliases->items);
    --aliases->count;
    memmove(alias, alias + 1, (aliases->count - index) * sizeof(*alias));
    return 1;
}

int gsh_alias_expand_argv(GshAliases *aliases, int argc, char **argv,
                          char storage[][GSH_LINE_MAX], char *error, size_t error_size)
{
    unsigned depth = 0, i;
    const GshAlias *seen[GSH_ALIAS_DEPTH_MAX];
    while (argc > 0) {
        GshAlias *alias = gsh_alias_find(aliases, argv[0]);
        char *replacement[GSH_ARGS_MAX];
        int count, repeated = 0;
        if (!alias) break;
        /* Like POSIX shells, an alias is not expanded again inside its own expansion. */
        for (i = 0; i < depth; ++i) if (seen[i] == alias) repeated = 1;
        if (repeated) break;
        if (depth == GSH_ALIAS_DEPTH_MAX) {
            fail(error, error_size, "alias expansion loop or excessive nesting");
            return -1;
        }
        count = gsh_parse_command(alias->command, storage[depth], GSH_LINE_MAX, replacement,
                                  GSH_ARGS_MAX, error, error_size);
        if (count <= 0 || argc + count - 1 >= GSH_ARGS_MAX) {
            fail(error, error_size, "alias expansion exceeds the argument limit");
            return -1;
        }
        memmove(argv + count, argv + 1, (size_t)(argc - 1) * sizeof(argv[0]));
        memcpy(argv, replacement, (size_t)count * sizeof(argv[0]));
        argc += count - 1;
        argv[argc] = NULL;
        seen[depth++] = alias;
    }
    return argc;
}

int gsh_alias_expand_text(GshAliases *aliases, const char *line, char *out, size_t size,
                          char *error, size_t error_size)
{
    unsigned depth, i;
    int expanded = 0;
    const GshAlias *seen[GSH_ALIAS_DEPTH_MAX + 1];
    if (strlen(line) >= size) {
        fail(error, error_size, "command exceeds the input limit");
        return -1;
    }
    strcpy(out, line);
    for (depth = 0;; ++depth) {
        char name[64], replacement[GSH_LINE_MAX];
        const char *start = out;
        size_t length = 0, offset;
        GshAlias *alias;
        int written;
        while (isspace((unsigned char)*start)) ++start;
        while (isalnum((unsigned char)start[length]) || start[length] == '_' || start[length] == '-')
            ++length;
        if (!length || length >= sizeof(name)) break;
        if (start[length] && !isspace((unsigned char)start[length]) &&
            !strchr("|;&", start[length])) break;
        memcpy(name, start, length);
        name[length] = '\0';
        alias = gsh_alias_find(aliases, name);
        if (!alias) break;
        /* Like POSIX shells, a name is not re-expanded (alias ls='ls -G' works). */
        for (i = 0; i < depth && seen[i] != alias; ++i) {}
        if (i < depth) break;
        if (depth == GSH_ALIAS_DEPTH_MAX) {
            fail(error, error_size, "alias expansion exceeds 16 levels");
            return -1;
        }
        seen[depth] = alias;
        offset = (size_t)(start - out);
        written = snprintf(replacement, sizeof(replacement), "%.*s%s%s", (int)offset, out,
                           alias->command, start + length);
        if (written < 0 || (size_t)written >= sizeof(replacement) || (size_t)written >= size) {
            fail(error, error_size, "expanded command is too long");
            return -1;
        }
        strcpy(out, replacement);
        expanded = 1;
    }
    return expanded;
}
