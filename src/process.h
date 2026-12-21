/* process.h - run a shell command in the background and read its output.
 *
 * The command runs through the system shell (cmd.exe on Windows, /bin/sh
 * elsewhere), so pipes, && and redirections work. Its standard output and
 * standard error arrive merged in one stream; standard input is empty (a
 * program that reads input sees end-of-file instead of waiting forever).
 * Nothing here blocks: poll proc_read and proc_exited. */
#ifndef CEDIT_PROCESS_H
#define CEDIT_PROCESS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct Proc Proc;

/* Starts cmd in folder cwd. NULL on failure, with the reason in err. */
Proc *proc_start(const char *cmd, const char *cwd, char *err, size_t errlen);

/* Reads output that is ready: returns the number of bytes, 0 if none is ready
 * right now, or -1 when the output has ended. */
long proc_read(Proc *p, char *buf, size_t cap);

/* True once the process has exited; *code gets its exit code. */
bool proc_exited(Proc *p, int *code);

/* Stops the process and everything it started. */
void proc_kill(Proc *p);

/* Stops the process if it still runs, and frees it. */
void proc_free(Proc *p);

/* This program's process id, and whether another process is still running. */
long proc_self_pid(void);
bool proc_pid_alive(long pid);

#endif
