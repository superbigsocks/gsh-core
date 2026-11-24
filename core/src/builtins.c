#include "gsh_shell.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define compare_paths _strnicmp
#else
#include <strings.h>
#include <unistd.h>
#define compare_paths strncasecmp
#endif

#define GSH_TREE_DEPTH_MAX 128

const char *const gsh_builtin_names[] = {
    "alias", "cat", "cd", "clear", "cp", "echo", "exit", "gsh", "gsh-clear", "gsh-help",
    "help", "history", "ls", "mkdir", "mv", "pwd", "reload", "rm", "rmdir", "saver",
    "status", "theme", "touch", "unalias"
};
const size_t gsh_builtin_count = sizeof(gsh_builtin_names) / sizeof(gsh_builtin_names[0]);

int gsh_reserved_command(const char *name)
{
    static const char *const names[] = {"gsh", "gsh-help", "gsh-clear", "theme", "saver",
                                        "reload", "status", "exit"};
    size_t i;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(name, names[i])) return 1;
    return 0;
}

static int report(const char *what)
{
    fprintf(stderr, "gsh: %s\n", what);
    return 1;
}

static int platform_failure(void) { return report(gsh_error()); }

static int usage(const char *text)
{
    fprintf(stderr, "gsh: usage: %s\n", text);
    return 2;
}

static int join_path(const char *directory, const char *name, char *out, size_t size)
{
    size_t length = strlen(directory);
    int written = snprintf(out, size, "%s%s%s", directory,
                           length && gsh_is_separator(directory[length - 1]) ? "" : GSH_SEPARATOR_TEXT,
                           name);
    if (written < 0 || (size_t)written >= size) {
        report("path is too long");
        return 0;
    }
    return 1;
}

static const char *base_name(const char *path)
{
    const char *name = path;
    size_t length = strlen(path), i;
    while (length > 1 && gsh_is_separator(path[length - 1])) --length;
    for (i = 0; i + 1 < length; ++i) if (gsh_is_separator(path[i])) name = path + i + 1;
    return name;
}

/* True when inner is outer or lies below it. */
static int within(const char *inner, const char *outer)
{
    size_t length = strlen(outer);
    while (length > 1 && gsh_is_separator(outer[length - 1])) --length;
    if (compare_paths(inner, outer, length)) return 0;
    return !inner[length] || gsh_is_separator(inner[length]) || gsh_is_separator(outer[length - 1]);
}

static int is_root(const char *path)
{
#ifdef _WIN32
    if (strlen(path) <= 3 && isalpha((unsigned char)path[0]) && path[1] == ':') return 1;
    if (path[0] == '\\' && path[1] == '\\') {
        /* \\server\share is a root too. */
        const char *share = strchr(path + 2, '\\');
        if (!share) return 1;
        share = strchr(share + 1, '\\');
        return !share || !share[1];
    }
    return 0;
#else
    return !strcmp(path, "/");
#endif
}

static int protected_path(const char *path)
{
    char resolved[GSH_PATH_MAX], current[GSH_PATH_MAX], home[GSH_PATH_MAX];
    const char *profile = gsh_home();
    if (!gsh_canonical_path(path, resolved, sizeof(resolved))) return platform_failure();
    if (is_root(resolved)) return report("refusing to remove or move a filesystem root");
    if (!gsh_get_cwd(current, sizeof(current)) ||
        !gsh_canonical_path(current, current, sizeof(current))) return platform_failure();
    if (within(current, resolved) ||
        (profile && *profile && gsh_canonical_path(profile, home, sizeof(home)) && within(home, resolved)))
        return report("refusing to remove or move the current directory, home, or their ancestors");
    return 0;
}

/* ls */

typedef struct {
    GshList names;
    int all;
} Listing;

static int collect_entry(const char *name, int kind, void *context)
{
    Listing *listing = context;
    char entry[GSH_PATH_MAX];
    if (!listing->all && name[0] == '.') return 1;
    snprintf(entry, sizeof(entry), "%s%s", name, kind == GSH_PATH_DIRECTORY ? GSH_SEPARATOR_TEXT : "");
    return gsh_list_add(&listing->names, entry);
}

static void print_columns(const GshList *names)
{
    int columns = 0, rows = 0, per_row, row_count, row, column;
    size_t widest = 0, i;
    for (i = 0; i < names->count; ++i) {
        size_t width = gsh_display_width(names->items[i], strlen(names->items[i]));
        if (width > widest) widest = width;
    }
#ifdef _WIN32
    per_row = 1;
    if (gsh_term_size(&columns, &rows) && columns > 0) per_row = columns / (int)(widest + 2);
#else
    per_row = 1;
    if (isatty(STDOUT_FILENO) && gsh_term_size(&columns, &rows) && columns > 0)
        per_row = columns / (int)(widest + 2);
#endif
    if (per_row < 1) per_row = 1;
    row_count = (int)((names->count + (size_t)per_row - 1) / (size_t)per_row);
    for (row = 0; row < row_count; ++row) {
        for (column = 0; column < per_row; ++column) {
            size_t index = (size_t)column * (size_t)row_count + (size_t)row;
            const char *name;
            if (index >= names->count) break;
            name = names->items[index];
            fputs(name, stdout);
            if (column + 1 < per_row && index + (size_t)row_count < names->count) {
                size_t width = gsh_display_width(name, strlen(name));
                while (width++ < widest + 2) fputc(' ', stdout);
            }
        }
        fputc('\n', stdout);
    }
    (void)rows;
}

static int list_command(int argc, char **argv)
{
    Listing listing;
    char current[] = ".";
    char *defaults[] = {current, NULL};
    int index = 1, status = 0, multiple;
    memset(&listing, 0, sizeof(listing));
    if (index < argc && !strcmp(argv[index], "-a")) { listing.all = 1; ++index; }
    if (index < argc && !strcmp(argv[index], "--")) ++index;
    multiple = argc - index > 1;
    if (index == argc) { argv = defaults; argc = 1; index = 0; }
    for (; index < argc; ++index) {
        int kind = gsh_path_kind(argv[index]);
        if (kind == GSH_PATH_LINK) {
            char resolved[GSH_PATH_MAX];
            if (gsh_canonical_path(argv[index], resolved, sizeof(resolved)) &&
                gsh_path_kind(resolved) == GSH_PATH_DIRECTORY) kind = GSH_PATH_DIRECTORY;
        }
        if (kind == GSH_PATH_MISSING) {
            fprintf(stderr, "gsh: ls: %s: no such file or directory\n", argv[index]);
            status = 1;
            continue;
        }
        if (kind != GSH_PATH_DIRECTORY) { puts(argv[index]); continue; }
        if (multiple) printf("%s:\n", argv[index]);
        if (!gsh_list_directory(argv[index], collect_entry, &listing)) {
            status = platform_failure();
        } else {
            gsh_list_sort_unique(&listing.names);
            print_columns(&listing.names);
        }
        gsh_list_free(&listing.names);
        if (multiple && index + 1 < argc) putchar('\n');
    }
    return status;
}

/* File commands */

static int make_directory(const char *path, int parents)
{
    char resolved[GSH_PATH_MAX];
    size_t i, start = 1;
    if (!parents) return gsh_make_directory(path) ? 0 : platform_failure();
    if (!gsh_full_path(path, resolved, sizeof(resolved))) return platform_failure();
#ifdef _WIN32
    if (resolved[0] == '\\' && resolved[1] == '\\') {
        const char *share = strchr(resolved + 2, '\\');
        share = share ? strchr(share + 1, '\\') : NULL;
        start = share ? (size_t)(share - resolved) + 1 : strlen(resolved);
    } else start = 3;
#endif
    for (i = start;; ++i) {
        if (resolved[i] == '\0' || gsh_is_separator(resolved[i])) {
            char saved = resolved[i];
            int kind;
            resolved[i] = '\0';
            kind = gsh_path_kind(resolved);
            if (kind == GSH_PATH_LINK) {
                char target[GSH_PATH_MAX];
                if (gsh_canonical_path(resolved, target, sizeof(target)) &&
                    gsh_path_kind(target) == GSH_PATH_DIRECTORY) kind = GSH_PATH_DIRECTORY;
            }
            if (kind == GSH_PATH_MISSING) {
                if (!gsh_make_directory(resolved)) return platform_failure();
            } else if (kind != GSH_PATH_DIRECTORY) {
                fprintf(stderr, "gsh: mkdir: not a directory: %s\n", resolved);
                return 1;
            }
            resolved[i] = saved;
            if (!saved) break;
        }
    }
    return 0;
}

static int collect_child(const char *name, int kind, void *context)
{
    (void)kind;
    return gsh_list_add(context, name);
}

static int copy_tree(const char *source, const char *destination, int recursive, unsigned depth)
{
    GshList children;
    size_t i;
    int kind = gsh_path_kind(source), status = 0;
    if (kind == GSH_PATH_MISSING) {
        fprintf(stderr, "gsh: cp: %s: no such file or directory\n", source);
        return 1;
    }
    if (kind == GSH_PATH_LINK) {
        fprintf(stderr, "gsh: copy refuses links: '%s'\n", source);
        return 1;
    }
    if (kind == GSH_PATH_FILE) return gsh_copy_file(source, destination) ? 0 : platform_failure();
    if (!recursive) return report("directory copy requires cp -r") + 1;
    if (depth >= GSH_TREE_DEPTH_MAX) return report("copy recursion limit reached");
    if (!gsh_make_directory(destination)) return platform_failure();
    memset(&children, 0, sizeof(children));
    if (!gsh_list_directory(source, collect_child, &children)) {
        gsh_list_free(&children);
        return platform_failure();
    }
    for (i = 0; i < children.count && !status; ++i) {
        char from[GSH_PATH_MAX], to[GSH_PATH_MAX];
        if (!join_path(source, children.items[i], from, sizeof(from)) ||
            !join_path(destination, children.items[i], to, sizeof(to))) status = 1;
        else status = copy_tree(from, to, 1, depth + 1);
    }
    gsh_list_free(&children);
    return status;
}

/* Links are removed themselves and never followed. */
static int remove_tree(const char *path, int recursive, unsigned depth)
{
    GshList children;
    size_t i;
    int kind = gsh_path_kind(path), status = 0;
    if (kind == GSH_PATH_MISSING) {
        fprintf(stderr, "gsh: rm: %s: no such file or directory\n", path);
        return 1;
    }
#ifdef _WIN32
    if (kind == GSH_PATH_LINK) {
        /* Directory junctions and symlinks are removed with RemoveDirectory. */
        if (gsh_remove_directory(path) || gsh_remove_file(path)) return 0;
        return platform_failure();
    }
#else
    if (kind == GSH_PATH_LINK) return gsh_remove_file(path) ? 0 : platform_failure();
#endif
    if (kind == GSH_PATH_FILE) return gsh_remove_file(path) ? 0 : platform_failure();
    if (!recursive) {
        fprintf(stderr, "gsh: rm: %s is a directory; use rm -r or rmdir\n", path);
        return 1;
    }
    if (depth >= GSH_TREE_DEPTH_MAX) return report("remove recursion limit reached");
    memset(&children, 0, sizeof(children));
    if (!gsh_list_directory(path, collect_child, &children)) {
        gsh_list_free(&children);
        return platform_failure();
    }
    for (i = 0; i < children.count && !status; ++i) {
        char child[GSH_PATH_MAX];
        status = join_path(path, children.items[i], child, sizeof(child))
                     ? remove_tree(child, 1, depth + 1) : 1;
    }
    gsh_list_free(&children);
    if (status) return status;
    return gsh_remove_directory(path) ? 0 : platform_failure();
}

static int file_command(int argc, char **argv)
{
    const char *command = argv[0];
    int start = 1, flag = 0, literal = 0, i;
    int copy = !strcmp(command, "cp"), move = !strcmp(command, "mv");
    if (argc > 1 && ((!strcmp(command, "mkdir") && !strcmp(argv[1], "-p")) ||
                     ((copy || !strcmp(command, "rm")) &&
                      (!strcmp(argv[1], "-r") || !strcmp(argv[1], "-R"))))) {
        flag = 1;
        ++start;
    }
    if (argc > start && !strcmp(argv[start], "--")) { literal = 1; ++start; }
    if (argc <= start || ((copy || move) && argc - start != 2))
        return usage("mkdir [-p] paths | touch paths | rm [-r] paths | rmdir paths | "
                     "cp [-r] source destination | mv source destination");
    for (i = start; i < argc; ++i) {
        if (!literal && argv[i][0] == '-') {
            fprintf(stderr, "gsh: unknown option; use -- or an explicit ." GSH_SEPARATOR_TEXT
                            "path for names starting with '-'\n");
            return 2;
        }
    }
    if (copy || move) {
        char source[GSH_PATH_MAX], destination[GSH_PATH_MAX], nested[GSH_PATH_MAX];
        char real_source[GSH_PATH_MAX], real_parent[GSH_PATH_MAX];
        int kind;
        if (!gsh_full_path(argv[start], source, sizeof(source)) ||
            !gsh_full_path(argv[start + 1], destination, sizeof(destination))) return platform_failure();
        if (gsh_path_kind(source) == GSH_PATH_MISSING) {
            fprintf(stderr, "gsh: %s: %s: no such file or directory\n", command, argv[start]);
            return 1;
        }
        kind = gsh_path_kind(destination);
        if (kind == GSH_PATH_LINK) {
            char target[GSH_PATH_MAX];
            if (gsh_canonical_path(destination, target, sizeof(target)) &&
                gsh_path_kind(target) == GSH_PATH_DIRECTORY) kind = GSH_PATH_DIRECTORY;
        }
        if (kind == GSH_PATH_DIRECTORY) {
            if (!join_path(destination, base_name(source), nested, sizeof(nested))) return 1;
            strcpy(destination, nested);
        }
        if (gsh_path_kind(destination) != GSH_PATH_MISSING) {
            fprintf(stderr, "gsh: %s: refusing to overwrite '%s'\n", command, destination);
            return 1;
        }
        /* Compare resolved paths so links cannot hide a copy into the source. */
        snprintf(nested, sizeof(nested), "%s", destination);
        {
            size_t length = strlen(nested);
            while (length && !gsh_is_separator(nested[length - 1])) --length;
            nested[length] = '\0';
        }
        if (gsh_canonical_path(source, real_source, sizeof(real_source)) &&
            gsh_canonical_path(*nested ? nested : ".", real_parent, sizeof(real_parent)) &&
            gsh_path_kind(source) != GSH_PATH_LINK && within(real_parent, real_source))
            return report("destination must not be the source or inside it");
        if (copy) return copy_tree(source, destination, flag, 0);
        if (gsh_path_kind(source) == GSH_PATH_DIRECTORY && protected_path(source)) return 1;
        return gsh_move(source, destination) ? 0 : platform_failure();
    }
    for (i = start; i < argc; ++i) {
        if (!strcmp(command, "mkdir")) {
            if (make_directory(argv[i], flag)) return 1;
        } else if (!strcmp(command, "touch")) {
            if (!gsh_touch(argv[i])) return platform_failure();
        } else {
            int kind = gsh_path_kind(argv[i]);
            if (kind == GSH_PATH_DIRECTORY && protected_path(argv[i])) return 1;
            if (!strcmp(command, "rmdir")) {
                if (kind != GSH_PATH_DIRECTORY) {
                    fprintf(stderr, "gsh: rmdir: %s: not a directory\n", argv[i]);
                    return 1;
                }
                if (!gsh_remove_directory(argv[i])) return platform_failure();
            } else if (remove_tree(argv[i], flag, 0)) return 1;
        }
    }
    return 0;
}

static int cat_command(int argc, char **argv)
{
    int i, status = 0;
    char buffer[16384];
    if (argc < 2) return usage("cat files");
    for (i = 1; i < argc; ++i) {
        FILE *file;
        size_t count;
        if (gsh_path_kind(argv[i]) == GSH_PATH_DIRECTORY) {
            fprintf(stderr, "gsh: cat: %s: is a directory\n", argv[i]);
            status = 1;
            continue;
        }
        file = fopen(argv[i], "rb");
        if (!file) {
            fprintf(stderr, "gsh: cat: %s: %s\n", argv[i], strerror(errno));
            status = 1;
            continue;
        }
        while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0)
            fwrite(buffer, 1, count, stdout);
        if (ferror(file)) {
            fprintf(stderr, "gsh: cat: %s: read error\n", argv[i]);
            status = 1;
        }
        fclose(file);
    }
    fflush(stdout);
    return status;
}

/* Built-in commands */

static void help(const GshShell *shell)
{
    int native = shell->backend == &gsh_native_backend;
    printf("%s - portable GSH shell (%s backend)\n", shell->product, shell->backend->name);
    if (!native)
        printf("  %s handles ordinary commands and syntax. GSH keeps these commands:\n"
               "  gsh <command>        Run a GSH native command (for example gsh ls)\n",
               shell->backend->description);
    puts("  gsh-help             Show GSH help\n"
         "  gsh-clear            Clear the screen\n"
         "  theme <file>         Apply a theme for this session\n"
         "  saver [file]         Start saver, or select a preset for this session\n"
         "  reload               Reload all files from the config repository\n"
         "  status               Show the previous command's exit status\n"
         "  exit [0-255]         Exit the shell");
    if (native)
        puts("  Native commands:\n"
             "  help                 Show this help\n"
             "  cd [path] | cd -     Change directory (no argument: home)\n"
             "  pwd                  Show current directory\n"
             "  ls [-a] [paths]      List directory contents (ll is an alias)\n"
             "  mkdir [-p] paths     Create directories; -p creates parents\n"
             "  touch paths          Create files or update timestamps\n"
             "  cp [-r] src dst      Copy file/tree, never overwrite\n"
             "  mv src dst           Move file/directory, never overwrite\n"
             "  rm [-r] paths        Delete files/directories; -r deletes contents\n"
             "  rmdir paths          Delete empty directories\n"
             "  cat files            Print files\n"
             "  echo [words]         Print words\n"
             "  alias [name='cmd']   List, show, or define a session-wide alias\n"
             "  unalias <name>       Remove an alias\n"
             "  history [-c]         Show or clear this session's history\n"
             "  clear                Clear the screen\n"
             "  External programs run directly with the inherited cwd and environment.\n"
             "  Use sh -c '...' (or cmd /c on Windows) for pipes, redirection and scripts.");
    puts("  Ctrl+G               Start screensaver; any key dismisses it\n"
         "  Ctrl+C               Cancel current input; Ctrl+D on empty input exits\n"
         "  Up/Down              Recall recent unique commands; Down restores draft\n"
         "  Tab/Shift+Tab        List/narrow matches, then cycle forward/back\n"
         "  Left/Right/Home/End, Backspace/Delete, Ctrl+A/E/U/K/W/L edit the line.");
}

static int alias_command(GshShell *shell, int argc, char **argv)
{
    char *name, *command, *equal;
    char error[256];
    GshAlias *alias;
    size_t i;
    if (argc == 1) {
        for (i = 0; i < shell->aliases.count; ++i)
            printf("%s='%s'\n", shell->aliases.items[i].name, shell->aliases.items[i].command);
        return 0;
    }
    if (argc > 3) return usage("alias [name='command' | name 'command']");
    name = argv[1];
    equal = strchr(name, '=');
    if (argc == 2 && !equal) {
        alias = gsh_alias_find(&shell->aliases, name);
        if (!alias) { fprintf(stderr, "gsh: alias not found: %s\n", name); return 1; }
        printf("%s='%s'\n", alias->name, alias->command);
        return 0;
    }
    if (equal) {
        if (argc != 2) return report("quote the alias command") + 1;
        *equal = '\0';
        command = equal + 1;
    } else command = argv[2];
    if (!gsh_alias_set(&shell->aliases, name, command, error, sizeof(error))) {
        fprintf(stderr, "gsh: %s\n", error);
        return 2;
    }
    return 0;
}

static int change_directory(GshShell *shell, int argc, char **argv)
{
    char current[GSH_PATH_MAX];
    const char *path = argc == 1 ? gsh_home() : argv[1];
    if (argc > 2) return usage("cd [path | -]");
    if (!path || !*path) return report("home directory is not set") + 1;
    if (!strcmp(path, "-")) {
        if (!*shell->previous_directory) return report("no previous directory");
        path = shell->previous_directory;
    }
    if (!gsh_get_cwd(current, sizeof(current))) return platform_failure();
    if (!gsh_set_cwd(path)) return platform_failure();
    strcpy(shell->previous_directory, current);
    if (argc == 2 && !strcmp(argv[1], "-")) {
        if (!gsh_get_cwd(current, sizeof(current))) return platform_failure();
        puts(current);
    }
    return 0;
}

static int appearance_command(GshShell *shell, int argc, char **argv)
{
    char error[GSH_PATH_MAX + 256];
    int is_theme = !strcmp(argv[0], "theme");
    if (!shell->interactive) {
        fprintf(stderr, "gsh: %s requires an interactive terminal\n", argv[0]);
        return 1;
    }
    if (!is_theme && argc == 1) {
        int ok;
        fflush(stdout);
        gsh_term_raw(1);
        ok = gsh_screen_saver(&shell->saver, &shell->theme);
        gsh_term_raw(0);
        return ok ? 0 : 1;
    }
    if (argc != 2) {
        fprintf(stderr, "gsh: usage: %s <file>\n", argv[0]);
        return 2;
    }
    if (is_theme) {
        GshTheme next;
        if (!gsh_load_theme(argv[1], &next, error, sizeof(error))) return report(error);
        shell->theme = next;
        gsh_screen_apply_theme(&next);
        shell->theme_applied = 1;
    } else {
        GshSaver next;
        if (!gsh_load_saver(argv[1], &next, error, sizeof(error))) return report(error);
        shell->saver = next;
    }
    return 0;
}

static int exit_command(GshShell *shell, int argc, char **argv, int *exit_requested)
{
    unsigned long code = (unsigned char)shell->last_status;
    if (argc > 2) return usage("exit [0-255]");
    if (argc == 2) {
        char *end;
        errno = 0;
        code = strtoul(argv[1], &end, 10);
        if (!*argv[1] || *end || errno || code > 255 || argv[1][0] == '-')
            return report("exit status must be 0-255") + 1;
    }
    *exit_requested = 1;
    return (int)code;
}

static int no_arguments(int argc, char **argv)
{
    if (argc == 1) return 0;
    fprintf(stderr, "gsh: %s takes no arguments\n", argv[0]);
    return 2;
}

int gsh_native_command(GshShell *shell, int argc, char **argv, int *exit_requested)
{
    const char *name = argv[0];
    int status;
    if (!strcmp(name, "gsh")) {
        if (argc == 1) { help(shell); return 0; }
        return gsh_native_command(shell, argc - 1, argv + 1, exit_requested);
    }
    if (!strcmp(name, "alias")) return alias_command(shell, argc, argv);
    if (!strcmp(name, "unalias")) {
        if (argc != 2) return usage("unalias <name>");
        if (!gsh_alias_remove(&shell->aliases, argv[1])) {
            fprintf(stderr, "gsh: alias not found: %s\n", argv[1]);
            return 1;
        }
        return 0;
    }
    if (!strcmp(name, "help") || !strcmp(name, "gsh-help")) {
        if ((status = no_arguments(argc, argv))) return status;
        help(shell);
        return 0;
    }
    if (!strcmp(name, "history")) {
        size_t i;
        if (argc == 2 && !strcmp(argv[1], "-c")) { gsh_history_clear(&shell->history); return 0; }
        if (argc != 1) return usage("history [-c]");
        for (i = 0; i < shell->history.count; ++i)
            printf("%5u  %s\n", (unsigned)(i + 1), shell->history.entries[i]);
        return 0;
    }
    if (!strcmp(name, "cd")) return change_directory(shell, argc, argv);
    if (!strcmp(name, "pwd")) {
        char directory[GSH_PATH_MAX];
        if ((status = no_arguments(argc, argv))) return status;
        if (!gsh_get_cwd(directory, sizeof(directory))) return platform_failure();
        puts(directory);
        return 0;
    }
    if (!strcmp(name, "ls")) return list_command(argc, argv);
    if (!strcmp(name, "mkdir") || !strcmp(name, "touch") || !strcmp(name, "cp") ||
        !strcmp(name, "mv") || !strcmp(name, "rm") || !strcmp(name, "rmdir"))
        return file_command(argc, argv);
    if (!strcmp(name, "cat")) return cat_command(argc, argv);
    if (!strcmp(name, "echo")) {
        int i;
        for (i = 1; i < argc; ++i) printf("%s%s", i > 1 ? " " : "", argv[i]);
        putchar('\n');
        return 0;
    }
    if (!strcmp(name, "clear") || !strcmp(name, "gsh-clear")) {
        if ((status = no_arguments(argc, argv))) return status;
        fflush(stdout);
        gsh_screen_clear();
        return 0;
    }
    if (!strcmp(name, "theme") || !strcmp(name, "saver")) return appearance_command(shell, argc, argv);
    if (!strcmp(name, "reload")) {
        if ((status = no_arguments(argc, argv))) return status;
        return gsh_shell_reload(shell) ? 0 : 1;
    }
    if (!strcmp(name, "status")) {
        if ((status = no_arguments(argc, argv))) return status;
        printf("%d\n", shell->last_status);
        return 0;
    }
    if (!strcmp(name, "exit")) return exit_command(shell, argc, argv, exit_requested);
    fflush(stdout);
    status = gsh_run_program(argc, argv);
    if (status < 0) {
        fprintf(stderr, "gsh: %s\n", gsh_error());
        return 127;
    }
    return status;
}

int gsh_native_execute(GshShell *shell, const char *line, int *exit_requested)
{
    char storage[GSH_LINE_MAX], error[256];
    char alias_storage[GSH_ALIAS_DEPTH_MAX][GSH_LINE_MAX];
    char *argv[GSH_ARGS_MAX];
    int argc = gsh_parse_command(line, storage, sizeof(storage), argv, GSH_ARGS_MAX,
                                 error, sizeof(error));
    if (argc < 0) { fprintf(stderr, "gsh: %s\n", error); return 2; }
    if (!argc) return shell->last_status;
    argc = gsh_alias_expand_argv(&shell->aliases, argc, argv, alias_storage, error, sizeof(error));
    if (argc < 0) { fprintf(stderr, "gsh: %s\n", error); return 2; }
    return gsh_native_command(shell, argc, argv, exit_requested);
}

static int native_start(GshShell *shell)
{
    char error[256];
    if (!gsh_alias_find(&shell->aliases, "ll"))
        gsh_alias_set(&shell->aliases, "ll", "ls", error, sizeof(error));
    return 1;
}

static int native_complete(GshShell *shell, const char *line, size_t cursor,
                           GshToken *token, GshList *matches)
{
    if (!gsh_token_at(line, cursor, GSH_QUOTE_NATIVE, token)) return 0;
    if (token->first_word && !token->quote && !strpbrk(token->word, "/\\")) {
        size_t i;
        for (i = 0; i < shell->aliases.count; ++i) {
            const char *name = shell->aliases.items[i].name;
            gsh_complete_words(token->word, &name, 1, matches);
        }
        gsh_complete_words(token->word, gsh_builtin_names, gsh_builtin_count, matches);
        gsh_complete_commands(token->word, matches);
        gsh_list_sort_unique(matches);
        return 1;
    }
    {
        int directories_only = 0;
        char storage[GSH_LINE_MAX], error[64], *argv[GSH_ARGS_MAX];
        char prefix[GSH_LINE_MAX];
        snprintf(prefix, sizeof(prefix), "%.*s", (int)token->start, line);
        if (gsh_parse_command(prefix, storage, sizeof(storage), argv, GSH_ARGS_MAX,
                              error, sizeof(error)) >= 1 &&
            (!strcmp(argv[0], "cd") || !strcmp(argv[0], "rmdir"))) directories_only = 1;
        return gsh_complete_paths(token->word, directories_only, matches);
    }
}

static int native_run_once(GshShell *shell, const char *command)
{
    int exit_requested = 0;
    return gsh_native_execute(shell, command, &exit_requested);
}

const GshBackend gsh_native_backend = {
    "native",
    "The GSH native engine",
    GSH_QUOTE_NATIVE,
    native_start,
    gsh_native_execute,
    native_complete,
    NULL,
    native_run_once,
    NULL
};
