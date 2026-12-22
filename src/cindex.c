/* cindex.c - the project's C declarations (see cindex.h). */
#include "cindex.h"
#include "platform.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES     2000           /* parsed files */
#define MAX_BYTES     (48u << 20)    /* their total size */
#define MAX_FILE_SIZE (4u << 20)     /* bigger files are left out */
#define MAX_WALK      30000          /* folder entries looked at */
#define MAX_DEPTH     12

/* The C library: what <stdio.h>, <stdlib.h>, <string.h>... declare, so their
 * functions and structs complete without reading the system's headers. */
static const char g_libc[] =
    "typedef unsigned long size_t; typedef long ssize_t; typedef long ptrdiff_t;\n"
    "typedef long intptr_t; typedef unsigned long uintptr_t; typedef long off_t;\n"
    "typedef signed char int8_t; typedef short int16_t; typedef int int32_t; typedef long long int64_t;\n"
    "typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t;\n"
    "typedef unsigned long long uint64_t; typedef long long intmax_t; typedef unsigned long long uintmax_t;\n"
    "typedef int wchar_t; typedef long time_t; typedef long clock_t; typedef int pid_t; typedef unsigned int mode_t;\n"
    "typedef struct FILE FILE; typedef struct va_list *va_list; typedef long fpos_t;\n"
    "typedef struct { int quot; int rem; } div_t; typedef struct { long quot; long rem; } ldiv_t;\n"
    "#define NULL ((void *)0)\n#define EOF (-1)\n#define BUFSIZ 8192\n#define SEEK_SET 0\n#define SEEK_CUR 1\n"
    "#define SEEK_END 2\n#define EXIT_SUCCESS 0\n#define EXIT_FAILURE 1\n#define RAND_MAX 2147483647\n"
    "#define INT_MAX 2147483647\n#define INT_MIN (-INT_MAX - 1)\n#define UINT_MAX 4294967295u\n"
    "#define LONG_MAX 9223372036854775807L\n#define CHAR_BIT 8\n#define SIZE_MAX 18446744073709551615u\n"
    "#define PATH_MAX 4096\n#define true 1\n#define false 0\n"
    "#define assert(expression)\n#define offsetof(type, member)\n#define va_start(ap, last)\n"
    "#define va_arg(ap, type)\n#define va_end(ap)\n#define va_copy(dest, src)\n"
    "#define errno (*__errno())\n#define stdin stdin\n#define stdout stdout\n#define stderr stderr\n"
    "extern FILE *stdin, *stdout, *stderr;\n"
    /* stdio.h */
    "int printf(const char *format, ...);\n"
    "int fprintf(FILE *stream, const char *format, ...);\n"
    "int sprintf(char *str, const char *format, ...);\n"
    "int snprintf(char *str, size_t size, const char *format, ...);\n"
    "int vprintf(const char *format, va_list ap);\n"
    "int vfprintf(FILE *stream, const char *format, va_list ap);\n"
    "int vsprintf(char *str, const char *format, va_list ap);\n"
    "int vsnprintf(char *str, size_t size, const char *format, va_list ap);\n"
    "int scanf(const char *format, ...);\n"
    "int fscanf(FILE *stream, const char *format, ...);\n"
    "int sscanf(const char *str, const char *format, ...);\n"
    "FILE *fopen(const char *path, const char *mode);\n"
    "FILE *freopen(const char *path, const char *mode, FILE *stream);\n"
    "FILE *fdopen(int fd, const char *mode);\n"
    "int fclose(FILE *stream);\n"
    "size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream);\n"
    "size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);\n"
    "int fgetc(FILE *stream);\nint getc(FILE *stream);\nint getchar(void);\n"
    "char *fgets(char *s, int size, FILE *stream);\n"
    "int fputc(int c, FILE *stream);\nint putc(int c, FILE *stream);\nint putchar(int c);\n"
    "int fputs(const char *s, FILE *stream);\nint puts(const char *s);\n"
    "int ungetc(int c, FILE *stream);\n"
    "int fseek(FILE *stream, long offset, int whence);\nlong ftell(FILE *stream);\n"
    "void rewind(FILE *stream);\nint fflush(FILE *stream);\nint feof(FILE *stream);\n"
    "int ferror(FILE *stream);\nvoid clearerr(FILE *stream);\nint fileno(FILE *stream);\n"
    "void perror(const char *s);\nint remove(const char *path);\n"
    "int rename(const char *oldpath, const char *newpath);\n"
    "FILE *tmpfile(void);\nint setvbuf(FILE *stream, char *buf, int mode, size_t size);\n"
    "FILE *popen(const char *command, const char *type);\nint pclose(FILE *stream);\n"
    "ssize_t getline(char **lineptr, size_t *n, FILE *stream);\n"
    /* stdlib.h */
    "void *malloc(size_t size);\nvoid *calloc(size_t nmemb, size_t size);\n"
    "void *realloc(void *ptr, size_t size);\nvoid free(void *ptr);\n"
    "void *aligned_alloc(size_t alignment, size_t size);\n"
    "void exit(int status);\nvoid _Exit(int status);\nvoid abort(void);\n"
    "int atexit(void (*function)(void));\n"
    "int atoi(const char *nptr);\nlong atol(const char *nptr);\ndouble atof(const char *nptr);\n"
    "long strtol(const char *nptr, char **endptr, int base);\n"
    "long long strtoll(const char *nptr, char **endptr, int base);\n"
    "unsigned long strtoul(const char *nptr, char **endptr, int base);\n"
    "unsigned long long strtoull(const char *nptr, char **endptr, int base);\n"
    "double strtod(const char *nptr, char **endptr);\nfloat strtof(const char *nptr, char **endptr);\n"
    "int rand(void);\nvoid srand(unsigned int seed);\n"
    "void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *a, const void *b));\n"
    "void *bsearch(const void *key, const void *base, size_t nmemb, size_t size, int (*compar)(const void *a, const void *b));\n"
    "int abs(int j);\nlong labs(long j);\ndiv_t div(int numerator, int denominator);\n"
    "char *getenv(const char *name);\nint setenv(const char *name, const char *value, int overwrite);\n"
    "int system(const char *command);\nchar *realpath(const char *path, char *resolved_path);\n"
    /* string.h */
    "void *memcpy(void *dest, const void *src, size_t n);\n"
    "void *memmove(void *dest, const void *src, size_t n);\n"
    "void *memset(void *s, int c, size_t n);\n"
    "int memcmp(const void *s1, const void *s2, size_t n);\n"
    "void *memchr(const void *s, int c, size_t n);\n"
    "size_t strlen(const char *s);\nsize_t strnlen(const char *s, size_t maxlen);\n"
    "char *strcpy(char *dest, const char *src);\nchar *strncpy(char *dest, const char *src, size_t n);\n"
    "char *strcat(char *dest, const char *src);\nchar *strncat(char *dest, const char *src, size_t n);\n"
    "int strcmp(const char *s1, const char *s2);\nint strncmp(const char *s1, const char *s2, size_t n);\n"
    "int strcoll(const char *s1, const char *s2);\n"
    "char *strchr(const char *s, int c);\nchar *strrchr(const char *s, int c);\n"
    "char *strstr(const char *haystack, const char *needle);\n"
    "size_t strspn(const char *s, const char *accept);\nsize_t strcspn(const char *s, const char *reject);\n"
    "char *strpbrk(const char *s, const char *accept);\n"
    "char *strtok(char *str, const char *delim);\nchar *strtok_r(char *str, const char *delim, char **saveptr);\n"
    "char *strdup(const char *s);\nchar *strndup(const char *s, size_t n);\nchar *strerror(int errnum);\n"
    "int strcasecmp(const char *s1, const char *s2);\nint strncasecmp(const char *s1, const char *s2, size_t n);\n"
    /* ctype.h */
    "int isalnum(int c);\nint isalpha(int c);\nint isdigit(int c);\nint isxdigit(int c);\n"
    "int islower(int c);\nint isupper(int c);\nint isspace(int c);\nint ispunct(int c);\n"
    "int isprint(int c);\nint iscntrl(int c);\nint isgraph(int c);\nint isblank(int c);\n"
    "int tolower(int c);\nint toupper(int c);\n"
    /* math.h */
    "double sqrt(double x);\ndouble pow(double x, double y);\ndouble exp(double x);\ndouble log(double x);\n"
    "double log10(double x);\ndouble log2(double x);\ndouble sin(double x);\ndouble cos(double x);\n"
    "double tan(double x);\ndouble asin(double x);\ndouble acos(double x);\ndouble atan(double x);\n"
    "double atan2(double y, double x);\ndouble floor(double x);\ndouble ceil(double x);\n"
    "double round(double x);\ndouble trunc(double x);\ndouble fabs(double x);\n"
    "double fmod(double x, double y);\ndouble hypot(double x, double y);\n"
    "double fmin(double x, double y);\ndouble fmax(double x, double y);\n"
    "float sqrtf(float x);\nfloat powf(float x, float y);\nfloat sinf(float x);\nfloat cosf(float x);\n"
    "float floorf(float x);\nfloat ceilf(float x);\nfloat roundf(float x);\nfloat fabsf(float x);\n"
    "float fminf(float x, float y);\nfloat fmaxf(float x, float y);\nfloat atan2f(float y, float x);\n"
    "#define M_PI 3.14159265358979323846\n#define INFINITY (1.0f / 0.0f)\n#define NAN (0.0f / 0.0f)\n"
    /* time.h */
    "struct tm { int tm_sec; int tm_min; int tm_hour; int tm_mday; int tm_mon; int tm_year;\n"
    "  int tm_wday; int tm_yday; int tm_isdst; };\n"
    "struct timespec { time_t tv_sec; long tv_nsec; };\n"
    "struct timeval { time_t tv_sec; long tv_usec; };\n"
    "time_t time(time_t *tloc);\nclock_t clock(void);\ndouble difftime(time_t time1, time_t time0);\n"
    "struct tm *localtime(const time_t *timep);\nstruct tm *gmtime(const time_t *timep);\n"
    "time_t mktime(struct tm *tm);\n"
    "size_t strftime(char *s, size_t max, const char *format, const struct tm *tm);\n"
    "int nanosleep(const struct timespec *req, struct timespec *rem);\n"
    "int clock_gettime(int clockid, struct timespec *tp);\n"
    "#define CLOCKS_PER_SEC 1000000\n"
    /* signal.h, setjmp.h */
    "typedef void (*sighandler_t)(int signum);\n"
    "sighandler_t signal(int signum, sighandler_t handler);\nint raise(int sig);\n"
    "typedef long jmp_buf[8];\nint setjmp(jmp_buf env);\nvoid longjmp(jmp_buf env, int val);\n"
    /* POSIX: unistd.h, fcntl.h, sys/stat.h, dirent.h */
    "ssize_t read(int fd, void *buf, size_t count);\nssize_t write(int fd, const void *buf, size_t count);\n"
    "int open(const char *pathname, int flags, ...);\nint close(int fd);\n"
    "off_t lseek(int fd, off_t offset, int whence);\nint unlink(const char *pathname);\n"
    "int access(const char *pathname, int mode);\nchar *getcwd(char *buf, size_t size);\n"
    "int chdir(const char *path);\nint mkdir(const char *pathname, mode_t mode);\n"
    "int rmdir(const char *pathname);\nunsigned int sleep(unsigned int seconds);\n"
    "int usleep(unsigned int usec);\npid_t fork(void);\npid_t getpid(void);\nint pipe(int pipefd[2]);\n"
    "int dup2(int oldfd, int newfd);\nint execvp(const char *file, char *const argv[]);\n"
    "pid_t waitpid(pid_t pid, int *wstatus, int options);\nint kill(pid_t pid, int sig);\n"
    "struct stat { unsigned long st_dev; unsigned long st_ino; mode_t st_mode; unsigned long st_nlink;\n"
    "  unsigned int st_uid; unsigned int st_gid; off_t st_size; time_t st_atime; time_t st_mtime;\n"
    "  time_t st_ctime; };\n"
    "int stat(const char *pathname, struct stat *statbuf);\nint fstat(int fd, struct stat *statbuf);\n"
    "int lstat(const char *pathname, struct stat *statbuf);\n"
    "typedef struct DIR DIR;\n"
    "struct dirent { unsigned long d_ino; unsigned char d_type; char d_name[256]; };\n"
    "DIR *opendir(const char *name);\nstruct dirent *readdir(DIR *dirp);\nint closedir(DIR *dirp);\n"
    /* pthread.h */
    "typedef unsigned long pthread_t; typedef struct pthread_mutex_t pthread_mutex_t;\n"
    "int pthread_create(pthread_t *thread, const void *attr, void *(*start_routine)(void *arg), void *arg);\n"
    "int pthread_join(pthread_t thread, void **retval);\n"
    "int pthread_mutex_lock(pthread_mutex_t *mutex);\nint pthread_mutex_unlock(pthread_mutex_t *mutex);\n";

typedef struct {
    char *path;         /* with / separators */
    int64_t stamp;
    CFile cf;
    bool parsed;        /* cf is valid */
    bool dirty;         /* read it again */
    bool seed;          /* a source file of the folder itself (not only #included) */
    bool reached;
    char **deps;        /* its #includes, resolved (until the folder is walked again) */
    int ndeps;
    bool deps_ok;
} Entry;

static struct {
    char *root;
    Entry *e;
    int n, cap;
    char **headers;     /* every .h in the folder, for #include <...> */
    int nheaders, headers_cap;
    bool need_walk, need_stat;
    int walked;

    CFile libc;
    bool libc_ok;

    /* the document being edited */
    const void *key;
    unsigned version;
    char *path;
    CFile cur;
    bool cur_ok;
    unsigned cur_incs;  /* hash of its #include list: index again when it changes */

    const CFile **view; /* what a query sees: the index without the current document */
    int view_cap;
} X;

/* ---- paths ---- */

static char *dup_norm(const char *s, size_t n)
{
    char *p = malloc(n + 1);
    if (!p)
        return NULL;
    for (size_t i = 0; i < n; i++)
        p[i] = s[i] == '\\' ? '/' : s[i];
    p[n] = '\0';
    return p;
}

static int path_cmp(const char *a, const char *b)
{
#ifdef _WIN32
    for (;; a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x)
            return x - y;
    }
#else
    return strcmp(a, b);
#endif
}

static bool ends_with_path(const char *path, const char *tail)
{
    size_t n = strlen(path), m = strlen(tail);
    if (m >= n || path[n - m - 1] != '/')
        return false;
    return path_cmp(path + n - m, tail) == 0;
}

static char *join(const char *dir, const char *name)
{
    size_t a = strlen(dir), b = strlen(name);
    char *p = malloc(a + b + 2);
    if (!p)
        return NULL;
    memcpy(p, dir, a);
    size_t n = a;
    if (n && p[n - 1] != '/')
        p[n++] = '/';
    memcpy(p + n, name, b + 1);
    for (char *c = p; *c; c++) /* "./x.h", "../x.h": keep, the OS resolves them */
        if (*c == '\\')
            *c = '/';
    return p;
}

static size_t common_prefix(const char *a, const char *b)
{
    size_t n = 0;
    while (a[n] && tolower((unsigned char)a[n]) == tolower((unsigned char)b[n]))
        n++;
    return n;
}

static bool has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), m = strlen(ext);
    if (n <= m)
        return false;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)name[n - m + i]) != ext[i])
            return false;
    return true;
}

/* ---- entries ---- */

static void forget_deps(Entry *e)
{
    for (int i = 0; i < e->ndeps; i++)
        free(e->deps[i]);
    free(e->deps);
    e->deps = NULL;
    e->ndeps = 0;
    e->deps_ok = false;
}

static void entry_free(Entry *e)
{
    forget_deps(e);
    free(e->path);
    if (e->parsed)
        cfile_free(&e->cf);
    memset(e, 0, sizeof *e);
}

static Entry *find_entry(const char *path)
{
    for (int i = 0; i < X.n; i++)
        if (path_cmp(X.e[i].path, path) == 0)
            return &X.e[i];
    return NULL;
}

/* Takes ownership of path. */
static Entry *add_entry(char *path)
{
    Entry *e = find_entry(path);
    if (e) {
        free(path);
        return e;
    }
    if (X.n >= MAX_FILES) {
        free(path);
        return NULL;
    }
    if (X.n == X.cap) {
        int nc = X.cap ? X.cap * 2 : 128;
        Entry *v = realloc(X.e, (size_t)nc * sizeof *v);
        if (!v) {
            free(path);
            return NULL;
        }
        X.e = v;
        X.cap = nc;
    }
    e = &X.e[X.n++];
    memset(e, 0, sizeof *e);
    e->path = path;
    e->dirty = true;
    return e;
}

static void parse_entry(Entry *e, size_t *bytes)
{
    if (e->parsed)
        cfile_free(&e->cf);
    e->parsed = false;
    e->dirty = false;
    forget_deps(e);
    e->stamp = plat_file_mtime(e->path);
    char *text;
    size_t len;
    if (plat_read_file(e->path, &text, &len) != FILE_OK)
        return;
    /* as the editor holds it, or the positions wouldn't match: no BOM, LF line ends */
    size_t r = len >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0, w = 0;
    for (; r < len; r++)
        if (text[r] != '\r' || r + 1 >= len || text[r + 1] != '\n')
            text[w++] = text[r];
    len = w;
    if (len <= MAX_FILE_SIZE && *bytes + len <= MAX_BYTES) {
        e->parsed = cparse_file(text, len, &e->cf);
        *bytes += len;
    }
    free(text);
}

/* ---- the folder ---- */

static bool skip_dir(const char *name)
{
    static const char *const names[] = {
        "vendor", "third_party", "thirdparty", "3rdparty", "external", "extern", "deps",
        "node_modules", "build", "out", "bin", "obj", "dist", "target", "CMakeFiles",
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (path_cmp(name, names[i]) == 0)
            return true;
    return false;
}

static void add_header(const char *path)
{
    if (X.nheaders == X.headers_cap) {
        int nc = X.headers_cap ? X.headers_cap * 2 : 256;
        char **v = realloc(X.headers, (size_t)nc * sizeof *v);
        if (!v)
            return;
        X.headers = v;
        X.headers_cap = nc;
    }
    char *p = dup_norm(path, strlen(path));
    if (p)
        X.headers[X.nheaders++] = p;
}

static void walk(const char *dir, int depth, bool seeds)
{
    if (depth > MAX_DEPTH || X.walked > MAX_WALK)
        return;
    DirEntry *ents;
    int n = plat_list_dir(dir, &ents);
    if (n < 0)
        return;
    for (int i = 0; i < n && X.walked <= MAX_WALK; i++) {
        const char *name = ents[i].name;
        if (name[0] == '.')
            continue;
        X.walked++;
        char *path = join(dir, name);
        if (!path)
            continue;
        if (ents[i].is_dir) {
            walk(path, depth + 1, seeds && !skip_dir(name));
            free(path);
            continue;
        }
        bool h = has_ext(name, ".h"), c = has_ext(name, ".c");
        if (h)
            add_header(path);
        if (seeds && (h || c)) {
            Entry *e = add_entry(path);
            if (e)
                e->seed = true;
        } else {
            free(path);
        }
    }
    plat_free_dir(ents, n);
}

/* Where an #include in file `from` points, or NULL. */
static char *resolve(const char *from, const CInclude *inc)
{
    if (!inc->angle) { /* next to the including file */
        const char *slash = strrchr(from, '/');
        if (slash) {
            char *dir = dup_norm(from, (size_t)(slash - from));
            char *p = dir ? join(dir, inc->path) : NULL;
            free(dir);
            if (p && plat_path_exists(p) && !plat_is_dir(p))
                return p;
            free(p);
        }
    }
    /* anywhere in the folder: the match nearest to the including file */
    char tail[512];
    size_t n = strlen(inc->path);
    if (n >= sizeof tail)
        return NULL;
    for (size_t i = 0; i <= n; i++)
        tail[i] = inc->path[i] == '\\' ? '/' : inc->path[i];
    const char *t = tail;
    while (t[0] == '.' && t[1] == '/') /* "./x.h" */
        t += 2;
    const char *best = NULL;
    size_t best_common = 0;
    for (int i = 0; i < X.nheaders; i++) {
        if (!ends_with_path(X.headers[i], t))
            continue;
        size_t c = common_prefix(X.headers[i], from);
        if (!best || c > best_common || (c == best_common && strlen(X.headers[i]) < strlen(best))) {
            best = X.headers[i];
            best_common = c;
        }
    }
    return best ? dup_norm(best, strlen(best)) : NULL;
}

static unsigned incs_hash(const CFile *f)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < f->nincs; i++)
        for (const char *s = f->incs[i].path; *s; s++)
            h = (h ^ (unsigned char)*s) * 16777619u;
    return h ^ (unsigned)f->nincs;
}

/* Brings the index up to date: the folder's files, and what they and the
 * current document include. */
static void refresh(void)
{
    if (X.need_walk) {
        for (int i = 0; i < X.nheaders; i++)
            free(X.headers[i]);
        X.nheaders = 0;
        for (int i = 0; i < X.n; i++) {
            X.e[i].seed = false;
            forget_deps(&X.e[i]); /* headers may have come or gone */
        }
        X.walked = 0;
        if (X.root)
            walk(X.root, 0, true);
    }
    for (int i = 0; i < X.n; i++)
        X.e[i].reached = false;

    /* breadth first from the seeds and the document's includes; the queue is
     * a list of indexes, as X.e may move while it grows */
    int *queue = malloc((size_t)(MAX_FILES + 1) * sizeof *queue);
    if (!queue)
        return;
    int nq = 0;
    for (int i = 0; i < X.n; i++)
        if (X.e[i].seed) {
            X.e[i].reached = true;
            queue[nq++] = i;
        }
    if (X.cur_ok && X.path)
        for (int k = 0; k < X.cur.nincs; k++) {
            char *p = resolve(X.path, &X.cur.incs[k]);
            Entry *e = p ? add_entry(p) : NULL;
            if (e && !e->reached && nq < MAX_FILES) {
                e->reached = true;
                queue[nq++] = (int)(e - X.e);
            }
        }
    size_t bytes = 0;
    for (int qi = 0; qi < nq; qi++) {
        Entry *e = &X.e[queue[qi]];
        if (e->dirty || (X.need_stat && plat_file_mtime(e->path) != e->stamp))
            parse_entry(e, &bytes); /* new, saved or changed on disk */
        if (!e->parsed)
            continue;
        if (!e->deps_ok) {
            e->deps = e->cf.nincs ? calloc((size_t)e->cf.nincs, sizeof *e->deps) : NULL;
            e->ndeps = 0;
            for (int k = 0; k < e->cf.nincs && e->deps; k++) {
                char *p = resolve(e->path, &e->cf.incs[k]);
                if (p)
                    e->deps[e->ndeps++] = p;
            }
            e->deps_ok = true;
        }
        int ei = queue[qi];
        for (int k = 0; k < X.e[ei].ndeps; k++) {
            const char *dep = X.e[ei].deps[k];
            char *p = dup_norm(dep, strlen(dep));
            Entry *f = p ? add_entry(p) : NULL; /* may move X.e */
            if (f && !f->reached && nq < MAX_FILES) {
                f->reached = true;
                queue[nq++] = (int)(f - X.e);
            }
        }
    }
    free(queue);

    /* forget what nothing reaches any more */
    int w = 0;
    for (int i = 0; i < X.n; i++) {
        if (X.e[i].reached)
            X.e[w++] = X.e[i];
        else
            entry_free(&X.e[i]);
    }
    X.n = w;
    X.need_walk = X.need_stat = false;
}

/* ---- the public part ---- */

void cindex_open(const char *root)
{
    cindex_close();
    X.root = root ? dup_norm(root, strlen(root)) : NULL;
    X.need_walk = true;
}

void cindex_close(void)
{
    for (int i = 0; i < X.n; i++)
        entry_free(&X.e[i]);
    free(X.e);
    for (int i = 0; i < X.nheaders; i++)
        free(X.headers[i]);
    free(X.headers);
    free(X.root);
    if (X.libc_ok)
        cfile_free(&X.libc);
    if (X.cur_ok)
        cfile_free(&X.cur);
    free(X.path);
    free(X.view);
    memset(&X, 0, sizeof X);
}

void cindex_rescan(void)
{
    X.need_walk = true;
}

void cindex_check(void)
{
    X.need_stat = true;
}

const char *cindex_path(const CFile *f)
{
    if (f && X.cur_ok && f == &X.cur)
        return X.path;
    for (int i = 0; f && i < X.n; i++)
        if (X.e[i].parsed && f == &X.e[i].cf)
            return X.e[i].path;
    return NULL;
}

void cindex_saved(const char *path)
{
    char *p = dup_norm(path, strlen(path));
    Entry *e = p ? find_entry(p) : NULL;
    if (e)
        e->dirty = true;
    else if (p && (has_ext(p, ".h") || has_ext(p, ".c")))
        X.need_walk = true; /* a new file */
    free(p);
}

bool cindex_sense(const void *key, unsigned version, const char *path, const char *text, size_t len,
                  CSense *out)
{
    if (!X.libc_ok)
        X.libc_ok = cparse_file(g_libc, sizeof g_libc - 1, &X.libc);

    char *np = path ? dup_norm(path, strlen(path)) : NULL;
    bool same_doc = key == X.key && X.path && np && path_cmp(np, X.path) == 0;
    if (!same_doc || version != X.version || !X.cur_ok) {
        if (X.cur_ok)
            cfile_free(&X.cur);
        X.cur_ok = len <= MAX_FILE_SIZE && cparse_file(text, len, &X.cur);
        X.key = key;
        X.version = version;
        free(X.path);
        X.path = np;
        np = NULL;
    }
    free(np);

    unsigned h = X.cur_ok ? incs_hash(&X.cur) : 0;
    bool dirty = false;
    for (int i = 0; i < X.n && !dirty; i++)
        dirty = X.e[i].dirty;
    if (X.need_walk || X.need_stat || dirty || h != X.cur_incs || !same_doc) {
        X.cur_incs = h;
        refresh();
    }

    if (X.view_cap < X.n + 1) {
        const CFile **v = realloc(X.view, (size_t)(X.n + 1) * sizeof *v);
        if (!v)
            return false;
        X.view = v;
        X.view_cap = X.n + 1;
    }
    int nv = 0;
    for (int i = 0; i < X.n; i++)
        if (X.e[i].parsed && !(X.path && path_cmp(X.e[i].path, X.path) == 0))
            X.view[nv++] = &X.e[i].cf;
    if (X.libc_ok)
        X.view[nv++] = &X.libc;

    *out = (CSense){ X.view, nv, X.cur_ok ? &X.cur : NULL, text, len };
    return true;
}

char *cindex_include(const char *from, const char *name, bool angle)
{
    char *f = dup_norm(from, strlen(from));
    CInclude inc = { name, angle };
    char *p = f ? resolve(f, &inc) : NULL;
    free(f);
    return p;
}

#define MAX_INC_DIRS 64

void cindex_include_dirs(void (*fn)(const char *dir, void *ctx), void *ctx)
{
    char *dirs[MAX_INC_DIRS];
    int ndirs = 0;
    bool *seen = calloc((size_t)X.n + 1, sizeof *seen);
    int *queue = malloc(((size_t)X.n + 1) * sizeof *queue);
    if (seen && queue && X.cur_ok && X.path) {
        int nq = 0;
        for (int qi = -1; qi < nq; qi++) { /* -1: the document itself */
            const CFile *f = qi < 0 ? &X.cur : &X.e[queue[qi]].cf;
            const char *from = qi < 0 ? X.path : X.e[queue[qi]].path;
            for (int k = 0; k < f->nincs; k++) {
                char *p = resolve(from, &f->incs[k]);
                if (!p)
                    continue;
                Entry *e = find_entry(p);
                if (e && e->parsed && !seen[e - X.e]) {
                    seen[e - X.e] = true;
                    queue[nq++] = (int)(e - X.e);
                }
                const char *tail = f->incs[k].path;
                while (tail[0] == '.' && tail[1] == '/')
                    tail += 2;
                if (ends_with_path(p, tail) && ndirs < MAX_INC_DIRS) {
                    p[strlen(p) - strlen(tail) - 1] = '\0'; /* the folder "SDL3/SDL.h" starts from */
                    bool have = false;
                    for (int i = 0; i < ndirs && !have; i++)
                        have = path_cmp(dirs[i], p) == 0;
                    if (!have) {
                        fn(p, ctx);
                        dirs[ndirs++] = p;
                        continue;
                    }
                }
                free(p);
            }
        }
    }
    for (int i = 0; i < ndirs; i++)
        free(dirs[i]);
    free(seen);
    free(queue);
}
