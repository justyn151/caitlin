/* process.c - background commands with their output piped back (see process.h).
 *
 * Windows: the shell and everything it starts run in a job object, so stopping
 * a build also stops the make/gcc processes under it. No console window opens.
 * POSIX: the shell gets its own process group, which is stopped as a whole. */
#ifndef _WIN32
#define _XOPEN_SOURCE 700 /* kill(), setpgid() with -std=c11 */
#endif

#include "process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct Proc {
    HANDLE proc, job, out;
    bool eof, done;
    int code;
};

static wchar_t *widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

static void win_error(const char *what, char *err, size_t errlen)
{
    char sys[256] = "";
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, GetLastError(),
                   0, sys, sizeof sys, NULL);
    size_t n = strlen(sys);
    while (n > 0 && (sys[n - 1] == '\n' || sys[n - 1] == '\r' || sys[n - 1] == ' '))
        sys[--n] = '\0';
    snprintf(err, errlen, "%s: %s", what, sys);
}

Proc *proc_start(const char *cmd, const char *cwd, char *err, size_t errlen)
{
    Proc *p = calloc(1, sizeof *p);
    wchar_t *wcmd = widen(cmd), *wcwd = cwd ? widen(cwd) : NULL, *line = NULL;
    HANDLE rd = NULL, wr = NULL, nul = INVALID_HANDLE_VALUE;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    if (!p || !wcmd || (cwd && !wcwd)) {
        snprintf(err, errlen, "Out of memory");
        goto fail;
    }

    /* cmd.exe /s /c "<command>": /s keeps the command's own quotes intact */
    wchar_t shell[MAX_PATH];
    DWORD sn = GetEnvironmentVariableW(L"ComSpec", shell, MAX_PATH);
    if (sn == 0 || sn >= MAX_PATH)
        wcscpy(shell, L"cmd.exe");
    size_t len = wcslen(shell) + wcslen(wcmd) + 32;
    line = malloc(len * sizeof *line);
    if (!line) {
        snprintf(err, errlen, "Out of memory");
        goto fail;
    }
    _snwprintf(line, len, L"\"%ls\" /d /s /c \"%ls\"", shell, wcmd);
    line[len - 1] = 0;

    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        win_error("Could not create a pipe", err, errlen);
        goto fail;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);

    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = wr;

    /* closing the job (proc_free) stops whatever is still running in it */
    p->job = CreateJobObjectW(NULL, NULL);
    if (p->job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        memset(&li, 0, sizeof li);
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(p->job, JobObjectExtendedLimitInformation, &li, sizeof li);
    }

    PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, wcwd,
                        &si, &pi)) {
        win_error("Could not start the command", err, errlen);
        goto fail;
    }
    if (p->job && !AssignProcessToJobObject(p->job, pi.hProcess)) {
        CloseHandle(p->job); /* still works, only Stop can't reach grandchildren */
        p->job = NULL;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    p->proc = pi.hProcess;
    p->out = rd;
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE)
        CloseHandle(nul);
    free(wcmd);
    free(wcwd);
    free(line);
    return p;

fail:
    if (rd)
        CloseHandle(rd);
    if (wr)
        CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE)
        CloseHandle(nul);
    if (p && p->job)
        CloseHandle(p->job);
    free(p);
    free(wcmd);
    free(wcwd);
    free(line);
    return NULL;
}

long proc_read(Proc *p, char *buf, size_t cap)
{
    if (p->eof)
        return -1;
    DWORD avail = 0, got = 0;
    if (!PeekNamedPipe(p->out, NULL, 0, NULL, &avail, NULL)) {
        p->eof = true; /* broken pipe: every writer is gone */
        return -1;
    }
    if (avail == 0)
        return 0;
    if (avail > cap)
        avail = (DWORD)cap;
    if (!ReadFile(p->out, buf, avail, &got, NULL)) {
        p->eof = true;
        return -1;
    }
    return (long)got;
}

bool proc_exited(Proc *p, int *code)
{
    if (!p->done && WaitForSingleObject(p->proc, 0) == WAIT_OBJECT_0) {
        DWORD c = 0;
        GetExitCodeProcess(p->proc, &c);
        p->code = (int)c;
        p->done = true;
    }
    if (p->done && code)
        *code = p->code;
    return p->done;
}

void proc_kill(Proc *p)
{
    if (p->job)
        TerminateJobObject(p->job, 1);
    else
        TerminateProcess(p->proc, 1);
}

void proc_free(Proc *p)
{
    if (!p)
        return;
    if (!proc_exited(p, NULL)) {
        proc_kill(p);
        WaitForSingleObject(p->proc, 2000);
    }
    CloseHandle(p->out);
    CloseHandle(p->proc);
    if (p->job)
        CloseHandle(p->job);
    free(p);
}

long proc_self_pid(void)
{
    return (long)GetCurrentProcessId();
}

bool proc_pid_alive(long pid)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h)
        return GetLastError() == ERROR_ACCESS_DENIED; /* exists, but not ours to look at */
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

#else /* POSIX */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

struct Proc {
    pid_t pid;
    int fd;
    bool eof, done;
    int code;
};

Proc *proc_start(const char *cmd, const char *cwd, char *err, size_t errlen)
{
    Proc *p = calloc(1, sizeof *p);
    int fds[2];
    if (!p) {
        snprintf(err, errlen, "Out of memory");
        return NULL;
    }
    if (pipe(fds) != 0) {
        snprintf(err, errlen, "Could not create a pipe: %s", strerror(errno));
        free(p);
        return NULL;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);

    pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, errlen, "Could not start the command: %s", strerror(errno));
        close(fds[0]);
        close(fds[1]);
        free(p);
        return NULL;
    }
    if (pid == 0) { /* child */
        setpgid(0, 0);
        int in = open("/dev/null", O_RDONLY);
        if (in >= 0)
            dup2(in, 0);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        if (cwd && chdir(cwd) != 0) {
            dprintf(2, "cedit: cannot enter %s: %s\n", cwd, strerror(errno));
            _exit(127);
        }
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        dprintf(2, "cedit: cannot run /bin/sh: %s\n", strerror(errno));
        _exit(127);
    }
    setpgid(pid, pid); /* also here: no race with the child's own call */
    close(fds[1]);
    fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
    p->pid = pid;
    p->fd = fds[0];
    return p;
}

long proc_read(Proc *p, char *buf, size_t cap)
{
    if (p->eof)
        return -1;
    ssize_t n = read(p->fd, buf, cap);
    if (n > 0)
        return (long)n;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 0;
    p->eof = true;
    return -1;
}

bool proc_exited(Proc *p, int *code)
{
    if (!p->done) {
        int st;
        if (waitpid(p->pid, &st, WNOHANG) == p->pid) {
            p->code = WIFEXITED(st) ? WEXITSTATUS(st) : WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1;
            p->done = true;
        }
    }
    if (p->done && code)
        *code = p->code;
    return p->done;
}

void proc_kill(Proc *p)
{
    kill(-p->pid, SIGKILL); /* the whole group: the shell and what it started */
}

void proc_free(Proc *p)
{
    if (!p)
        return;
    if (!proc_exited(p, NULL)) {
        proc_kill(p);
        int st;
        waitpid(p->pid, &st, 0);
    }
    close(p->fd);
    free(p);
}

long proc_self_pid(void)
{
    return (long)getpid();
}

bool proc_pid_alive(long pid)
{
    return pid > 0 && (kill((pid_t)pid, 0) == 0 || errno == EPERM);
}

#endif
