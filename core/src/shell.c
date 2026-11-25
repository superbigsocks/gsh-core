#include "gsh_shell.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int load_files(const char *path, GshConfig *config, GshTheme *theme, GshSaver *saver)
{
    char error[GSH_PATH_MAX + 512];
    if (!gsh_load_config(path, config, error, sizeof(error)) ||
        !gsh_load_theme(config->theme_file, theme, error, sizeof(error)) ||
        !gsh_load_saver(config->saver_file, saver, error, sizeof(error))) {
        fprintf(stderr, "gsh: %s\n", error);
        return 0;
    }
    return 1;
}

static void apply_appearance(GshShell *shell)
{
    if (!shell->interactive) return;
    gsh_screen_set_title(shell->config.title);
    gsh_screen_apply_theme(&shell->theme);
    shell->theme_applied = 1;
}

int gsh_shell_reload(GshShell *shell)
{
    GshConfig config;
    GshTheme theme;
    GshSaver saver;
    if (!load_files(shell->config_path, &config, &theme, &saver)) return 0;
    if (strcmp(config.execution_backend, shell->config.execution_backend))
        fprintf(stderr, "gsh: execution_backend changes take effect after a restart\n");
    /* The backend in use keeps its original executable/profile settings. */
    strcpy(config.execution_backend, shell->config.execution_backend);
    shell->config = config;
    shell->theme = theme;
    shell->saver = saver;
    gsh_history_set_limit(&shell->history, config.history_size);
    apply_appearance(shell);
    return 1;
}

/* Scans the first word of a line the same way alias expansion does. */
static size_t first_word(const char *line, const char **start)
{
    size_t length = 0;
    while (isspace((unsigned char)*line)) ++line;
    while (isalnum((unsigned char)line[length]) || line[length] == '_' || line[length] == '-')
        ++length;
    *start = line;
    if (line[length] && !isspace((unsigned char)line[length])) return 0;
    return length;
}

static int route(GshShell *shell, const char *line, int once, int *exit_requested)
{
    const GshBackend *backend = shell->backend;
    char expanded[GSH_LINE_MAX], error[256], name[64];
    const char *start;
    size_t length;
    int result;
    if (backend == &gsh_native_backend) return gsh_native_execute(shell, line, exit_requested);
    result = gsh_alias_expand_text(&shell->aliases, line, expanded, sizeof(expanded),
                                   error, sizeof(error));
    if (result < 0) {
        fprintf(stderr, "gsh: %s\n", error);
        return 2;
    }
    length = first_word(expanded, &start);
    if (length && length < sizeof(name)) {
        memcpy(name, start, length);
        name[length] = '\0';
        if (gsh_reserved_command(name)) {
            int status = gsh_native_execute(shell, start, exit_requested);
            if (backend->directory_changed && !*exit_requested) backend->directory_changed(shell);
            return status;
        }
    }
    if (!*start) return shell->last_status;
    fflush(stdout);
    return once ? backend->run_once(shell, expanded) : backend->execute(shell, expanded, exit_requested);
}

static int complete_line(void *context, const char *line, size_t cursor,
                         GshToken *token, GshList *matches)
{
    GshShell *shell = context;
    const GshBackend *backend = shell->backend->complete ? shell->backend : &gsh_native_backend;
    return backend->complete(shell, line, cursor, token, matches);
}

static int saver_hook(void *context)
{
    GshShell *shell = context;
    return gsh_screen_saver(&shell->saver, &shell->theme);
}

static void usage(const GshShellInfo *info, FILE *stream)
{
    size_t i;
    fprintf(stream, "Usage: %s [--config file]", info->executable_name);
    if (!info->forced_backend) {
        fputs(" [--backend ", stream);
        for (i = 0; i < info->backend_count; ++i)
            fprintf(stream, "%s%s", i ? "|" : "", info->backends[i]->name);
        fputc(']', stream);
    }
    fputs(" [-c command]\n"
          "The config defaults to $GSH_CONFIG, then the copy next to the executable.\n", stream);
}

static const GshBackend *find_backend(const GshShellInfo *info, const char *name)
{
    size_t i;
    for (i = 0; i < info->backend_count; ++i)
        if (!strcmp(info->backends[i]->name, name)) return info->backends[i];
    return NULL;
}

static int default_config_path(const GshShellInfo *info, char *out, size_t size)
{
    char executable[GSH_PATH_MAX];
    if (!gsh_executable_path(executable, sizeof(executable))) {
        fprintf(stderr, "gsh: cannot resolve executable path: %s\n", gsh_error());
        return 0;
    }
    if (!gsh_resolve_path(executable, info->default_config, out, size)) {
        fprintf(stderr, "gsh: default config path is too long\n");
        return 0;
    }
    return 1;
}

static int read_script_line(char *line, size_t size)
{
    size_t length;
    if (!fgets(line, (int)size, stdin)) return GSH_LINE_EOF;
    length = strlen(line);
    if (length && line[length - 1] != '\n' && !feof(stdin)) {
        int c;
        fprintf(stderr, "gsh: input line exceeds %u bytes\n", (unsigned)size - 1);
        while ((c = getchar()) != EOF && c != '\n') {}
        line[0] = '\0';
        return GSH_LINE_OK;
    }
    while (length && (line[length - 1] == '\n' || line[length - 1] == '\r')) line[--length] = '\0';
    return GSH_LINE_OK;
}

int gsh_shell_main(int argc, char **argv, const GshShellInfo *info)
{
    static GshShell shell;
    static char line[GSH_LINE_MAX];
    const char *requested_path = getenv("GSH_CONFIG"), *backend_name = NULL, *command = NULL;
    char default_path[GSH_PATH_MAX];
    int i, exit_requested = 0;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--backend") && i + 1 < argc && !info->forced_backend) backend_name = argv[++i];
        else if (!strcmp(argv[i], "--config") && i + 1 < argc) requested_path = argv[++i];
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) command = argv[++i];
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(info, stdout);
            return 0;
        } else {
            fprintf(stderr, "gsh: invalid argument: %s (use --help)\n", argv[i]);
            return 2;
        }
    }
    if (!requested_path || !*requested_path) {
        if (!default_config_path(info, default_path, sizeof(default_path))) return 1;
        requested_path = default_path;
    }
    if (!gsh_full_path(requested_path, shell.config_path, sizeof(shell.config_path))) {
        fprintf(stderr, "gsh: config path is invalid: %s\n", gsh_error());
        return 1;
    }
    if (!load_files(shell.config_path, &shell.config, &shell.theme, &shell.saver)) return 1;
    shell.product = info->product;
    if (info->forced_backend) backend_name = info->forced_backend;
    else if (!backend_name) backend_name = shell.config.execution_backend;
    shell.backend = find_backend(info, backend_name);
    if (!shell.backend) {
        size_t b;
        fprintf(stderr, "gsh: %s does not support the %s backend; use ", info->product, backend_name);
        for (b = 0; b < info->backend_count; ++b)
            fprintf(stderr, "%s%s", b ? " or " : "", info->backends[b]->name);
        fputc('\n', stderr);
        return 2;
    }
    snprintf(shell.config.execution_backend, sizeof(shell.config.execution_backend), "%s",
             shell.backend->name);
    gsh_history_set_limit(&shell.history, shell.config.history_size);
    srand((unsigned)time(NULL));
    shell.one_shot = command != NULL;
    shell.interactive = !command && gsh_term_open();
    if (shell.interactive) {
        gsh_screen_save_title();
        apply_appearance(&shell);
    }
    if (!shell.backend->start(&shell)) {
        exit_requested = 1;
        shell.last_status = 1;
    } else if (command) {
        shell.last_status = route(&shell, command, 1, &exit_requested);
    } else {
        GshEditorOptions options;
        char prompt[sizeof(shell.config.prompt) + 2];
        memset(&options, 0, sizeof(options));
        options.history = &shell.history;
        options.complete = complete_line;
        options.saver = saver_hook;
        options.context = &shell;
        options.quote_style = shell.backend->quote_style;
        if (shell.interactive)
            printf("GSH | %s backend | gsh-help for GSH commands | Ctrl+G for screensaver\n",
                   shell.backend->name);
        while (!exit_requested) {
            int result;
            const char *text = line;
            fflush(stdout);
            if (shell.interactive) {
                snprintf(prompt, sizeof(prompt), "%s ", shell.config.prompt);
                options.prompt = prompt;
                options.idle_seconds = shell.config.idle_seconds;
                if (!gsh_term_raw(1)) {
                    fprintf(stderr, "gsh: %s\n", gsh_error());
                    shell.last_status = 1;
                    break;
                }
                result = gsh_read_line(&options, line, sizeof(line));
                gsh_term_raw(0);
            } else result = read_script_line(line, sizeof(line));
            if (result == GSH_LINE_ERROR) {
                fprintf(stderr, "gsh: terminal input failed: %s\n", gsh_error());
                shell.last_status = 1;
                break;
            }
            if (result == GSH_LINE_EOF) break;
            if (result == GSH_LINE_CANCEL) continue;
            while (isspace((unsigned char)*text)) ++text;
            if (!*text) continue;
            if (shell.interactive) gsh_history_add(&shell.history, line);
            shell.last_status = route(&shell, line, 0, &exit_requested);
        }
    }
    if (shell.backend->stop) shell.backend->stop(&shell);
    fflush(stdout);
    if (shell.interactive) {
        if (shell.theme_applied) gsh_screen_reset_theme();
        gsh_screen_restore_title();
        gsh_term_close();
    }
    gsh_history_clear(&shell.history);
    return shell.last_status;
}
