#ifndef GSH_SHELL_H
#define GSH_SHELL_H

/* Portable interactive shell shared by the macOS and standalone frontends:
 * history, aliases, completion, line editing, ANSI appearance, the native
 * command engine and the pluggable execution-backend interface. */

#include "gsh.h"
#include "gsh_platform.h"

#define GSH_ALIASES_MAX 64
#define GSH_ALIAS_DEPTH_MAX 16
#define GSH_COMPLETION_MAX 2048

typedef struct {
    char **items;
    size_t count;
    size_t capacity;
} GshList;

int gsh_list_add(GshList *list, const char *text);
void gsh_list_sort_unique(GshList *list);
void gsh_list_free(GshList *list);

typedef struct {
    char *entries[GSH_HISTORY_MAX];
    size_t count;
    size_t limit;
} GshHistory;

void gsh_history_set_limit(GshHistory *history, size_t limit);
/* Unique entries; re-adding an exact match moves it to the newest position. */
void gsh_history_add(GshHistory *history, const char *line);
void gsh_history_clear(GshHistory *history);

typedef struct {
    char name[64];
    char command[GSH_LINE_MAX];
} GshAlias;

typedef struct {
    GshAlias items[GSH_ALIASES_MAX];
    size_t count;
} GshAliases;

int gsh_alias_valid_name(const char *name);
GshAlias *gsh_alias_find(GshAliases *aliases, const char *name);
int gsh_alias_set(GshAliases *aliases, const char *name, const char *command,
                  char *error, size_t error_size);
int gsh_alias_remove(GshAliases *aliases, const char *name);
/* Native mode: expands argv[0] repeatedly. Returns the new argc or -1. */
int gsh_alias_expand_argv(GshAliases *aliases, int argc, char **argv,
                          char storage[][GSH_LINE_MAX], char *error, size_t error_size);
/* Backend mode: expands only the first word and keeps the rest of the line
 * verbatim (pipes, quoting, etc.). Returns 1 expanded, 0 unchanged, -1 error. */
int gsh_alias_expand_text(GshAliases *aliases, const char *line, char *out, size_t size,
                          char *error, size_t error_size);

/* Completion. */
enum { GSH_QUOTE_NATIVE, GSH_QUOTE_POSIX };

typedef struct {
    size_t start;          /* offset of the token (including an opening quote) */
    char quote;            /* opening quote character, or 0 */
    int first_word;        /* token is the command name */
    char word[GSH_LINE_MAX]; /* unquoted token text before the cursor */
} GshToken;

int gsh_token_at(const char *line, size_t cursor, int quote_style, GshToken *token);
/* Candidates are complete replacement words; directories end with a separator. */
int gsh_complete_paths(const char *word, int directories_only, GshList *out);
int gsh_complete_commands(const char *word, GshList *out);
int gsh_complete_words(const char *word, const char *const *words, size_t count, GshList *out);
/* Replaces token..cursor with candidate. final adds the closing quote and a space
 * (unless the candidate is a directory). */
int gsh_complete_apply(char *line, size_t capacity, size_t *cursor, const GshToken *token,
                       const char *candidate, int final, int quote_style);
size_t gsh_common_prefix(const GshList *list);

/* Line editor. */
typedef int (*GshCompleter)(void *context, const char *line, size_t cursor,
                            GshToken *token, GshList *matches);
typedef int (*GshSaverHook)(void *context);

typedef struct {
    const char *prompt;
    GshHistory *history;
    GshCompleter complete;
    GshSaverHook saver;
    void *context;
    int quote_style;
    unsigned idle_seconds;
} GshEditorOptions;

enum { GSH_LINE_ERROR = 0, GSH_LINE_OK = 1, GSH_LINE_EOF = 2, GSH_LINE_CANCEL = 3 };
int gsh_read_line(const GshEditorOptions *options, char *line, size_t capacity);
size_t gsh_display_width(const char *text, size_t length);

/* ANSI appearance (macOS terminals and Windows 10+ VT consoles). */
void gsh_screen_apply_theme(const GshTheme *theme);
void gsh_screen_reset_theme(void);
void gsh_screen_set_title(const char *title);
void gsh_screen_save_title(void);
void gsh_screen_restore_title(void);
void gsh_screen_clear(void);
int gsh_screen_saver(const GshSaver *saver, const GshTheme *theme);

/* Shell session and backends. */
typedef struct GshShell GshShell;

typedef struct {
    const char *name;
    const char *description;
    int quote_style;
    int (*start)(GshShell *shell);
    /* Runs one submitted line; returns its exit status. */
    int (*execute)(GshShell *shell, const char *line, int *exit_requested);
    /* Optional; NULL uses native path/command completion. */
    int (*complete)(GshShell *shell, const char *line, size_t cursor,
                    GshToken *token, GshList *matches);
    /* Optional; called after a native GSH command may have changed the cwd. */
    void (*directory_changed)(GshShell *shell);
    /* Non-interactive -c execution. */
    int (*run_once)(GshShell *shell, const char *command);
    void (*stop)(GshShell *shell);
} GshBackend;

struct GshShell {
    GshConfig config;
    GshTheme theme;
    GshSaver saver;
    GshHistory history;
    GshAliases aliases;
    char config_path[GSH_PATH_MAX];
    char previous_directory[GSH_PATH_MAX];
    int last_status;
    int interactive;
    int one_shot;          /* -c: start() should prepare only for run_once() */
    int theme_applied;
    const GshBackend *backend;
    void *backend_state;
    const char *product;
};

typedef struct {
    const char *product;
    const char *executable_name;
    /* Default config, relative to the executable. */
    const char *default_config;
    /* Backend used when the config/--backend does not choose a supported one;
     * NULL means the config must name a supported backend. */
    const char *forced_backend;
    const GshBackend *const *backends;
    size_t backend_count;
} GshShellInfo;

extern const GshBackend gsh_native_backend;

int gsh_shell_main(int argc, char **argv, const GshShellInfo *info);
int gsh_shell_reload(GshShell *shell);
/* Native GSH engine: built-ins, aliases and direct program launch. */
int gsh_native_execute(GshShell *shell, const char *line, int *exit_requested);
int gsh_native_command(GshShell *shell, int argc, char **argv, int *exit_requested);
/* Returns 1 if name must be handled by GSH even when a backend is active. */
int gsh_reserved_command(const char *name);
extern const char *const gsh_builtin_names[];
extern const size_t gsh_builtin_count;

#endif
