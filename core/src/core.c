#include "gsh.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { TEXT, NUMBER, COLOR } Kind;
typedef struct {
    const char *key;
    Kind kind;
    void *destination;
    size_t capacity;
    unsigned minimum;
    unsigned maximum;
} Field;

static int fail(char *error, size_t size, const char *message)
{
    if (size) snprintf(error, size, "%s", message);
    return 0;
}

static char *trim(char *text)
{
    char *end;
    while (isspace((unsigned char)*text)) ++text;
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) --end;
    *end = '\0';
    return text;
}

static int read_fields(const char *path, Field *fields, size_t count,
                       char *error, size_t error_size)
{
    FILE *file = fopen(path, "r");
    char line[GSH_PATH_MAX + 512], reason[256] = "";
    unsigned long seen = 0;
    unsigned line_number = 0;
    if (!file) {
        if (error_size) snprintf(error, error_size, "%s: %s", path, strerror(errno));
        return 0;
    }
    while (fgets(line, sizeof(line), file)) {
        char *key, *value, *equal;
        size_t i;
        ++line_number;
        if (!strchr(line, '\n') && !feof(file)) {
            snprintf(reason, sizeof(reason), "line is too long");
            break;
        }
        key = trim(line);
        if (!*key || *key == '#' || *key == ';') continue;
        equal = strchr(key, '=');
        if (!equal) {
            snprintf(reason, sizeof(reason), "expected key=value");
            break;
        }
        *equal = '\0';
        key = trim(key);
        value = trim(equal + 1);
        for (i = 0; i < count; ++i) if (!strcmp(key, fields[i].key)) break;
        if (i == count) {
            snprintf(reason, sizeof(reason), "unknown key: %.100s", key);
            break;
        }
        if (seen & (1UL << i)) {
            snprintf(reason, sizeof(reason), "duplicate key: %.100s", key);
            break;
        }
        seen |= 1UL << i;
        if (fields[i].kind == TEXT) {
            if (strlen(value) >= fields[i].capacity) {
                snprintf(reason, sizeof(reason), "value too long: %.100s", key);
                break;
            }
            memcpy(fields[i].destination, value, strlen(value) + 1);
        } else {
            char *end;
            unsigned long number;
            int base = fields[i].kind == COLOR ? 16 : 10;
            if (base == 16 && *value == '#') ++value;
            if (!*value || (base == 16 && strlen(value) != 6)) {
                snprintf(reason, sizeof(reason), "invalid value: %.100s", key);
                break;
            }
            /* Reject signs and hex prefixes; the file format is deliberately strict. */
            for (end = value; *end; ++end) {
                if (!(base == 16 ? isxdigit((unsigned char)*end) :
                                  isdigit((unsigned char)*end))) break;
            }
            if (*end) {
                snprintf(reason, sizeof(reason), "invalid number: %.100s", key);
                break;
            }
            errno = 0;
            number = strtoul(value, &end, base);
            if (errno || *end || number < fields[i].minimum ||
                number > fields[i].maximum) {
                snprintf(reason, sizeof(reason), "out of range: %.100s", key);
                break;
            }
            if (fields[i].kind == COLOR) *(uint32_t *)fields[i].destination = (uint32_t)number;
            else *(unsigned *)fields[i].destination = (unsigned)number;
        }
    }
    if (ferror(file)) snprintf(reason, sizeof(reason), "read failed: %s", strerror(errno));
    fclose(file);
    if (*reason) {
        if (error_size) snprintf(error, error_size, "%s:%u: %s", path, line_number, reason);
        return 0;
    }
    return 1;
}

int gsh_resolve_path(const char *file, const char *value, char *out, size_t size)
{
    const char *slash = strrchr(file, '/'), *backslash = strrchr(file, '\\');
    size_t prefix;
    if (backslash && (!slash || backslash > slash)) slash = backslash;
    prefix = slash ? (size_t)(slash - file + 1) : 0;
    if (!*value || value[0] == '/' || value[0] == '\\' ||
        (isalpha((unsigned char)value[0]) && value[1] == ':')) prefix = 0;
    if (prefix + strlen(value) >= size) return 0;
    memcpy(out, file, prefix);
    memcpy(out + prefix, value, strlen(value) + 1);
#ifndef _WIN32
    for (; *out; ++out) if (*out == '\\') *out = '/';
#endif
    return 1;
}

int gsh_load_config(const char *path, GshConfig *out, char *error, size_t size)
{
    GshConfig config = {0};
    char resolved[GSH_PATH_MAX];
    Field fields[] = {
        {"title", TEXT, config.title, sizeof(config.title), 0, 0},
        {"prompt", TEXT, config.prompt, sizeof(config.prompt), 0, 0},
        {"icon_file", TEXT, config.icon_file, sizeof(config.icon_file), 0, 0},
        {"theme_file", TEXT, config.theme_file, sizeof(config.theme_file), 0, 0},
        {"saver_file", TEXT, config.saver_file, sizeof(config.saver_file), 0, 0},
        {"execution_backend", TEXT, config.execution_backend, sizeof(config.execution_backend), 0, 0},
        {"powershell_executable", TEXT, config.powershell_executable, sizeof(config.powershell_executable), 0, 0},
        {"zsh_executable", TEXT, config.zsh_executable, sizeof(config.zsh_executable), 0, 0},
        {"idle_seconds", NUMBER, &config.idle_seconds, 0, 0, 86400},
        {"history_size", NUMBER, &config.history_size, 0, 0, GSH_HISTORY_MAX},
        {"powershell_profile", NUMBER, &config.powershell_profile, 0, 0, 1},
        {"zsh_profile", NUMBER, &config.zsh_profile, 0, 0, 1}
    };
    strcpy(config.title, "GSH");
    strcpy(config.prompt, "gsh>");
    strcpy(config.execution_backend, "native");
    strcpy(config.powershell_executable, "powershell.exe");
    strcpy(config.zsh_executable, "/bin/zsh");
    config.idle_seconds = 300;
    config.history_size = 20;
    if (!read_fields(path, fields, sizeof(fields) / sizeof(fields[0]), error, size)) return 0;
    if (strcmp(config.execution_backend, "native") && strcmp(config.execution_backend, "powershell") &&
        strcmp(config.execution_backend, "zsh"))
        return fail(error, size, "execution_backend must be native, powershell or zsh");
    if (!*config.powershell_executable)
        return fail(error, size, "powershell_executable must not be empty");
    if (!*config.zsh_executable)
        return fail(error, size, "zsh_executable must not be empty");
    if (!*config.title || !*config.prompt || !*config.theme_file || !*config.saver_file)
        return fail(error, size, "title, prompt, theme_file and saver_file must not be empty");
    if (!gsh_resolve_path(path, config.theme_file, resolved, sizeof(resolved)))
        return fail(error, size, "theme path is too long");
    strcpy(config.theme_file, resolved);
    if (!gsh_resolve_path(path, config.saver_file, resolved, sizeof(resolved)))
        return fail(error, size, "screensaver path is too long");
    strcpy(config.saver_file, resolved);
    if (!gsh_resolve_path(path, config.icon_file, resolved, sizeof(resolved)))
        return fail(error, size, "icon path is too long");
    strcpy(config.icon_file, resolved);
    *out = config;
    return 1;
}

int gsh_load_theme(const char *path, GshTheme *out, char *error, size_t size)
{
    GshTheme theme = {0x101218, 0xe6e6e6};
    Field fields[] = {
        {"background", COLOR, &theme.background, 0, 0, 0xffffff},
        {"foreground", COLOR, &theme.foreground, 0, 0, 0xffffff}
    };
    if (!read_fields(path, fields, 2, error, size)) return 0;
    *out = theme;
    return 1;
}

int gsh_load_saver(const char *path, GshSaver *out, char *error, size_t size)
{
    GshSaver saver = {"bounce", "GSH", 80, 10};
    Field fields[] = {
        {"style", TEXT, saver.style, sizeof(saver.style), 0, 0},
        {"message", TEXT, saver.message, sizeof(saver.message), 0, 0},
        {"frame_ms", NUMBER, &saver.frame_ms, 0, 16, 1000},
        {"color", NUMBER, &saver.color, 0, 1, 15}
    };
    if (!read_fields(path, fields, 4, error, size)) return 0;
    if (strcmp(saver.style, "bounce") && strcmp(saver.style, "stars"))
        return fail(error, size, "screensaver style must be bounce or stars");
    if (!*saver.message) return fail(error, size, "screensaver message must not be empty");
    *out = saver;
    return 1;
}

int gsh_parse_command(const char *line, char *storage, size_t storage_size,
                      char **argv, size_t argv_size, char *error, size_t error_size)
{
    size_t used = 0, argc = 0;
    if (!storage_size || !argv_size) {
        fail(error, error_size, "command buffers must not be empty");
        return -1;
    }
    while (*line) {
        char quote = 0;
        while (isspace((unsigned char)*line)) ++line;
        if (!*line) break;
        if (argc + 1 >= argv_size) {
            fail(error, error_size, "too many arguments");
            return -1;
        }
        argv[argc++] = storage + used;
        while (*line && (quote || !isspace((unsigned char)*line))) {
            char c = *line++;
            if ((c == '"' || c == '\'') && (!quote || quote == c)) {
                quote = quote ? 0 : c;
                continue;
            }
            if (c == '\\' && quote == '"' && (*line == '"' || *line == '\\')) c = *line++;
            if (used + 1 >= storage_size) {
                fail(error, error_size, "command is too long");
                return -1;
            }
            storage[used++] = c;
        }
        if (quote) {
            fail(error, error_size, "unterminated quote");
            return -1;
        }
        if (used >= storage_size) {
            fail(error, error_size, "command is too long");
            return -1;
        }
        storage[used++] = '\0';
    }
    argv[argc] = NULL;
    return (int)argc;
}

static int append_char(char *buffer, size_t size, size_t *used, char c)
{
    if (*used + 1 >= size) return 0;
    buffer[(*used)++] = c;
    buffer[*used] = '\0';
    return 1;
}

int gsh_windows_command(int argc, char *const *argv, char *out, size_t size)
{
    size_t used = 0;
    int index;
    if (!size || argc < 0) return 0;
    out[0] = '\0';
    for (index = 0; index < argc; ++index) {
        const char *argument = argv[index];
        if (index && !append_char(out, size, &used, ' ')) return 0;
        if (*argument && !strpbrk(argument, " \t\r\n\v\"")) {
            while (*argument)
                if (!append_char(out, size, &used, *argument++)) return 0;
            continue;
        }
        if (!append_char(out, size, &used, '"')) return 0;
        while (*argument) {
            size_t slashes = 0, i;
            while (*argument == '\\') { ++slashes; ++argument; }
            for (i = 0; i < slashes * ((*argument == '"' || !*argument) ? 2 : 1); ++i)
                if (!append_char(out, size, &used, '\\')) return 0;
            if (*argument == '"' && !append_char(out, size, &used, '\\')) return 0;
            if (*argument && !append_char(out, size, &used, *argument++)) return 0;
        }
        if (!append_char(out, size, &used, '"')) return 0;
    }
    return 1;
}

int gsh_idle_due(uint64_t now, uint64_t last_activity, unsigned idle_seconds)
{
    return idle_seconds != 0 && now >= last_activity &&
           now - last_activity >= (uint64_t)idle_seconds * 1000;
}
