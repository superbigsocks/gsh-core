#if !defined(_WIN32)
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 700

#include "gsh_platform.h"
#include "gsh.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

extern char **environ;

static char error_text[512];
static struct termios original_termios;
static int terminal_ready, terminal_raw;
static volatile sig_atomic_t resized;

static int set_error(const char *operation)
{
    snprintf(error_text, sizeof(error_text), "%s: %s", operation, strerror(errno));
    return 0;
}

const char *gsh_error(void) { return error_text; }

static void on_resize(int signal_number)
{
    (void)signal_number;
    resized = 1;
}

int gsh_term_open(void)
{
    struct sigaction action;
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return 0;
    if (tcgetattr(STDIN_FILENO, &original_termios) != 0) return 0;
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_resize;
    sigemptyset(&action.sa_mask);
    sigaction(SIGWINCH, &action, NULL);
    /* Like other interactive shells, the keyboard signals target only children. */
    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    terminal_ready = 1;
    return 1;
}

int gsh_term_raw(int enable)
{
    struct termios mode;
    if (!terminal_ready) return 0;
    if (!enable) {
        if (terminal_raw && tcsetattr(STDIN_FILENO, TCSADRAIN, &original_termios) != 0)
            return set_error("restore terminal mode");
        terminal_raw = 0;
        return 1;
    }
    mode = original_termios;
    mode.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    mode.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    mode.c_cflag |= CS8;
    mode.c_cc[VMIN] = 1;
    mode.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSADRAIN, &mode) != 0) return set_error("set raw terminal mode");
    terminal_raw = 1;
    return 1;
}

void gsh_term_close(void)
{
    if (terminal_ready) gsh_term_raw(0);
}

int gsh_term_size(int *columns, int *rows)
{
    struct winsize size;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) != 0 || !size.ws_col) {
        *columns = 80;
        *rows = 24;
        return 0;
    }
    *columns = size.ws_col;
    *rows = size.ws_row ? size.ws_row : 24;
    return 1;
}

/* Returns a byte, GSH_KEY_TIMEOUT, or GSH_KEY_ERROR. */
static int read_byte(int timeout_ms)
{
    struct pollfd descriptor = {STDIN_FILENO, POLLIN, 0};
    unsigned char byte;
    ssize_t count;
    int ready;
    for (;;) {
        if (resized) {
            resized = 0;
            return GSH_KEY_RESIZE;
        }
        ready = poll(&descriptor, 1, timeout_ms);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) return GSH_KEY_ERROR;
        if (!ready) return GSH_KEY_TIMEOUT;
        count = read(STDIN_FILENO, &byte, 1);
        if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (count <= 0) return GSH_KEY_ERROR;
        return byte;
    }
}

int gsh_term_read_key(int timeout_ms)
{
    int c = read_byte(timeout_ms), next, code = 0, modifier = 0;
    if (c != 27) return c;
    next = read_byte(40);
    if (next < 0) return 27;
    if (next == 'O') {
        next = read_byte(40);
        switch (next) {
        case 'A': return GSH_KEY_UP;
        case 'B': return GSH_KEY_DOWN;
        case 'C': return GSH_KEY_RIGHT;
        case 'D': return GSH_KEY_LEFT;
        case 'H': return GSH_KEY_HOME;
        case 'F': return GSH_KEY_END;
        default: return 27;
        }
    }
    if (next != '[') return 27;
    next = read_byte(40);
    if (next == 'M') {
        int i;
        for (i = 0; i < 3; ++i) read_byte(40);
        return GSH_KEY_MOUSE;
    }
    while (next >= '0' && next <= '9') {
        code = code * 10 + (next - '0');
        next = read_byte(40);
    }
    if (next == ';') {
        next = read_byte(40);
        while (next >= '0' && next <= '9') {
            modifier = modifier * 10 + (next - '0');
            next = read_byte(40);
        }
    }
    switch (next) {
    case 'A': return GSH_KEY_UP;
    case 'B': return GSH_KEY_DOWN;
    case 'C': return GSH_KEY_RIGHT;
    case 'D': return GSH_KEY_LEFT;
    case 'H': return modifier == 5 ? GSH_KEY_CTRL_HOME : GSH_KEY_HOME;
    case 'F': return modifier == 5 ? GSH_KEY_CTRL_END : GSH_KEY_END;
    case 'Z': return GSH_KEY_BACKTAB;
    case '~':
        switch (code) {
        case 1: case 7: return GSH_KEY_HOME;
        case 4: case 8: return GSH_KEY_END;
        case 3: return GSH_KEY_DELETE;
        case 5: return GSH_KEY_PAGE_UP;
        case 6: return GSH_KEY_PAGE_DOWN;
        default: return 27;
        }
    default:
        /* Unknown sequence: discard what remains of it. */
        while (next >= 0 && !(next >= 0x40 && next <= 0x7e)) next = read_byte(40);
        return 27;
    }
}

int gsh_term_mouse(int enable)
{
    gsh_term_puts(enable ? "\033[?1000h" : "\033[?1000l");
    return 1;
}

void gsh_term_write(const char *data, size_t length)
{
    while (length) {
        ssize_t written = write(STDOUT_FILENO, data, length);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return;
        data += written;
        length -= (size_t)written;
    }
}

void gsh_term_puts(const char *text) { gsh_term_write(text, strlen(text)); }

int gsh_get_cwd(char *out, size_t size)
{
    if (!getcwd(out, size)) return set_error("read current directory");
    return 1;
}

int gsh_set_cwd(const char *path)
{
    if (chdir(path) != 0) return set_error(path);
    return 1;
}

const char *gsh_home(void)
{
    const char *home = getenv("HOME");
    if (!home || !*home) {
        struct passwd *entry = getpwuid(getuid());
        home = entry ? entry->pw_dir : NULL;
    }
    return home;
}

int gsh_full_path(const char *path, char *out, size_t size)
{
    char cwd[GSH_PATH_MAX], joined[GSH_PATH_MAX * 2], *segments[GSH_PATH_MAX / 2];
    size_t count = 0, used = 0, i;
    char *cursor, *token;
    if (path[0] == '/') snprintf(joined, sizeof(joined), "%s", path);
    else {
        if (!gsh_get_cwd(cwd, sizeof(cwd))) return 0;
        snprintf(joined, sizeof(joined), "%s/%s", cwd, path);
    }
    /* Lexical normalization; symbolic links are deliberately not resolved. */
    for (cursor = joined; (token = strtok(cursor, "/")); cursor = NULL) {
        if (!strcmp(token, ".")) continue;
        if (!strcmp(token, "..")) { if (count) --count; continue; }
        if (count < sizeof(segments) / sizeof(segments[0])) segments[count++] = token;
    }
    if (size < 2) return 0;
    out[0] = '\0';
    for (i = 0; i < count; ++i) {
        size_t length = strlen(segments[i]);
        if (used + length + 2 > size) {
            snprintf(error_text, sizeof(error_text), "path is too long");
            return 0;
        }
        out[used++] = '/';
        memcpy(out + used, segments[i], length);
        used += length;
        out[used] = '\0';
    }
    if (!used) strcpy(out, "/");
    return 1;
}

int gsh_canonical_path(const char *path, char *out, size_t size)
{
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) return set_error(path);
    if (strlen(resolved) >= size) {
        errno = ENAMETOOLONG;
        return set_error(path);
    }
    strcpy(out, resolved);
    return 1;
}

int gsh_path_kind(const char *path)
{
    struct stat info;
    if (lstat(path, &info) != 0) return GSH_PATH_MISSING;
    if (S_ISLNK(info.st_mode)) return GSH_PATH_LINK;
    if (S_ISDIR(info.st_mode)) return GSH_PATH_DIRECTORY;
    return GSH_PATH_FILE;
}

int gsh_is_separator(char c) { return c == '/'; }

int gsh_make_directory(const char *path)
{
    if (mkdir(path, 0777) != 0) return set_error(path);
    return 1;
}

int gsh_touch(const char *path)
{
    int descriptor = open(path, O_WRONLY | O_CREAT | O_NONBLOCK | O_NOCTTY, 0666);
    if (descriptor < 0) return set_error(path);
    if (futimes(descriptor, NULL) != 0) {
        int saved = errno;
        close(descriptor);
        errno = saved;
        return set_error(path);
    }
    close(descriptor);
    return 1;
}

int gsh_copy_file(const char *source, const char *destination)
{
    char buffer[65536];
    struct stat info;
    int input, output, ok = 1;
    ssize_t count;
    input = open(source, O_RDONLY);
    if (input < 0) return set_error(source);
    if (fstat(input, &info) != 0) { close(input); return set_error(source); }
    output = open(destination, O_WRONLY | O_CREAT | O_EXCL, info.st_mode & 07777);
    if (output < 0) { close(input); return set_error(destination); }
    while ((count = read(input, buffer, sizeof(buffer))) != 0) {
        char *cursor = buffer;
        if (count < 0) {
            if (errno == EINTR) continue;
            ok = set_error(source);
            break;
        }
        while (count > 0) {
            ssize_t written = write(output, cursor, (size_t)count);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) { ok = set_error(destination); break; }
            cursor += written;
            count -= written;
        }
        if (!ok) break;
    }
    close(input);
    if (close(output) != 0 && ok) ok = set_error(destination);
    if (!ok) unlink(destination);
    return ok;
}

int gsh_move(const char *source, const char *destination)
{
    if (gsh_path_kind(destination) != GSH_PATH_MISSING) {
        errno = EEXIST;
        return set_error(destination);
    }
    if (rename(source, destination) != 0) return set_error("move");
    return 1;
}

int gsh_remove_file(const char *path)
{
    if (unlink(path) != 0) return set_error(path);
    return 1;
}

int gsh_remove_directory(const char *path)
{
    if (rmdir(path) != 0) return set_error(path);
    return 1;
}

int gsh_list_directory(const char *path, GshDirectoryVisitor visit, void *context)
{
    DIR *directory = opendir(path);
    struct dirent *entry;
    char child[GSH_PATH_MAX];
    if (!directory) return set_error(path);
    errno = 0;
    while ((entry = readdir(directory))) {
        int kind;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        snprintf(child, sizeof(child), "%s%s%s", path,
                 path[strlen(path) - 1] == '/' ? "" : "/", entry->d_name);
        kind = gsh_path_kind(child);
        if (kind == GSH_PATH_LINK) {
            struct stat info;
            if (stat(child, &info) == 0 && S_ISDIR(info.st_mode)) kind = GSH_PATH_DIRECTORY;
            else kind = GSH_PATH_FILE;
        }
        if (!visit(entry->d_name, kind, context)) { errno = 0; break; }
        errno = 0;
    }
    if (errno) {
        int saved = errno;
        closedir(directory);
        errno = saved;
        return set_error(path);
    }
    closedir(directory);
    return 1;
}

int gsh_executable_path(char *out, size_t size)
{
#ifdef __APPLE__
    char raw[GSH_PATH_MAX];
    uint32_t length = sizeof(raw);
    if (_NSGetExecutablePath(raw, &length) != 0) return 0;
    if (!realpath(raw, out)) return set_error("resolve executable");
    (void)size;
    return 1;
#else
    ssize_t length = readlink("/proc/self/exe", out, size - 1);
    if (length <= 0) return set_error("resolve executable");
    out[length] = '\0';
    return 1;
#endif
}

int gsh_is_executable(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode) && access(path, X_OK) == 0;
}

int gsh_run_program(int argc, char **argv)
{
    pid_t child;
    int status, result;
    posix_spawnattr_t attributes;
    sigset_t defaults;
    (void)argc;
    posix_spawnattr_init(&attributes);
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGQUIT);
    sigaddset(&defaults, SIGPIPE);
    sigaddset(&defaults, SIGWINCH);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF);
    result = posix_spawnp(&child, argv[0], NULL, &attributes, argv, environ);
    posix_spawnattr_destroy(&attributes);
    if (result != 0) {
        errno = result;
        if (result == ENOENT && !strchr(argv[0], '/'))
            snprintf(error_text, sizeof(error_text), "%s: command not found", argv[0]);
        else set_error(argv[0]);
        return -1;
    }
    for (;;) {
        if (waitpid(child, &status, WUNTRACED) < 0) {
            if (errno == EINTR) continue;
            set_error("wait for program");
            return 1;
        }
        /* GSH native mode has no job control; resume programs that stop themselves. */
        if (WIFSTOPPED(status)) { kill(child, SIGCONT); continue; }
        break;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

uint64_t gsh_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

void gsh_sleep_ms(unsigned milliseconds)
{
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000;
    delay.tv_nsec = (long)(milliseconds % 1000) * 1000000L;
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {}
}

#else
typedef int gsh_platform_posix_unused;
#endif
