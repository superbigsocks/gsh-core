#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include "win_tools.h"
#include <aclapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int error_path(const char *operation, const char *path)
{
    DWORD code = GetLastError();
    char message[512];
    if (!FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        NULL, code, 0, message, sizeof(message), NULL))
        snprintf(message, sizeof(message), "Windows error %lu", (unsigned long)code);
    fprintf(stderr, "gsh: %s '%s': %s\n", operation, path, message);
    return 1;
}

static int join_path(const char *directory, const char *name, char *out)
{
    int length = snprintf(out, GSH_PATH_MAX, "%s\\%s", directory, name);
    if (length < 0 || length >= GSH_PATH_MAX) {
        fprintf(stderr, "gsh: path is too long\n");
        return 0;
    }
    return 1;
}

static int normalize(const char *path, char *out)
{
    char existing[GSH_PATH_MAX], expanded[GSH_PATH_MAX], input[GSH_PATH_MAX];
    DWORD length;
    size_t prefix;
    if (!*path || strpbrk(path, "*?") || !strncmp(path, "\\\\.", 3) ||
        !strncmp(path, "\\\\?", 3)) {
        fprintf(stderr, "gsh: empty, wildcard and device paths are not supported\n");
        return 0;
    }
    if (strlen(path) >= sizeof(input)) { fprintf(stderr, "gsh: path is too long\n"); return 0; }
    strcpy(input, path);
    length = GetFullPathNameA(input, GSH_PATH_MAX, out, NULL);
    if (!length || length >= GSH_PATH_MAX) { error_path("resolve path", path); return 0; }
    while (length > 3 && out[length - 1] == '\\') out[--length] = '\0';
    /* Expand existing ancestors too, so 8.3 aliases cannot bypass containment checks. */
    strcpy(existing, out);
    prefix = strlen(existing);
    while (GetFileAttributesA(existing) == INVALID_FILE_ATTRIBUTES) {
        char *slash = strrchr(existing, '\\');
        if (!slash || slash == existing || slash == existing + 2) break;
        *slash = '\0';
        prefix = (size_t)(slash - existing);
    }
    length = GetLongPathNameA(existing, expanded, sizeof(expanded));
    if (length && length < sizeof(expanded)) {
        char result[GSH_PATH_MAX];
        int written = snprintf(result, sizeof(result), "%s%s", expanded, out + prefix);
        if (written < 0 || (size_t)written >= sizeof(result)) {
            fprintf(stderr, "gsh: expanded path is too long\n");
            return 0;
        }
        strcpy(out, result);
    }
    /* Alternate data streams and trailing-dot/space aliases complicate safe recursion. */
    {
        const char *p = out;
        while (*p) {
            if ((*p == ':' && p != out + 1) ||
                ((*p == '.' || *p == ' ') && (!p[1] || p[1] == '\\'))) {
                fprintf(stderr, "gsh: stream and trailing-dot/space paths are not supported\n");
                return 0;
            }
            ++p;
        }
    }
    return 1;
}

static int within(const char *parent, const char *path)
{
    size_t size = strlen(parent);
    return !_strnicmp(parent, path, size) &&
           (!path[size] || path[size] == '\\' || parent[size - 1] == '\\');
}

static int no_links(const char *path, int include_leaf)
{
    char part[GSH_PATH_MAX];
    size_t i, length = strlen(path);
    strcpy(part, path);
    for (i = 3; i <= length; ++i) {
        if (part[i] == '\\' || (i == length && include_leaf)) {
            char saved = part[i];
            DWORD attributes;
            part[i] = '\0';
            attributes = GetFileAttributesA(part);
            part[i] = saved;
            if (attributes != INVALID_FILE_ATTRIBUTES &&
                (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                fprintf(stderr, "gsh: operation refuses a link/junction in '%s'\n", path);
                return 0;
            }
        }
    }
    return 1;
}

static int protected_path(const char *path)
{
    char root[GSH_PATH_MAX], current[GSH_PATH_MAX], home[GSH_PATH_MAX];
    const char *profile = getenv("USERPROFILE");
    if (!GetVolumePathNameA(path, root, sizeof(root))) {
        error_path("resolve volume", path);
        return 1;
    }
    while (strlen(root) > 3 && root[strlen(root) - 1] == '\\') root[strlen(root) - 1] = '\0';
    if (!_stricmp(root, path) || (strlen(path) == 3 && path[1] == ':')) {
        fprintf(stderr, "gsh: refusing to remove or move a filesystem root\n");
        return 1;
    }
    if (!GetCurrentDirectoryA(sizeof(current), current) || !normalize(current, current)) return 1;
    if (within(path, current) || (profile && normalize(profile, home) && within(path, home))) {
        fprintf(stderr, "gsh: refusing to remove or move the current directory, home, or their ancestors\n");
        return 1;
    }
    return 0;
}

static int make_directory(const char *path, int parents)
{
    char resolved[GSH_PATH_MAX];
    size_t i;
    if (!normalize(path, resolved) || !no_links(resolved, 1)) return 1;
    if (parents) {
        for (i = 3; resolved[i]; ++i) {
            if (resolved[i] == '\\') {
                resolved[i] = '\0';
                if (!CreateDirectoryA(resolved, NULL) &&
                    !(GetLastError() == ERROR_ALREADY_EXISTS &&
                      (GetFileAttributesA(resolved) & FILE_ATTRIBUTE_DIRECTORY))) {
                    int result = error_path("create parent directory", resolved);
                    resolved[i] = '\\';
                    return result;
                }
                resolved[i] = '\\';
            }
        }
    }
    if (CreateDirectoryA(resolved, NULL)) return 0;
    if (parents && GetLastError() == ERROR_ALREADY_EXISTS &&
        (GetFileAttributesA(resolved) & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    return error_path("create directory", resolved);
}

static int remove_tree(const char *path, int recursive, unsigned depth)
{
    DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) return error_path("inspect removal", path);
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (!DeleteFileA(path)) return error_path("delete file", path);
        return 0;
    }
    if (recursive && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        char pattern[GSH_PATH_MAX];
        WIN32_FIND_DATAA entry;
        HANDLE search;
        DWORD code;
        if (depth >= 128) { fprintf(stderr, "gsh: recursion limit reached at '%s'\n", path); return 1; }
        if (!join_path(path, "*", pattern)) return 1;
        search = FindFirstFileA(pattern, &entry);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                char nested[GSH_PATH_MAX];
                if (!strcmp(entry.cFileName, ".") || !strcmp(entry.cFileName, "..")) continue;
                if (!join_path(path, entry.cFileName, nested) || remove_tree(nested, 1, depth + 1)) {
                    FindClose(search);
                    return 1;
                }
            } while (FindNextFileA(search, &entry));
            code = GetLastError();
            FindClose(search);
            if (code != ERROR_NO_MORE_FILES) { SetLastError(code); return error_path("enumerate removal", path); }
        } else if (GetLastError() != ERROR_FILE_NOT_FOUND) return error_path("enumerate removal", path);
    }
    if (!RemoveDirectoryA(path)) return error_path("delete directory (use rm -r for contents)", path);
    return 0;
}

static int copy_tree(const char *source, const char *destination, int recursive, unsigned depth)
{
    DWORD attributes = GetFileAttributesA(source), code;
    char pattern[GSH_PATH_MAX];
    WIN32_FIND_DATAA entry;
    HANDLE search;
    if (attributes == INVALID_FILE_ATTRIBUTES) return error_path("inspect source", source);
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        fprintf(stderr, "gsh: copy refuses links/junctions: '%s'\n", source);
        return 1;
    }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (!CopyFileA(source, destination, TRUE)) return error_path("copy without overwriting", destination);
        return 0;
    }
    if (!recursive) { fprintf(stderr, "gsh: directory copy requires cp -r\n"); return 2; }
    if (depth >= 128) { fprintf(stderr, "gsh: copy recursion limit reached\n"); return 1; }
    if (!CreateDirectoryA(destination, NULL)) return error_path("create copy destination", destination);
    if (!join_path(source, "*", pattern)) return 1;
    search = FindFirstFileA(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : error_path("enumerate copy", source);
    do {
        char from[GSH_PATH_MAX], to[GSH_PATH_MAX];
        if (!strcmp(entry.cFileName, ".") || !strcmp(entry.cFileName, "..")) continue;
        if (!join_path(source, entry.cFileName, from) || !join_path(destination, entry.cFileName, to) ||
            copy_tree(from, to, 1, depth + 1)) {
            FindClose(search);
            return 1;
        }
    } while (FindNextFileA(search, &entry));
    code = GetLastError();
    FindClose(search);
    if (code != ERROR_NO_MORE_FILES) { SetLastError(code); return error_path("enumerate copy", source); }
    return 0;
}

static int change_permissions(const char *mode, const char *path)
{
    HANDLE token;
    DWORD size = 0, code, attributes;
    TOKEN_USER *user;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    PACL old_acl = NULL, new_acl = NULL;
    EXPLICIT_ACCESSA access = {0};
    char resolved[GSH_PATH_MAX];
    DWORD rights;
    if (!strcmp(mode, "read")) rights = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    else if (!strcmp(mode, "write")) rights = FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE;
    else if (!strcmp(mode, "full")) rights = FILE_ALL_ACCESS;
    else if (!strcmp(mode, "+w") || !strcmp(mode, "-w")) {
        if (!normalize(path, resolved) || !no_links(resolved, 1)) return 1;
        attributes = GetFileAttributesA(resolved);
        if (attributes == INVALID_FILE_ATTRIBUTES) return error_path("read attributes", path);
        if (!SetFileAttributesA(resolved, !strcmp(mode, "+w") ?
                               attributes & ~FILE_ATTRIBUTE_READONLY : attributes | FILE_ATTRIBUTE_READONLY))
            return error_path("change read-only attribute", path);
        return 0;
    } else { fprintf(stderr, "gsh: usage: chmod <read|write|full|+w|-w> <path>\n"); return 2; }
    if (!normalize(path, resolved) || !no_links(resolved, 1)) return 1;
    attributes = GetFileAttributesA(resolved);
    if (attributes == INVALID_FILE_ATTRIBUTES) return error_path("read permissions", path);
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return error_path("read user token", path);
    if (GetTokenInformation(token, TokenUser, NULL, 0, &size) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || !size) {
        CloseHandle(token);
        return error_path("measure current-user token", path);
    }
    user = malloc(size);
    if (!user) { CloseHandle(token); fprintf(stderr, "gsh: cannot allocate user token\n"); return 1; }
    if (!GetTokenInformation(token, TokenUser, user, size, &size)) {
        free(user); CloseHandle(token); return error_path("read current user", path);
    }
    CloseHandle(token);
    code = GetNamedSecurityInfoA(resolved, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                NULL, NULL, &old_acl, NULL, &descriptor);
    if (code == ERROR_SUCCESS) {
        if (!old_acl) {
            fprintf(stderr, "gsh: chmod refuses to replace a null DACL; use icacls explicitly\n");
            LocalFree(descriptor);
            free(user);
            return 1;
        }
        access.grfAccessPermissions = rights;
        access.grfAccessMode = SET_ACCESS;
        access.grfInheritance = attributes & FILE_ATTRIBUTE_DIRECTORY ?
                                SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
        access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        access.Trustee.TrusteeType = TRUSTEE_IS_USER;
        access.Trustee.ptstrName = (LPSTR)user->User.Sid;
        code = SetEntriesInAclA(1, &access, old_acl, &new_acl);
        if (code == ERROR_SUCCESS)
            code = SetNamedSecurityInfoA(resolved, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                        NULL, NULL, new_acl, NULL);
    }
    if (new_acl) LocalFree(new_acl);
    if (descriptor) LocalFree(descriptor);
    free(user);
    if (code != ERROR_SUCCESS) { SetLastError(code); return error_path("change current-user ACL", path); }
    return 0;
}

int gsh_file_command(int argc, char **argv)
{
    const char *command = argv[0];
    int start = 1, flag = 0, literal = 0, i;
    if (!strcmp(command, "chmod")) {
        if (argc != 3) { fprintf(stderr, "gsh: usage: chmod <read|write|full|+w|-w> <path>\n"); return 2; }
        return change_permissions(argv[1], argv[2]);
    }
    if (strcmp(command, "mkdir") && strcmp(command, "touch") && strcmp(command, "rm") &&
        strcmp(command, "rmdir") && strcmp(command, "cp") && strcmp(command, "mv")) return -1;
    if (argc > 1 && ((!strcmp(command, "mkdir") && !strcmp(argv[1], "-p")) ||
        ((!strcmp(command, "cp") || !strcmp(command, "rm")) &&
         (!strcmp(argv[1], "-r") || !strcmp(argv[1], "-R"))))) { flag = 1; ++start; }
    if (argc > start && !strcmp(argv[start], "--")) { literal = 1; ++start; }
    if (argc <= start || ((!strcmp(command, "cp") || !strcmp(command, "mv")) && argc - start != 2)) {
        fprintf(stderr, "gsh: usage: mkdir [-p] paths | touch paths | rm [-r] paths | rmdir paths | cp [-r] source destination | mv source destination\n");
        return 2;
    }
    for (i = start; i < argc; ++i) {
        if (!literal && argv[i][0] == '-') {
            fprintf(stderr, "gsh: unknown option; use -- or an explicit .\\path for names starting with '-'\n");
            return 2;
        }
    }
    if (!strcmp(command, "cp") || !strcmp(command, "mv")) {
        char source[GSH_PATH_MAX], destination[GSH_PATH_MAX], nested[GSH_PATH_MAX];
        DWORD attributes;
        if (!normalize(argv[start], source) || !normalize(argv[start + 1], destination) ||
            !no_links(source, 1) || !no_links(destination, 1)) return 1;
        attributes = GetFileAttributesA(destination);
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            const char *name = strrchr(source, '\\');
            if (!name || !join_path(destination, name + 1, nested)) return 1;
            strcpy(destination, nested);
        }
        if (within(source, destination) || !no_links(destination, 1)) {
            fprintf(stderr, "gsh: destination must not be the source or inside it\n");
            return 1;
        }
        if (!strcmp(command, "cp")) return copy_tree(source, destination, flag, 0);
        if (protected_path(source)) return 1;
        /* Cross-volume removal happens only after a complete copy. */
        if (!MoveFileExA(source, destination, MOVEFILE_WRITE_THROUGH)) {
            if (GetLastError() != ERROR_NOT_SAME_DEVICE) return error_path("move without overwriting", source);
            if (copy_tree(source, destination, 1, 0)) return 1;
            if (remove_tree(source, 1, 0)) {
                fprintf(stderr, "gsh: cross-volume copy completed but source removal failed; both copies may remain\n");
                return 1;
            }
        }
        return 0;
    }
    for (i = start; i < argc; ++i) {
        char path[GSH_PATH_MAX];
        if (!strcmp(command, "mkdir")) { if (make_directory(argv[i], flag)) return 1; continue; }
        if (!normalize(argv[i], path) || !no_links(path, !strcmp(command, "touch"))) return 1;
        if (!strcmp(command, "touch")) {
            FILETIME now;
            HANDLE file = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (file == INVALID_HANDLE_VALUE) return error_path("create/touch file", path);
            GetSystemTimeAsFileTime(&now);
            if (!SetFileTime(file, NULL, &now, &now)) { CloseHandle(file); return error_path("touch timestamp", path); }
            CloseHandle(file);
        } else {
            if (protected_path(path)) return 1;
            if (!strcmp(command, "rmdir")) {
                if (!RemoveDirectoryA(path)) return error_path("remove empty directory", path);
            } else if (remove_tree(path, flag, 0)) return 1;
        }
    }
    return 0;
}
