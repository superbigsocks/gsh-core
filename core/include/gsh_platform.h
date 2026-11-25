#ifndef GSH_PLATFORM_H
#define GSH_PLATFORM_H

/* Operating-system layer shared by the portable shell. Implemented by
 * core/src/platform_posix.c (macOS, Linux) and core/src/platform_win.c. */

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define GSH_SEPARATOR '\\'
#define GSH_SEPARATOR_TEXT "\\"
#define GSH_EXE_SUFFIX ".exe"
#else
#define GSH_SEPARATOR '/'
#define GSH_SEPARATOR_TEXT "/"
#define GSH_EXE_SUFFIX ""
#endif

/* Key codes returned by gsh_term_read_key; values below 256 are input bytes. */
enum {
    GSH_KEY_ERROR = -1,
    GSH_KEY_TIMEOUT = -2,
    GSH_KEY_RESIZE = -3,
    GSH_KEY_UP = 0x100,
    GSH_KEY_DOWN,
    GSH_KEY_LEFT,
    GSH_KEY_RIGHT,
    GSH_KEY_HOME,
    GSH_KEY_END,
    GSH_KEY_DELETE,
    GSH_KEY_PAGE_UP,
    GSH_KEY_PAGE_DOWN,
    GSH_KEY_BACKTAB,
    GSH_KEY_CTRL_HOME,
    GSH_KEY_CTRL_END,
    GSH_KEY_MOUSE
};

enum { GSH_PATH_MISSING = 0, GSH_PATH_FILE, GSH_PATH_DIRECTORY, GSH_PATH_LINK };

/* Terminal. gsh_term_open returns 0 when stdin/stdout is not an interactive terminal. */
int gsh_term_open(void);
int gsh_term_raw(int enable);
void gsh_term_close(void);
int gsh_term_size(int *columns, int *rows);
/* Blocks up to timeout_ms (negative waits forever). */
int gsh_term_read_key(int timeout_ms);
int gsh_term_mouse(int enable);
void gsh_term_write(const char *data, size_t length);
void gsh_term_puts(const char *text);

/* Filesystem. Functions return 1 on success, 0 on failure (see gsh_error). */
const char *gsh_error(void);
int gsh_get_cwd(char *out, size_t size);
int gsh_set_cwd(const char *path);
const char *gsh_home(void);
int gsh_full_path(const char *path, char *out, size_t size);
/* Absolute path with links resolved (the path must exist). */
int gsh_canonical_path(const char *path, char *out, size_t size);
int gsh_path_kind(const char *path);
int gsh_is_separator(char c);
int gsh_make_directory(const char *path);
int gsh_touch(const char *path);
/* Never overwrites an existing destination. */
int gsh_copy_file(const char *source, const char *destination);
int gsh_move(const char *source, const char *destination);
int gsh_remove_file(const char *path);
int gsh_remove_directory(const char *path);
/* Callback returns 0 to stop. "." and ".." are skipped. */
typedef int (*GshDirectoryVisitor)(const char *name, int kind, void *context);
int gsh_list_directory(const char *path, GshDirectoryVisitor visit, void *context);
int gsh_executable_path(char *out, size_t size);
int gsh_is_executable(const char *path);

/* Processes. Returns the exit status, or -1 if the program could not start. */
int gsh_run_program(int argc, char **argv);

uint64_t gsh_now_ms(void);
void gsh_sleep_ms(unsigned milliseconds);

#endif
