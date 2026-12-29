#include "proclaunch.h"

#ifdef _WIN32

#include <windows.h>
#include <stdlib.h>
#include <string.h>

/* Формирование командной строки Windows */
static char *build_command_line(const char *const argv[])
{
    size_t size = 1;

    for (size_t i = 0; argv[i] != NULL; i++) {
        size += 2 * strlen(argv[i]) + 3;
    }

    char *cmd = malloc(size);

    if (cmd == NULL) {
        return NULL;
    }

    char *out = cmd;

    for (size_t i = 0; argv[i] != NULL; i++) {
        if (i > 0) {
            *out++ = ' ';
        }

        *out++ = '"';

        const char *p = argv[i];

        while (*p != '\0') {
            size_t slashes = 0;

            while (*p == '\\') {
                slashes++;
                p++;
            }

            if (*p == '"') {
                for (size_t j = 0; j < 2 * slashes + 1; j++) {
                    *out++ = '\\';
                }

                *out++ = *p++;
            }
            else if (*p == '\0') {
                for (size_t j = 0; j < 2 * slashes; j++) {
                    *out++ = '\\';
                }
            }
            else {
                for (size_t j = 0; j < slashes; j++) {
                    *out++ = '\\';
                }

                *out++ = *p++;
            }
        }

        *out++ = '"';
    }

    *out = '\0';

    return cmd;
}

/* Запуск дочернего процесса */
int pl_start(const char *const argv[], pl_process *proc)
{
    if (argv == NULL || argv[0] == NULL || proc == NULL) {
        return -1;
    }

    proc->handle = 0;
    proc->pid = 0;

    char *cmd = build_command_line(argv);

    if (cmd == NULL) {
        return -1;
    }

    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};

    si.cb = sizeof(si);

    BOOL result = CreateProcessA(
        NULL,
        cmd,
        NULL,
        NULL,
        FALSE,
        0,
        NULL,
        NULL,
        &si,
        &pi
    );

    free(cmd);

    if (!result) {
        return -1;
    }

    CloseHandle(pi.hThread);

    proc->handle = (intptr_t)pi.hProcess;
    proc->pid = (long)pi.dwProcessId;

    return 0;
}

/* Общая функция ожидания и проверки процесса */
static int wait_process(
    pl_process *proc,
    int *exit_code,
    DWORD timeout
)
{
    if (proc == NULL || exit_code == NULL || proc->handle == 0) {
        return -1;
    }

    HANDLE handle = (HANDLE)proc->handle;

    DWORD result = WaitForSingleObject(handle, timeout);

    if (result == WAIT_TIMEOUT) {
        return 0;
    }

    if (result != WAIT_OBJECT_0) {
        return -1;
    }

    DWORD code;

    if (!GetExitCodeProcess(handle, &code)) {
        return -1;
    }

    *exit_code = (int)code;

    CloseHandle(handle);

    proc->handle = 0;
    proc->pid = 0;

    return 1;
}

/* Ожидание завершения процесса */
int pl_wait(pl_process *proc, int *exit_code)
{
    return wait_process(proc, exit_code, INFINITE) == 1
        ? 0
        : -1;
}

/* Проверка завершения без ожидания */
int pl_poll(pl_process *proc, int *exit_code)
{
    return wait_process(proc, exit_code, 0);
}

#else

#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <stddef.h>

extern char **environ;

/* Запуск дочернего процесса */
int pl_start(const char *const argv[], pl_process *proc)
{
    if (argv == NULL || argv[0] == NULL || proc == NULL) {
        return -1;
    }

    proc->handle = 0;
    proc->pid = 0;

    pid_t pid;

    int result = posix_spawnp(
        &pid,
        argv[0],
        NULL,
        NULL,
        (char *const *)argv,
        environ
    );

    if (result != 0) {
        return -1;
    }

    proc->pid = (long)pid;

    return 0;
}

/* Общая функция ожидания и проверки процесса */
static int wait_process(
    pl_process *proc,
    int *exit_code,
    int options
)
{
    if (proc == NULL || exit_code == NULL || proc->pid <= 0) {
        return -1;
    }

    int status;
    pid_t result;

    do {
        result = waitpid(
            (pid_t)proc->pid,
            &status,
            options
        );
    } while (result == -1 && errno == EINTR);

    if (result == -1) {
        return -1;
    }

    if (result == 0) {
        return 0;
    }

    if (WIFEXITED(status)) {
        *exit_code = WEXITSTATUS(status);
    }
    else if (WIFSIGNALED(status)) {
        *exit_code = 128 + WTERMSIG(status);
    }
    else {
        return 0;
    }

    proc->pid = 0;

    return 1;
}

/* Ожидание завершения процесса */
int pl_wait(pl_process *proc, int *exit_code)
{
    return wait_process(proc, exit_code, 0) == 1
        ? 0
        : -1;
}

/* Проверка завершения без ожидания */
int pl_poll(pl_process *proc, int *exit_code)
{
    return wait_process(proc, exit_code, WNOHANG);
}

#endif