/** @file mock_soloist_launcher.c
 *  @brief Native stand-in for the `soloist` executable used by the integration tests.
 *
 *  spotic must start a real executable (no shell, no script interpreters), and
 *  its PID guard requires the process image to be named "soloist". This tiny
 *  program is copied to `<spotic_dir>/soloist[.exe]` by the tests and runs the
 *  Python mock (tests/mock_soloist.py) with the same arguments:
 *
 *      MOCK_SOLOIST_PYTHON  interpreter to run
 *      MOCK_SOLOIST_SCRIPT  path of mock_soloist.py
 *
 *  It sets MOCK_SOLOIST_EMULATE=1 (the script then behaves like Soloist) and
 *  MOCK_SOLOIST_PID to its own pid, which the mock writes to soloist.pid so that
 *  the pid names *this* process. The Python child dies with the launcher (Job
 *  Object on Windows, PDEATHSIG on Linux), like a single Soloist process would.
 *  Test tooling only: it is never part of the shipped product.
 */

#if !defined(_WIN32) && !defined(__APPLE__)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)

#include <windows.h>

/* Appends `arg` to `line` quoted for CreateProcess (paths and simple flags only). */
static int append_arg(char *line, size_t cap, const char *arg)
{
    const size_t used = strlen(line);
    const size_t need = strlen(arg) + 4U;
    size_t i;
    size_t out;

    if (used + need * 2U >= cap) {
        return -1;
    }
    out = used;
    if (used > 0U) {
        line[out++] = ' ';
    }
    line[out++] = '"';
    for (i = 0U; arg[i] != '\0'; ++i) {
        if (arg[i] == '"') {
            line[out++] = '\\';
        }
        line[out++] = arg[i];
    }
    line[out++] = '"';
    line[out] = '\0';
    return 0;
}

int main(int argc, char **argv)
{
    const char *python = getenv("MOCK_SOLOIST_PYTHON");
    const char *script = getenv("MOCK_SOLOIST_SCRIPT");
    char line[8192];
    char pid_text[32];
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    HANDLE job;
    DWORD code = 1U;
    int i;

    if (python == NULL || script == NULL) {
        fputs("mock soloist launcher: MOCK_SOLOIST_PYTHON / MOCK_SOLOIST_SCRIPT not set\n", stderr);
        return 99;
    }
    line[0] = '\0';
    if (append_arg(line, sizeof(line), python) != 0 || append_arg(line, sizeof(line), script) != 0) {
        return 99;
    }
    for (i = 1; i < argc; ++i) {
        if (append_arg(line, sizeof(line), argv[i]) != 0) {
            return 99;
        }
    }
    (void)snprintf(pid_text, sizeof(pid_text), "%lu", (unsigned long)GetCurrentProcessId());
    (void)SetEnvironmentVariableA("MOCK_SOLOIST_EMULATE", "1");
    (void)SetEnvironmentVariableA("MOCK_SOLOIST_PID", pid_text);

    job = CreateJobObjectA(NULL, NULL);
    memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job == NULL ||
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                (DWORD)sizeof(limits)) == 0) {
        return 99;
    }
    memset(&startup, 0, sizeof(startup));
    startup.cb = (DWORD)sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    memset(&process, 0, sizeof(process));
    if (CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &startup,
                       &process) == 0) {
        fputs("mock soloist launcher: cannot start the Python interpreter\n", stderr);
        return 99;
    }
    if (AssignProcessToJobObject(job, process.hProcess) == 0) {
        (void)TerminateProcess(process.hProcess, 99U);
        return 99;
    }
    (void)ResumeThread(process.hThread);
    (void)WaitForSingleObject(process.hProcess, INFINITE);
    (void)GetExitCodeProcess(process.hProcess, &code);
    return (int)code;
}

#else /* POSIX */

#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif

static volatile sig_atomic_t g_child = 0;

static void forward_signal(int signal_number)
{
    if (g_child > 0) {
        (void)kill((pid_t)g_child, signal_number);
    }
}

int main(int argc, char **argv)
{
    const char *python = getenv("MOCK_SOLOIST_PYTHON");
    const char *script = getenv("MOCK_SOLOIST_SCRIPT");
    char pid_text[32];
    char **child_argv;
    pid_t pid;
    int status = 0;
    int i;

    if (python == NULL || script == NULL) {
        fputs("mock soloist launcher: MOCK_SOLOIST_PYTHON / MOCK_SOLOIST_SCRIPT not set\n", stderr);
        return 99;
    }
    child_argv = (char **)calloc((size_t)argc + 3U, sizeof(char *));
    if (child_argv == NULL) {
        return 99;
    }
    child_argv[0] = (char *)python;
    child_argv[1] = (char *)script;
    for (i = 1; i < argc; ++i) {
        child_argv[i + 1] = argv[i];
    }
    (void)snprintf(pid_text, sizeof(pid_text), "%ld", (long)getpid());
    (void)setenv("MOCK_SOLOIST_EMULATE", "1", 1);
    (void)setenv("MOCK_SOLOIST_PID", pid_text, 1);

    pid = fork();
    if (pid < 0) {
        return 99;
    }
    if (pid == 0) {
#if defined(__linux__)
        (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        execv(python, child_argv);
        _exit(127);
    }
    g_child = (sig_atomic_t)pid;
    (void)signal(SIGTERM, forward_signal);
    (void)signal(SIGINT, forward_signal);
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            break;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

#endif
