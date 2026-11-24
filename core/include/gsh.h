#ifndef GSH_H
#define GSH_H

#include <stddef.h>
#include <stdint.h>

#define GSH_PATH_MAX 4096
#define GSH_LINE_MAX 4096
#define GSH_ARGS_MAX 128
#define GSH_HISTORY_MAX 1000

typedef struct {
    char title[256];
    char prompt[128];
    char icon_file[GSH_PATH_MAX];
    char theme_file[GSH_PATH_MAX];
    char saver_file[GSH_PATH_MAX];
    char execution_backend[16];
    char powershell_executable[GSH_PATH_MAX];
    char zsh_executable[GSH_PATH_MAX];
    unsigned idle_seconds;
    unsigned history_size;
    unsigned powershell_profile;
    unsigned zsh_profile;
} GshConfig;

typedef struct {
    uint32_t background;
    uint32_t foreground;
} GshTheme;

typedef struct {
    char style[32];
    char message[128];
    unsigned frame_ms;
    unsigned color;
} GshSaver;

/* Paths in configuration files are relative to the file, not the shell's cwd.
 * On non-Windows hosts, backslashes in configured values are treated as path
 * separators so one shell.ini can be shared between Windows and macOS. */
int gsh_load_config(const char *path, GshConfig *out, char *error, size_t size);
int gsh_load_theme(const char *path, GshTheme *out, char *error, size_t size);
int gsh_load_saver(const char *path, GshSaver *out, char *error, size_t size);
int gsh_resolve_path(const char *file, const char *value, char *out, size_t size);
int gsh_parse_command(const char *line, char *storage, size_t storage_size,
                      char **argv, size_t argv_size, char *error, size_t error_size);
int gsh_windows_command(int argc, char *const *argv, char *out, size_t size);
int gsh_idle_due(uint64_t now, uint64_t last_activity, unsigned idle_seconds);

#endif
