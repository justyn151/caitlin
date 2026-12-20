/* fileio.c - reading files and crash-safe saving, using the OS directly.
 *
 * Saving never writes into the original file. It writes a temporary file next
 * to it, flushes it to disk, then swaps it in with one atomic rename/replace.
 * A crash or power loss leaves either the old file or the new one, never a
 * half-written mix. Paths are UTF-8 on every platform. */
#ifndef _WIN32
#define _XOPEN_SOURCE 700 /* POSIX 2008 + XSI: realpath() is XSI, hidden by _POSIX_C_SOURCE on glibc */
#endif

#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TMP_SUFFIX ".cedit~"

static char *with_suffix(const char *path, const char *suffix)
{
    size_t a = strlen(path), b = strlen(suffix);
    char *p = malloc(a + b + 1);
    if (p) {
        memcpy(p, path, a);
        memcpy(p + a, suffix, b + 1);
    }
    return p;
}

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static wchar_t *widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) {
        free(w);
        w = NULL;
    }
    return w;
}

static void win_error(char *err, size_t errlen, const char *what)
{
    DWORD code = GetLastError();
    char msg[256] = "";
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code,
                   0, msg, sizeof msg, NULL);
    size_t n = strlen(msg);
    while (n > 0 && (msg[n - 1] == '\n' || msg[n - 1] == '\r' || msg[n - 1] == '.'))
        msg[--n] = '\0';
    snprintf(err, errlen, "%s: %s (error %lu)", what, msg, (unsigned long)code);
}

FileStatus plat_read_file(const char *path, char **data, size_t *len)
{
    *data = NULL;
    *len = 0;
    wchar_t *w = widen(path);
    if (!w)
        return FILE_ERROR;
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? FILE_NOT_FOUND : FILE_ERROR;
    }

    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || size.QuadPart > (LONGLONG)1 << 31) {
        CloseHandle(h);
        return FILE_ERROR;
    }
    size_t n = (size_t)size.QuadPart;
    char *buf = malloc(n + 1);
    if (!buf) {
        CloseHandle(h);
        return FILE_ERROR;
    }
    size_t got = 0;
    while (got < n) {
        DWORD chunk = 0;
        DWORD want = (DWORD)((n - got) > (1u << 30) ? (1u << 30) : (n - got));
        if (!ReadFile(h, buf + got, want, &chunk, NULL) || chunk == 0)
            break;
        got += chunk;
    }
    CloseHandle(h);
    if (got != n) {
        free(buf);
        return FILE_ERROR;
    }
    buf[n] = '\0';
    *data = buf;
    *len = n;
    return FILE_OK;
}

int64_t plat_file_mtime(const char *path)
{
    wchar_t *w = widen(path);
    WIN32_FILE_ATTRIBUTE_DATA a;
    bool ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &a);
    free(w);
    if (!ok)
        return 0;
    /* write time plus size: catches changes even within the clock's resolution */
    int64_t t = ((int64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    return t ^ ((int64_t)a.nFileSizeLow << 1);
}

char *plat_full_path(const char *path)
{
    wchar_t *w = widen(path);
    if (!w)
        return NULL;
    DWORD n = GetFullPathNameW(w, 0, NULL, NULL);
    wchar_t *full = n ? malloc(n * sizeof *full) : NULL;
    char *out = NULL;
    if (full && GetFullPathNameW(w, n, full, NULL)) {
        int len = WideCharToMultiByte(CP_UTF8, 0, full, -1, NULL, 0, NULL, NULL);
        out = len > 0 ? malloc((size_t)len) : NULL;
        if (out)
            WideCharToMultiByte(CP_UTF8, 0, full, -1, out, len, NULL, NULL);
        for (char *p = out; p && *p; p++) /* one separator everywhere; Windows accepts '/' */
            if (*p == '\\')
                *p = '/';
    }
    free(full);
    free(w);
    return out;
}

bool plat_write_file_atomic(const char *path, const void *data, size_t len, char *err, size_t errlen)
{
    bool ok = false;
    char *tmp = with_suffix(path, TMP_SUFFIX);
    wchar_t *wpath = widen(path), *wtmp = tmp ? widen(tmp) : NULL;
    if (!tmp || !wpath || !wtmp) {
        snprintf(err, errlen, "out of memory");
        goto done;
    }

    HANDLE h = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        win_error(err, errlen, "Cannot create temporary file");
        goto done;
    }
    const char *p = data;
    size_t left = len;
    while (left > 0) {
        DWORD chunk = (DWORD)(left > (1u << 30) ? (1u << 30) : left), wrote = 0;
        if (!WriteFile(h, p, chunk, &wrote, NULL) || wrote == 0) {
            win_error(err, errlen, "Writing failed");
            CloseHandle(h);
            DeleteFileW(wtmp);
            goto done;
        }
        p += wrote;
        left -= wrote;
    }
    if (!FlushFileBuffers(h)) {
        win_error(err, errlen, "Flushing to disk failed");
        CloseHandle(h);
        DeleteFileW(wtmp);
        goto done;
    }
    CloseHandle(h);

    if (GetFileAttributesW(wpath) != INVALID_FILE_ATTRIBUTES) {
        /* ReplaceFile keeps the original's attributes, ACLs and creation time */
        if (!ReplaceFileW(wpath, wtmp, NULL, REPLACEFILE_IGNORE_MERGE_ERRORS, NULL, NULL) &&
            !MoveFileExW(wtmp, wpath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            win_error(err, errlen, "Replacing the file failed");
            DeleteFileW(wtmp);
            goto done;
        }
    } else if (!MoveFileExW(wtmp, wpath, MOVEFILE_WRITE_THROUGH)) {
        win_error(err, errlen, "Creating the file failed");
        DeleteFileW(wtmp);
        goto done;
    }
    ok = true;

done:
    free(tmp);
    free(wpath);
    free(wtmp);
    return ok;
}

#else /* POSIX */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

int64_t plat_file_mtime(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return 0;
    /* seconds plus size: catches most changes within the same second too */
    return (int64_t)st.st_mtime * 1000003 + (int64_t)st.st_size;
}

char *plat_full_path(const char *path)
{
    char *r = realpath(path, NULL);
    if (r)
        return r;
    /* a file that doesn't exist yet: resolve its folder instead */
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    char *dir = NULL;
    if (slash) {
        size_t n = slash == path ? 1 : (size_t)(slash - path);
        char *d = malloc(n + 1);
        if (d) {
            memcpy(d, path, n);
            d[n] = '\0';
            dir = realpath(d, NULL);
            free(d);
        }
    } else {
        dir = realpath(".", NULL);
    }
    char *out = NULL;
    if (dir) {
        size_t dn = strlen(dir);
        out = malloc(dn + strlen(base) + 2);
        if (out)
            sprintf(out, "%s%s%s", dir, dn && dir[dn - 1] == '/' ? "" : "/", base);
        free(dir);
    } else if ((out = malloc(strlen(path) + 1))) {
        strcpy(out, path);
    }
    return out;
}

FileStatus plat_read_file(const char *path, char **data, size_t *len)
{
    *data = NULL;
    *len = 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return errno == ENOENT ? FILE_NOT_FOUND : FILE_ERROR;

    size_t cap = 1 << 16, n = 0;
    char *buf = malloc(cap + 1);
    while (buf) {
        n += fread(buf + n, 1, cap - n, f);
        if (n < cap)
            break;
        cap *= 2;
        char *nb = realloc(buf, cap + 1);
        if (!nb) {
            free(buf);
            buf = NULL;
        } else {
            buf = nb;
        }
    }
    bool failed = !buf || ferror(f);
    fclose(f);
    if (failed) {
        free(buf);
        return FILE_ERROR;
    }
    buf[n] = '\0';
    *data = buf;
    *len = n;
    return FILE_OK;
}

static void fsync_parent_dir(const char *path)
{
    char *dir = with_suffix(path, "");
    if (!dir)
        return;
    char *slash = strrchr(dir, '/');
    if (slash)
        *(slash == dir ? slash + 1 : slash) = '\0';
    else
        strcpy(dir, ".");
    int fd = open(dir, O_RDONLY);
    if (fd >= 0) {
        fsync(fd);
        close(fd);
    }
    free(dir);
}

bool plat_write_file_atomic(const char *path, const void *data, size_t len, char *err, size_t errlen)
{
    /* save through symlinks: replace the file the link points to, not the link */
    char *real = realpath(path, NULL);
    const char *target = real ? real : path;
    char *tmp = with_suffix(target, TMP_SUFFIX);
    bool ok = false;
    if (!tmp) {
        snprintf(err, errlen, "out of memory");
        goto done;
    }

    struct stat st;
    bool existed = stat(target, &st) == 0;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, existed ? (st.st_mode & 07777) : 0666);
    if (fd < 0) {
        snprintf(err, errlen, "Cannot create temporary file: %s", strerror(errno));
        goto done;
    }
    const char *p = data;
    size_t left = len;
    while (left > 0) {
        ssize_t w = write(fd, p, left);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            snprintf(err, errlen, "Writing failed: %s", strerror(errno));
            close(fd);
            unlink(tmp);
            goto done;
        }
        p += w;
        left -= (size_t)w;
    }
    if (existed)
        fchmod(fd, st.st_mode & 07777);
    if (fsync(fd) != 0) {
        snprintf(err, errlen, "Flushing to disk failed: %s", strerror(errno));
        close(fd);
        unlink(tmp);
        goto done;
    }
    close(fd);
    if (rename(tmp, target) != 0) {
        snprintf(err, errlen, "Replacing the file failed: %s", strerror(errno));
        unlink(tmp);
        goto done;
    }
    fsync_parent_dir(target);
    ok = true;

done:
    free(tmp);
    free(real);
    return ok;
}

#endif
