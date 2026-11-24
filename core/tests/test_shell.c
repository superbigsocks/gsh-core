#include "gsh_shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;

#define CHECK(expression) do { \
    ++checks; \
    if (!(expression)) { \
        fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expression); \
        exit(1); \
    } \
} while (0)

static void test_list(void)
{
    GshList list = {0};
    CHECK(gsh_list_add(&list, "beta"));
    CHECK(gsh_list_add(&list, "alpha"));
    CHECK(gsh_list_add(&list, "beta"));
    CHECK(gsh_list_add(&list, "alphabet"));
    gsh_list_sort_unique(&list);
    CHECK(list.count == 3);
    CHECK(!strcmp(list.items[0], "alpha") && !strcmp(list.items[2], "beta"));
    gsh_list_free(&list);
    CHECK(list.count == 0 && list.items == NULL);
    CHECK(gsh_list_add(&list, "alpha"));
    CHECK(gsh_list_add(&list, "alphabet"));
    CHECK(gsh_common_prefix(&list) == 5);
    gsh_list_free(&list);
}

static void test_history(void)
{
    GshHistory history = {0};
    gsh_history_set_limit(&history, 3);
    gsh_history_add(&history, "one");
    gsh_history_add(&history, "two");
    gsh_history_add(&history, "");
    gsh_history_add(&history, "one");
    CHECK(history.count == 2);
    CHECK(!strcmp(history.entries[0], "two") && !strcmp(history.entries[1], "one"));
    gsh_history_add(&history, "three");
    gsh_history_add(&history, "four");
    CHECK(history.count == 3);
    CHECK(!strcmp(history.entries[0], "one") && !strcmp(history.entries[2], "four"));
    gsh_history_set_limit(&history, 1);
    CHECK(history.count == 1 && !strcmp(history.entries[0], "four"));
    gsh_history_clear(&history);
    CHECK(history.count == 0);
    gsh_history_set_limit(&history, 0);
    gsh_history_add(&history, "ignored");
    CHECK(history.count == 0);
}

static void test_aliases(void)
{
    static GshAliases aliases;
    static char storage[GSH_ALIAS_DEPTH_MAX][GSH_LINE_MAX];
    char error[256], out[GSH_LINE_MAX];
    char *argv[GSH_ARGS_MAX] = {"ll", "/tmp", NULL};
    int argc;
    CHECK(gsh_alias_valid_name("ll") && gsh_alias_valid_name("git-st"));
    CHECK(!gsh_alias_valid_name("") && !gsh_alias_valid_name("a b") && !gsh_alias_valid_name("a=b"));
    CHECK(gsh_alias_set(&aliases, "ls", "ls -G", error, sizeof(error)));
    CHECK(gsh_alias_set(&aliases, "ll", "ls -l", error, sizeof(error)));
    CHECK(!gsh_alias_set(&aliases, "bad name", "x", error, sizeof(error)));
    CHECK(gsh_alias_find(&aliases, "ll") != NULL);

    /* Text expansion keeps the rest of the line and stops at self-references. */
    CHECK(gsh_alias_expand_text(&aliases, "ll /tmp | wc -l", out, sizeof(out), error, sizeof(error)) == 1);
    CHECK(!strcmp(out, "ls -G -l /tmp | wc -l"));
    CHECK(gsh_alias_expand_text(&aliases, "  ls", out, sizeof(out), error, sizeof(error)) == 1);
    CHECK(strstr(out, "ls -G") != NULL);
    CHECK(gsh_alias_expand_text(&aliases, "echo ll", out, sizeof(out), error, sizeof(error)) == 0);

    argc = gsh_alias_expand_argv(&aliases, 2, argv, storage, error, sizeof(error));
    CHECK(argc == 4);
    CHECK(!strcmp(argv[0], "ls") && !strcmp(argv[1], "-G") && !strcmp(argv[2], "-l"));
    CHECK(!strcmp(argv[3], "/tmp") && argv[4] == NULL);

    CHECK(gsh_alias_set(&aliases, "loop1", "loop2", error, sizeof(error)));
    CHECK(gsh_alias_set(&aliases, "loop2", "loop1", error, sizeof(error)));
    {
        char *looping[GSH_ARGS_MAX] = {"loop1", NULL};
        argc = gsh_alias_expand_argv(&aliases, 1, looping, storage, error, sizeof(error));
        CHECK(argc == 1 && !strcmp(looping[0], "loop1"));
    }
    CHECK(gsh_alias_remove(&aliases, "loop1"));
    CHECK(!gsh_alias_remove(&aliases, "loop1"));
}

static void test_tokens(void)
{
    GshToken token;
    const char *line = "cat 'my fi";
    CHECK(gsh_token_at(line, strlen(line), GSH_QUOTE_POSIX, &token));
    CHECK(token.start == 4 && token.quote == '\'' && !token.first_word);
    CHECK(!strcmp(token.word, "my fi"));
    line = "ech";
    CHECK(gsh_token_at(line, 3, GSH_QUOTE_POSIX, &token));
    CHECK(token.first_word && !strcmp(token.word, "ech"));
    line = "ls | gr";
    CHECK(gsh_token_at(line, strlen(line), GSH_QUOTE_POSIX, &token));
    CHECK(token.first_word && !strcmp(token.word, "gr"));
    line = "ls a\\ b";
    CHECK(gsh_token_at(line, strlen(line), GSH_QUOTE_POSIX, &token));
    CHECK(!strcmp(token.word, "a b"));
}

static void test_apply(void)
{
    GshToken token;
    char line[64] = "cat my";
    size_t cursor = strlen(line);
    CHECK(gsh_token_at(line, cursor, GSH_QUOTE_POSIX, &token));
    CHECK(gsh_complete_apply(line, sizeof(line), &cursor, &token, "my file.txt", 1, GSH_QUOTE_POSIX));
    CHECK(!strcmp(line, "cat 'my file.txt' ") || !strcmp(line, "cat my\\ file.txt "));
    CHECK(cursor == strlen(line));

    strcpy(line, "cd sr");
    cursor = strlen(line);
    CHECK(gsh_token_at(line, cursor, GSH_QUOTE_POSIX, &token));
    CHECK(gsh_complete_apply(line, sizeof(line), &cursor, &token, "src/", 1, GSH_QUOTE_POSIX));
    CHECK(!strcmp(line, "cd src/"));

    strcpy(line, "x");
    cursor = 1;
    CHECK(gsh_token_at(line, cursor, GSH_QUOTE_POSIX, &token));
    CHECK(!gsh_complete_apply(line, 4, &cursor, &token, "xxxxxxxx", 1, GSH_QUOTE_POSIX));
    CHECK(!strcmp(line, "x"));
}

static void test_words(void)
{
    static const char *const words[] = {"theme", "then", "exit"};
    GshList list = {0};
    CHECK(gsh_complete_words("th", words, 3, &list));
    CHECK(list.count == 2);
    gsh_list_free(&list);
    CHECK(gsh_reserved_command("gsh") && gsh_reserved_command("exit"));
    CHECK(!gsh_reserved_command("ls"));
}

int main(void)
{
    test_list();
    test_history();
    test_aliases();
    test_tokens();
    test_apply();
    test_words();
    printf("PASS: %u checks across 6 shell test groups\n", checks);
    return 0;
}
