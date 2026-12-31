#define _POSIX_C_SOURCE 200809L

#include "game_files.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>

#ifdef _WIN32
#include <windows.h>
#include <winternl.h>
#include <io.h>

static int file_error(DWORD error) {
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        return ENOENT;
    return error == ERROR_ACCESS_DENIED ? EACCES : EINVAL;
}

GameDirectory game_directory_open(const char *path) {
    gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
    if (!wide) {
        errno = EINVAL;
        return -1;
    }
    HANDLE dir =
        CreateFileW(wide, FILE_LIST_DIRECTORY | FILE_TRAVERSE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD error = GetLastError();
    g_free(wide);
    if (dir == INVALID_HANDLE_VALUE) {
        errno = file_error(error);
        return -1;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(dir, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        CloseHandle(dir);
        errno = ENOTDIR;
        return -1;
    }
    return (GameDirectory)dir;
}

void game_directory_close(GameDirectory dir) {
    CloseHandle((HANDLE)dir);
}

static WCHAR *handle_path(HANDLE handle) {
    DWORD capacity = GetFinalPathNameByHandleW(handle, NULL, 0, 0);
    if (!capacity)
        return NULL;
    WCHAR *path = g_new(WCHAR, capacity);
    DWORD length = GetFinalPathNameByHandleW(handle, path, capacity, 0);
    if (!length || length >= capacity) {
        g_free(path);
        return NULL;
    }
    return path;
}

bool game_directory_enter(GameDirectory dir) {
    WCHAR *path = handle_path((HANDLE)dir);
    bool ok = path && SetCurrentDirectoryW(path);
    g_free(path);
    if (!ok)
        errno = EACCES;
    return ok;
}

char *game_file_name(FILE *file) {
    WCHAR *path = handle_path((HANDLE)_get_osfhandle(fileno(file)));
    char *name = path ? g_utf16_to_utf8(path, -1, NULL, NULL, NULL) : NULL;
    g_free(path);
    return name;
}

// Open one component against the pinned parent. Never let Win32 reinterpret
// a drive letter, alternate stream, separator or junction as part of the name.
static GameDirectory open_part(GameDirectory dir, const char *part, size_t n, bool directory) {
    WCHAR wide[255];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, part, n, wide, 255);
    if (!count || memchr(part, '\\', n) || memchr(part, ':', n)) {
        errno = EINVAL;
        return -1;
    }
    USHORT size = count * sizeof *wide;
    UNICODE_STRING name = {size, size, wide};
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, (HANDLE)dir, NULL);
    IO_STATUS_BLOCK status;
    HANDLE child;
    ULONG flags = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
                  (directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE);
    NTSTATUS result =
        NtOpenFile(&child, FILE_GENERIC_READ, &attributes, &status, FILE_SHARE_READ, flags);
    if (!NT_SUCCESS(result)) {
        errno = file_error(RtlNtStatusToDosError(result));
        return -1;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(child, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        GetFileType(child) != FILE_TYPE_DISK) {
        CloseHandle(child);
        errno = EINVAL;
        return -1;
    }
    if (directory)
        return (GameDirectory)child;
    int fd = _open_osfhandle((intptr_t)child, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (fd < 0)
        CloseHandle(child);
    return fd;
}
#else
#include <sys/stat.h>

GameDirectory game_directory_open(const char *path) {
    return open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

void game_directory_close(GameDirectory dir) {
    close(dir);
}

bool game_directory_enter(GameDirectory dir) {
    return fchdir(dir) == 0;
}

char *game_file_name(FILE *file) {
    return g_strdup_printf("/proc/self/fd/%d", fileno(file));
}

static GameDirectory open_part(GameDirectory dir, const char *part, size_t n, bool directory) {
    char name[NAME_MAX + 1];
    memcpy(name, part, n);
    name[n] = 0;
    int flags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | (directory ? O_DIRECTORY : O_NONBLOCK);
    int fd = openat(dir, name, flags);
    if (fd >= 0 && !directory) {
        struct stat st;
        int error = fstat(fd, &st) ? errno : !S_ISREG(st.st_mode) ? EINVAL : 0;
        if (error) {
            close(fd);
            errno = error;
            return -1;
        }
    }
    return fd;
}
#endif

FILE *game_open_file(GameDirectory root, const char *path) {
    GameDirectory dir = root;
    for (;;) {
        size_t n = strcspn(path, "/");
        if (!n || n > 255 || (n == 2 && !memcmp(path, "..", 2))) {
            if (dir != root)
                game_directory_close(dir);
            errno = EINVAL;
            return NULL;
        }
        if (path[n] && n == 1 && *path == '.') {
            path += 2;
            continue;
        }
        GameDirectory child = open_part(dir, path, n, path[n] != 0);
        int error = errno;
        if (dir != root)
            game_directory_close(dir);
        if (child < 0) {
            errno = error;
            return NULL;
        }
        if (!path[n]) {
            FILE *file = fdopen(child, "rb");
            if (!file) {
                error = errno;
                close(child);
                errno = error;
            }
            return file;
        }
        dir = child;
        path += n + 1;
    }
}
