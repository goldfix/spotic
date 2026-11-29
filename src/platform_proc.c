/** @file platform_proc.c
 *  @brief Process, terminal and termination-signal part of the platform layer.
 *
 *  This is the only translation unit allowed to create or signal processes
 *  (see AGENTS.md section 2). Nothing here goes through a shell: executables
 *  are started from an explicit argv[] with CreateProcessA or fork + execvp.
 */

#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700 /* realpath() is an XSI function in glibc's headers */
#endif

#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0602 /* Win8+: nested Job Objects, QueryFullProcessImageName. */
#endif

#include "platform.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)

#include <windows.h>
#include <tlhelp32.h>

#else /* POSIX */

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/prctl.h>
#elif defined(__APPLE__)
#include <libproc.h>
#endif

#endif /* _WIN32 */

/** Upper bound for data piped to a child's stdin (a pipe buffer always holds it). */
#define SPOTIC_EXEC_STDIN_MAX 4096U

/** Largest command line CreateProcess accepts (characters, incl. the terminator). */
#define SPOTIC_WIN_CMDLINE_MAX 32767U

/* ----------------------------------------------------------------- shared */

static bool spotic_ci_contains(const char *haystack, const char *needle)
{
    const size_t needle_len = strlen(needle);
    size_t i;

    if (needle_len == 0U) {
        return false;
    }
    for (i = 0U; haystack[i] != '\0'; ++i) {
        size_t j = 0U;

        while (j < needle_len && haystack[i + j] != '\0' &&
               tolower((unsigned char)haystack[i + j]) == tolower((unsigned char)needle[j])) {
            ++j;
        }
        if (j == needle_len) {
            return true;
        }
    }
    return false;
}

/** Returns the part of `path` after the last '/' or '\\'. */
static const char *spotic_basename(const char *path)
{
    const char *base = path;
    const char *cursor;

    for (cursor = path; *cursor != '\0'; ++cursor) {
        if (*cursor == '/' || *cursor == '\\') {
            base = cursor + 1;
        }
    }
    return base;
}

static bool spotic_argv_valid(const char *const argv[])
{
    return argv != NULL && argv[0] != NULL && argv[0][0] != '\0';
}

/** Appends `len` bytes to a capture buffer, always keeping it null-terminated. */
static void spotic_capture_append(char *capture, size_t cap, size_t *used, const char *data,
                                  size_t len)
{
    size_t room;

    if (capture == NULL || cap == 0U || *used >= cap - 1U) {
        return;
    }
    room = (cap - 1U) - *used;
    if (len > room) {
        len = room;
    }
    memcpy(capture + *used, data, len);
    *used += len;
    capture[*used] = '\0';
}

/* ======================================================================= */
#if defined(_WIN32)
/* ======================================================================= */

/* Quotes argv into one command line following the MSVCRT parsing rules:
 * backslashes are literal except in front of a double quote. */
static char *spotic_win_cmdline(const char *const argv[])
{
    size_t total = 1U;
    size_t index;
    char *line;
    char *out;

    for (index = 0U; argv[index] != NULL; ++index) {
        const size_t len = strlen(argv[index]);

        if (len > SPOTIC_WIN_CMDLINE_MAX) {
            return NULL;
        }
        total += (len * 2U) + 3U; /* worst case: every char escaped + quotes + space */
    }
    line = (char *)malloc(total);
    if (line == NULL) {
        return NULL;
    }
    out = line;
    for (index = 0U; argv[index] != NULL; ++index) {
        const char *arg = argv[index];
        const bool quote = (arg[0] == '\0') || (strpbrk(arg, " \t\n\v\"") != NULL);

        if (index > 0U) {
            *out++ = ' ';
        }
        if (!quote) {
            const size_t len = strlen(arg);

            memcpy(out, arg, len);
            out += len;
            continue;
        }
        *out++ = '"';
        for (;;) {
            size_t backslashes = 0U;
            size_t k;

            while (*arg == '\\') {
                ++backslashes;
                ++arg;
            }
            if (*arg == '\0') {
                for (k = 0U; k < backslashes * 2U; ++k) {
                    *out++ = '\\';
                }
                break;
            }
            if (*arg == '"') {
                for (k = 0U; k < (backslashes * 2U) + 1U; ++k) {
                    *out++ = '\\';
                }
                *out++ = '"';
            } else {
                for (k = 0U; k < backslashes; ++k) {
                    *out++ = '\\';
                }
                *out++ = *arg;
            }
            ++arg;
        }
        *out++ = '"';
    }
    *out = '\0';
    if ((size_t)(out - line) >= SPOTIC_WIN_CMDLINE_MAX) {
        free(line);
        return NULL;
    }
    return line;
}

static HANDLE spotic_win_open_inheritable(const char *path, bool for_write)
{
    SECURITY_ATTRIBUTES attributes;

    attributes.nLength = (DWORD)sizeof(attributes);
    attributes.lpSecurityDescriptor = NULL;
    attributes.bInheritHandle = TRUE;
    return CreateFileA(path, for_write ? GENERIC_WRITE : GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &attributes,
                       for_write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}

static void spotic_win_close(HANDLE *handle)
{
    if (*handle != NULL && *handle != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(*handle);
    }
    *handle = NULL;
}

/* Starts a process that inherits exactly `handles` and nothing else. With a plain
 * bInheritHandles=TRUE the child would also keep every other inheritable handle of
 * this process alive: e.g. the pipe a caller reads our output from, which would then
 * never reach EOF while a long-running daemon is up. */
static BOOL spotic_win_create_process(const char *application, char *cmdline, DWORD flags,
                                      const STARTUPINFOA *startup, HANDLE *handles,
                                      DWORD handle_count, PROCESS_INFORMATION *process)
{
    STARTUPINFOEXA extended;
    SIZE_T list_size = 0U;
    LPPROC_THREAD_ATTRIBUTE_LIST list;
    BOOL created = FALSE;

    (void)InitializeProcThreadAttributeList(NULL, 1U, 0U, &list_size);
    list = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(list_size);
    if (list == NULL) {
        return FALSE;
    }
    if (InitializeProcThreadAttributeList(list, 1U, 0U, &list_size) != 0) {
        if (UpdateProcThreadAttribute(list, 0U, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                      (SIZE_T)handle_count * sizeof(HANDLE), NULL, NULL) != 0) {
            memset(&extended, 0, sizeof(extended));
            extended.StartupInfo = *startup;
            extended.StartupInfo.cb = (DWORD)sizeof(extended);
            extended.lpAttributeList = list;
            created = CreateProcessA(application, cmdline, NULL, NULL, TRUE,
                                     flags | EXTENDED_STARTUPINFO_PRESENT, NULL, NULL,
                                     &extended.StartupInfo, process);
        }
        DeleteProcThreadAttributeList(list);
    }
    free(list);
    return created;
}

int platform_exec_sync(const char *const argv[], const char *stdin_data, uint32_t timeout_ms,
                       int *out_exit_code, char *out_capture, size_t capture_cap)
{
    SECURITY_ATTRIBUTES attributes;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    HANDLE out_read = NULL;
    HANDLE out_write = NULL;
    HANDLE in_read = NULL;
    HANDLE in_write = NULL;
    char *cmdline = NULL;
    size_t used = 0U;
    uint64_t deadline;
    bool exited = false;
    int rc = -1;

    if (!spotic_argv_valid(argv) || out_exit_code == NULL) {
        return -1;
    }
    if (stdin_data != NULL && strlen(stdin_data) > SPOTIC_EXEC_STDIN_MAX) {
        return -1;
    }
    if (out_capture != NULL && capture_cap > 0U) {
        out_capture[0] = '\0';
    }
    memset(&process, 0, sizeof(process));
    cmdline = spotic_win_cmdline(argv);
    if (cmdline == NULL) {
        return -1;
    }

    attributes.nLength = (DWORD)sizeof(attributes);
    attributes.lpSecurityDescriptor = NULL;
    attributes.bInheritHandle = TRUE;
    if (CreatePipe(&out_read, &out_write, &attributes, 65536U) == 0 ||
        CreatePipe(&in_read, &in_write, &attributes, 65536U) == 0) {
        goto cleanup;
    }
    /* The parent's ends must not leak into the child. */
    (void)SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0U);
    (void)SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0U);

    memset(&startup, 0, sizeof(startup));
    startup.cb = (DWORD)sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = in_read;
    startup.hStdOutput = out_write;
    startup.hStdError = out_write;
    {
        HANDLE inherited[2];

        inherited[0] = in_read;
        inherited[1] = out_write;
        if (spotic_win_create_process(argv[0], cmdline, CREATE_NO_WINDOW, &startup, inherited, 2U,
                                      &process) == 0) {
            goto cleanup;
        }
    }
    (void)CloseHandle(process.hThread);
    spotic_win_close(&out_write);
    spotic_win_close(&in_read);

    if (stdin_data != NULL) {
        const size_t len = strlen(stdin_data);
        DWORD written = 0U;

        if (len > 0U) {
            (void)WriteFile(in_write, stdin_data, (DWORD)len, &written, NULL);
        }
    }
    spotic_win_close(&in_write);

    deadline = platform_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        DWORD available = 0U;
        char chunk[512];
        bool drained = false;

        if (PeekNamedPipe(out_read, NULL, 0U, NULL, &available, NULL) != 0 && available > 0U) {
            DWORD got = 0U;
            const DWORD want = (available < (DWORD)sizeof(chunk)) ? available
                                                                  : (DWORD)sizeof(chunk);

            if (ReadFile(out_read, chunk, want, &got, NULL) != 0 && got > 0U) {
                spotic_capture_append(out_capture, capture_cap, &used, chunk, (size_t)got);
            }
            drained = true;
        }
        if (!drained) {
            if (exited) {
                break;
            }
            if (WaitForSingleObject(process.hProcess, 10U) == WAIT_OBJECT_0) {
                exited = true; /* one more pass drains what is left in the pipe */
            }
        }
        if (!exited && platform_now_ms() >= deadline) {
            (void)TerminateProcess(process.hProcess, 1U);
            (void)WaitForSingleObject(process.hProcess, 2000U);
            goto cleanup;
        }
    }
    {
        DWORD code = 0U;

        if (GetExitCodeProcess(process.hProcess, &code) == 0) {
            goto cleanup;
        }
        *out_exit_code = (int)code;
        rc = 0;
    }

cleanup:
    if (process.hProcess != NULL) {
        (void)CloseHandle(process.hProcess);
    }
    spotic_win_close(&out_read);
    spotic_win_close(&out_write);
    spotic_win_close(&in_read);
    spotic_win_close(&in_write);
    free(cmdline);
    return rc;
}

int platform_spawn_child(const char *const argv[], const char *log_path, bool supervised,
                         spotic_child_t *out_child)
{
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    HANDLE log_handle = NULL;
    HANDLE nul_handle = NULL;
    HANDLE job = NULL;
    HANDLE inherited[2];
    char *cmdline = NULL;
    DWORD flags = CREATE_NEW_PROCESS_GROUP;
    BOOL created;
    int rc = -1;

    if (!spotic_argv_valid(argv) || log_path == NULL || out_child == NULL) {
        return -1;
    }
    memset(out_child, 0, sizeof(*out_child));
    out_child->pid = SPOTIC_INVALID_PID;
    memset(&process, 0, sizeof(process));

    cmdline = spotic_win_cmdline(argv);
    log_handle = spotic_win_open_inheritable(log_path, true);
    nul_handle = spotic_win_open_inheritable("NUL", false);
    if (cmdline == NULL || log_handle == INVALID_HANDLE_VALUE || nul_handle == INVALID_HANDLE_VALUE) {
        if (log_handle == INVALID_HANDLE_VALUE) {
            log_handle = NULL;
        }
        if (nul_handle == INVALID_HANDLE_VALUE) {
            nul_handle = NULL;
        }
        goto cleanup;
    }

    if (supervised) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;

        job = CreateJobObjectA(NULL, NULL);
        if (job == NULL) {
            goto cleanup;
        }
        memset(&limits, 0, sizeof(limits));
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                    (DWORD)sizeof(limits)) == 0) {
            goto cleanup;
        }
        /* Suspended until it is inside the job, so it can never escape it. */
        flags |= CREATE_SUSPENDED;
    } else {
        flags |= DETACHED_PROCESS;
    }

    memset(&startup, 0, sizeof(startup));
    startup.cb = (DWORD)sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nul_handle;
    startup.hStdOutput = log_handle;
    startup.hStdError = log_handle;

    /* A daemon must survive the terminal and any job the parent runs in
     * (e.g. a console host that kills its job on close). Breakaway is refused
     * when the job does not allow it; retry without in that case. */
    inherited[0] = nul_handle;
    inherited[1] = log_handle;
    created = FALSE;
    if (!supervised) {
        created = spotic_win_create_process(argv[0], cmdline, flags | CREATE_BREAKAWAY_FROM_JOB,
                                            &startup, inherited, 2U, &process);
    }
    if (created == 0) {
        created = spotic_win_create_process(argv[0], cmdline, flags, &startup, inherited, 2U,
                                            &process);
    }
    if (created == 0) {
        goto cleanup;
    }
    if (supervised) {
        if (AssignProcessToJobObject(job, process.hProcess) == 0) {
            (void)TerminateProcess(process.hProcess, 1U);
            (void)CloseHandle(process.hThread);
            (void)CloseHandle(process.hProcess);
            goto cleanup;
        }
        if (ResumeThread(process.hThread) == (DWORD)-1) {
            (void)TerminateProcess(process.hProcess, 1U);
            (void)CloseHandle(process.hThread);
            (void)CloseHandle(process.hProcess);
            goto cleanup;
        }
    }
    (void)CloseHandle(process.hThread);
    out_child->pid = process.dwProcessId;
    out_child->process_handle = process.hProcess;
    out_child->job_handle = job;
    job = NULL; /* now owned by out_child */
    rc = 0;

cleanup:
    spotic_win_close(&job);
    spotic_win_close(&log_handle);
    spotic_win_close(&nul_handle);
    free(cmdline);
    return rc;
}

/* Soloist starts helper copies of itself (e.g. its crashpad handler). TerminateProcess
 * does not reach them and, while they wind down after the parent is gone, they look like
 * orphans to `soloist-stop`: they are stopped first, as part of the daemon. Parent ids are
 * reused on Windows, so only processes created after the parent and running the very same
 * image count as its helpers. */
static void spotic_win_stop_helpers(HANDLE parent, DWORD parent_pid)
{
    char parent_image[1024];
    DWORD parent_size = (DWORD)sizeof(parent_image);
    FILETIME parent_created;
    FILETIME unused_exit;
    FILETIME unused_kernel;
    FILETIME unused_user;
    PROCESSENTRY32 entry;
    HANDLE snapshot;
    BOOL more;

    if (QueryFullProcessImageNameA(parent, 0U, parent_image, &parent_size) == 0 ||
        GetProcessTimes(parent, &parent_created, &unused_exit, &unused_kernel, &unused_user) == 0) {
        return;
    }
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0U);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return;
    }
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = (DWORD)sizeof(entry);
    for (more = Process32First(snapshot, &entry); more != 0; more = Process32Next(snapshot, &entry)) {
        char image[1024];
        DWORD size = (DWORD)sizeof(image);
        FILETIME created;
        HANDLE helper;

        if (entry.th32ParentProcessID != parent_pid || entry.th32ProcessID == parent_pid) {
            continue;
        }
        helper = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE,
                             FALSE, entry.th32ProcessID);
        if (helper == NULL) {
            continue;
        }
        if (GetProcessTimes(helper, &created, &unused_exit, &unused_kernel, &unused_user) != 0 &&
            CompareFileTime(&created, &parent_created) >= 0 &&
            QueryFullProcessImageNameA(helper, 0U, image, &size) != 0 &&
            _stricmp(image, parent_image) == 0) {
            (void)TerminateProcess(helper, 1U);
            (void)WaitForSingleObject(helper, 2000U);
        }
        (void)CloseHandle(helper);
    }
    (void)CloseHandle(snapshot);
}

int platform_child_poll(spotic_child_t *child, int *out_exit_code)
{
    DWORD code = 0U;

    if (child == NULL || out_exit_code == NULL || child->process_handle == NULL) {
        return -1;
    }
    if (WaitForSingleObject(child->process_handle, 0U) == WAIT_TIMEOUT) {
        return 0;
    }
    if (GetExitCodeProcess(child->process_handle, &code) == 0) {
        return -1;
    }
    *out_exit_code = (int)code;
    spotic_win_close(&child->process_handle);
    child->pid = SPOTIC_INVALID_PID;
    return 1;
}

void platform_child_detach(spotic_child_t *child)
{
    if (child == NULL) {
        return;
    }
    spotic_win_close(&child->process_handle);
    spotic_win_close(&child->job_handle);
    child->pid = SPOTIC_INVALID_PID;
}

void platform_child_terminate_and_close(spotic_child_t *child, uint32_t grace_ms)
{
    if (child == NULL) {
        return;
    }
    if (child->process_handle != NULL) {
        bool exited = false;

        /* Supervised children share our console and own a process group: ask
         * them to stop with Ctrl+Break first. Fails harmlessly without a console. */
        if (child->job_handle != NULL && grace_ms > 0U &&
            GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, child->pid) != 0) {
            exited = (WaitForSingleObject(child->process_handle, grace_ms) == WAIT_OBJECT_0);
        }
        if (!exited) {
            spotic_win_stop_helpers(child->process_handle, child->pid);
            (void)TerminateProcess(child->process_handle, 1U);
            (void)WaitForSingleObject(child->process_handle, 2000U);
        }
    }
    /* Closing the job also kills any helper process Soloist left behind. */
    platform_child_detach(child);
}

bool platform_pid_is_soloist(spotic_pid_t pid, const char *expected_name)
{
    HANDLE process;
    char image[1024];
    DWORD size = (DWORD)sizeof(image);
    bool match = false;

    if (pid == SPOTIC_INVALID_PID || expected_name == NULL || expected_name[0] == '\0') {
        return false;
    }
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (process == NULL) {
        return false;
    }
    if (WaitForSingleObject(process, 0U) == WAIT_TIMEOUT &&
        QueryFullProcessImageNameA(process, 0U, image, &size) != 0) {
        match = spotic_ci_contains(spotic_basename(image), expected_name);
    }
    (void)CloseHandle(process);
    return match;
}

int platform_pid_stop(spotic_pid_t pid, uint32_t grace_ms)
{
    HANDLE process;
    int rc = -1;

    if (pid == SPOTIC_INVALID_PID) {
        return -1;
    }
    /* A detached daemon has no console, so no graceful signal can reach it. */
    process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                          FALSE, pid);
    if (process == NULL) {
        return -1;
    }
    spotic_win_stop_helpers(process, pid);
    if (TerminateProcess(process, 1U) != 0 &&
        WaitForSingleObject(process, (grace_ms > 0U) ? grace_ms : 1000U) == WAIT_OBJECT_0) {
        rc = 0;
    }
    (void)CloseHandle(process);
    return rc;
}

/* Resolves `path` to its final, canonical form: junctions, symlinks, 8.3 names and
 * subst/drive aliases are followed (the OS reports a process image by its real path).
 * Returns false when the file cannot be opened. */
static bool spotic_win_canonical_path(const char *path, char *out, size_t cap)
{
    HANDLE file = CreateFileA(path, 0U, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD len;
    const char *start = out;

    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    len = GetFinalPathNameByHandleA(file, out, (DWORD)cap, VOLUME_NAME_DOS);
    (void)CloseHandle(file);
    if (len == 0U || len >= (DWORD)cap) {
        return false;
    }
    /* Strip the extended-length prefix: "\\\\?\\C:\\x" -> "C:\\x". */
    if (strncmp(start, "\\\\?\\UNC\\", 8U) == 0) {
        out[0] = '\\';
        memmove(out + 1, out + 7, strlen(out + 7) + 1U);
    } else if (strncmp(start, "\\\\?\\", 4U) == 0) {
        memmove(out, out + 4, strlen(out + 4) + 1U);
    }
    return true;
}

bool platform_same_file_path(const char *path_a, const char *path_b)
{
    char canonical_a[1024];
    char canonical_b[1024];

    if (path_a == NULL || path_b == NULL || path_a[0] == '\0' || path_b[0] == '\0') {
        return false;
    }
    if (!spotic_win_canonical_path(path_a, canonical_a, sizeof(canonical_a)) ||
        !spotic_win_canonical_path(path_b, canonical_b, sizeof(canonical_b))) {
        return false;
    }
    return _stricmp(canonical_a, canonical_b) == 0;
}

int platform_list_processes(const char *name_part, platform_process_visit_fn fn, void *ctx)
{
    HANDLE snapshot;
    PROCESSENTRY32 entry;
    const DWORD self = GetCurrentProcessId();
    BOOL more;

    if (name_part == NULL || name_part[0] == '\0' || fn == NULL) {
        return -1;
    }
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0U);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return -1;
    }
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = (DWORD)sizeof(entry);
    for (more = Process32First(snapshot, &entry); more != 0; more = Process32Next(snapshot, &entry)) {
        char image[1024];
        DWORD size = (DWORD)sizeof(image);
        HANDLE process;

        if (entry.th32ProcessID == self || !spotic_ci_contains(entry.szExeFile, name_part)) {
            continue;
        }
        image[0] = '\0';
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE,
                              entry.th32ProcessID);
        if (process != NULL) {
            /* Terminated but not yet released (e.g. a helper of a daemon just stopped):
             * already gone, and its image name can no longer be queried. */
            const bool exiting = (WaitForSingleObject(process, 0U) == WAIT_OBJECT_0);

            if (exiting || QueryFullProcessImageNameA(process, 0U, image, &size) == 0) {
                image[0] = '\0';
            }
            (void)CloseHandle(process);
            if (exiting) {
                continue;
            }
        }
        if (fn(entry.th32ProcessID, image, ctx) != 0) {
            break;
        }
    }
    (void)CloseHandle(snapshot);
    return 0;
}

/* ---- terminal input -------------------------------------------------- */

static HANDLE g_secret_input = NULL;
static DWORD g_secret_mode = 0U;

/* Restores the console mode when Ctrl+C / console close interrupts the prompt;
 * returns FALSE so the default handler still ends the process. */
static BOOL WINAPI spotic_restore_echo_handler(DWORD type)
{
    (void)type;
    if (g_secret_input != NULL) {
        (void)SetConsoleMode(g_secret_input, g_secret_mode);
    }
    return FALSE;
}

int platform_read_secret_line(char *out_buf, size_t out_cap, bool force_stdin)
{
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0U;
    bool hidden = false;
    size_t len = 0U;
    int rc = -1;

    if (out_buf == NULL || out_cap < 2U) {
        return -1;
    }
    out_buf[0] = '\0';
    if (input == NULL || input == INVALID_HANDLE_VALUE) {
        return -1;
    }
    if (!force_stdin && GetConsoleMode(input, &mode) != 0) {
        g_secret_input = input;
        g_secret_mode = mode;
        (void)SetConsoleCtrlHandler(spotic_restore_echo_handler, TRUE);
        hidden = (SetConsoleMode(input, mode & ~(DWORD)ENABLE_ECHO_INPUT) != 0);
        if (!hidden) {
            goto cleanup; /* refuse to read a secret that would be echoed */
        }
    }

    for (;;) {
        char c = '\0';
        DWORD got = 0U;

        if (ReadFile(input, &c, 1U, &got, NULL) == 0 || got == 0U) {
            rc = (len > 0U) ? 0 : -1; /* EOF: accept a final line without newline */
            break;
        }
        if (c == '\n') {
            rc = 0;
            break;
        }
        if (len + 1U >= out_cap) {
            rc = -1; /* too long: the caller wipes what was stored */
            break;
        }
        out_buf[len++] = c;
        out_buf[len] = '\0';
    }
    while (len > 0U && out_buf[len - 1U] == '\r') {
        out_buf[--len] = '\0';
    }

cleanup:
    if (g_secret_input != NULL) {
        (void)SetConsoleMode(g_secret_input, g_secret_mode);
        (void)SetConsoleCtrlHandler(spotic_restore_echo_handler, FALSE);
        g_secret_input = NULL;
        if (hidden) {
            fputs("\n", stdout); /* the Enter key was not echoed */
            (void)fflush(stdout);
        }
    }
    return rc;
}

/* ---- termination requests -------------------------------------------- */

static volatile LONG g_stop_requested = 0;
static volatile LONG g_cleanup_done = 0;

static BOOL WINAPI spotic_stop_handler(DWORD type)
{
    switch (type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
        (void)InterlockedExchange(&g_stop_requested, 1);
        return TRUE;
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT: {
        unsigned waited = 0U;

        (void)InterlockedExchange(&g_stop_requested, 1);
        /* Windows kills the process the moment this handler returns (and after
         * ~5 s regardless): give the main thread time to stop the child. */
        while (g_cleanup_done == 0 && waited < 4000U) {
            Sleep(20U);
            waited += 20U;
        }
        return TRUE;
    }
    default:
        return FALSE;
    }
}

int platform_stop_signals_install(void)
{
    return (SetConsoleCtrlHandler(spotic_stop_handler, TRUE) != 0) ? 0 : -1;
}

bool platform_stop_requested(void)
{
    return g_stop_requested != 0;
}

void platform_request_stop(void)
{
    (void)InterlockedExchange(&g_stop_requested, 1);
}

void platform_stop_signals_done(void)
{
    (void)InterlockedExchange(&g_cleanup_done, 1);
}

/* ======================================================================= */
#else /* POSIX */
/* ======================================================================= */

/** Marks a descriptor close-on-exec so it never leaks into a child program. */
static int spotic_set_cloexec(int fd)
{
    const int flags = fcntl(fd, F_GETFD);

    return (flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0) ? 0 : -1;
}

static void spotic_close_fd(int *fd)
{
    if (*fd >= 0) {
        (void)close(*fd);
    }
    *fd = -1;
}

/** Decodes a waitpid() status into the exit code convention of this API. */
static int spotic_decode_status(int status)
{
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return -1;
}

/* Reports the outcome of exec through a close-on-exec pipe: EOF means the exec
 * succeeded, data holds errno. Returns 0 when the program was started. */
static int spotic_wait_exec_result(int report_fd)
{
    int child_errno = 0;
    ssize_t got;

    do {
        got = read(report_fd, &child_errno, sizeof(child_errno));
    } while (got < 0 && errno == EINTR);
    return (got == 0) ? 0 : -1;
}

int platform_exec_sync(const char *const argv[], const char *stdin_data, uint32_t timeout_ms,
                       int *out_exit_code, char *out_capture, size_t capture_cap)
{
    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int report_pipe[2] = {-1, -1};
    struct sigaction ignore_pipe;
    struct sigaction previous_pipe;
    size_t used = 0U;
    uint64_t deadline;
    pid_t pid;
    int status = 0;
    bool eof = false;
    bool reaped = false;
    int rc = -1;

    if (!spotic_argv_valid(argv) || out_exit_code == NULL) {
        return -1;
    }
    if (stdin_data != NULL && strlen(stdin_data) > SPOTIC_EXEC_STDIN_MAX) {
        return -1;
    }
    if (out_capture != NULL && capture_cap > 0U) {
        out_capture[0] = '\0';
    }
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0 || pipe(report_pipe) != 0) {
        goto cleanup_pipes;
    }
    (void)spotic_set_cloexec(in_pipe[1]);
    (void)spotic_set_cloexec(out_pipe[0]);
    (void)spotic_set_cloexec(report_pipe[0]);
    (void)spotic_set_cloexec(report_pipe[1]);

    /* A child that exits without reading stdin must not kill us with SIGPIPE. */
    memset(&ignore_pipe, 0, sizeof(ignore_pipe));
    ignore_pipe.sa_handler = SIG_IGN;
    (void)sigemptyset(&ignore_pipe.sa_mask);
    (void)sigaction(SIGPIPE, &ignore_pipe, &previous_pipe);

    pid = fork();
    if (pid < 0) {
        (void)sigaction(SIGPIPE, &previous_pipe, NULL);
        goto cleanup_pipes;
    }
    if (pid == 0) {
        /* Child: only async-signal-safe calls from here to exec. */
        int saved_errno;
        ssize_t report_result;

        (void)sigaction(SIGPIPE, &previous_pipe, NULL);
        if (dup2(in_pipe[0], STDIN_FILENO) < 0 || dup2(out_pipe[1], STDOUT_FILENO) < 0 ||
            dup2(out_pipe[1], STDERR_FILENO) < 0) {
            _exit(127);
        }
        (void)close(in_pipe[0]);
        (void)close(in_pipe[1]);
        (void)close(out_pipe[0]);
        (void)close(out_pipe[1]);
        (void)execvp(argv[0], (char *const *)argv);
        saved_errno = errno;
        report_result = write(report_pipe[1], &saved_errno, sizeof(saved_errno));
        (void)report_result; /* nothing more can be done; the parent sees EOF/short read */
        _exit(127);
    }

    spotic_close_fd(&in_pipe[0]);
    spotic_close_fd(&out_pipe[1]);
    spotic_close_fd(&report_pipe[1]);
    if (spotic_wait_exec_result(report_pipe[0]) != 0) {
        (void)waitpid(pid, &status, 0);
        (void)sigaction(SIGPIPE, &previous_pipe, NULL);
        goto cleanup_pipes;
    }

    if (stdin_data != NULL) {
        const size_t len = strlen(stdin_data);
        size_t sent = 0U;

        while (sent < len) {
            const ssize_t n = write(in_pipe[1], stdin_data + sent, len - sent);

            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                break; /* child closed its stdin early; not an error by itself */
            }
            sent += (size_t)n;
        }
    }
    spotic_close_fd(&in_pipe[1]);

    deadline = platform_now_ms() + (uint64_t)timeout_ms;
    while (!reaped) {
        pid_t done;

        if (!eof) {
            struct pollfd pfd;

            pfd.fd = out_pipe[0];
            pfd.events = POLLIN;
            pfd.revents = 0;
            if (poll(&pfd, 1, 10) > 0) {
                char chunk[512];
                const ssize_t n = read(out_pipe[0], chunk, sizeof(chunk));

                if (n > 0) {
                    spotic_capture_append(out_capture, capture_cap, &used, chunk, (size_t)n);
                } else if (n == 0 || errno != EINTR) {
                    eof = true;
                }
            }
        } else {
            platform_sleep_ms(5U);
        }
        done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            reaped = true;
        } else if (done < 0 && errno != EINTR) {
            break;
        }
        if (!reaped && platform_now_ms() >= deadline) {
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &status, 0);
            (void)sigaction(SIGPIPE, &previous_pipe, NULL);
            goto cleanup_pipes;
        }
    }
    (void)sigaction(SIGPIPE, &previous_pipe, NULL);
    if (!reaped) {
        goto cleanup_pipes;
    }
    /* Drain whatever the exited child left in the pipe. */
    while (!eof) {
        char chunk[512];
        const ssize_t n = read(out_pipe[0], chunk, sizeof(chunk));

        if (n > 0) {
            spotic_capture_append(out_capture, capture_cap, &used, chunk, (size_t)n);
        } else if (n == 0 || errno != EINTR) {
            eof = true;
        }
    }
    *out_exit_code = spotic_decode_status(status);
    rc = 0;

cleanup_pipes:
    spotic_close_fd(&in_pipe[0]);
    spotic_close_fd(&in_pipe[1]);
    spotic_close_fd(&out_pipe[0]);
    spotic_close_fd(&out_pipe[1]);
    spotic_close_fd(&report_pipe[0]);
    spotic_close_fd(&report_pipe[1]);
    return rc;
}

int platform_spawn_child(const char *const argv[], const char *log_path, bool supervised,
                         spotic_child_t *out_child)
{
    int log_fd = -1;
    int null_fd = -1;
    int report_pipe[2] = {-1, -1};
    const pid_t parent = getpid();
    pid_t pid;
    int rc = -1;

    if (!spotic_argv_valid(argv) || log_path == NULL || out_child == NULL) {
        return -1;
    }
    out_child->pid = SPOTIC_INVALID_PID;

    log_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    null_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (log_fd < 0 || null_fd < 0 || pipe(report_pipe) != 0) {
        goto cleanup;
    }
    (void)spotic_set_cloexec(report_pipe[0]);
    (void)spotic_set_cloexec(report_pipe[1]);

    pid = fork();
    if (pid < 0) {
        goto cleanup;
    }
    if (pid == 0) {
        int saved_errno;
        ssize_t report_result;

        if (supervised) {
            /* Own process group: a terminal Ctrl+C reaches spotic only, which
             * then stops the child in an orderly way. */
            (void)setpgid(0, 0);
#if defined(__linux__)
            /* The kernel kills Soloist if spotic dies unexpectedly (SIGKILL).
             * The getppid() check closes the race with a parent that exited
             * between fork() and prctl(). */
            (void)prctl(PR_SET_PDEATHSIG, SIGKILL);
            if (getppid() != parent) {
                _exit(1);
            }
#endif
        } else {
            (void)setsid(); /* survive terminal hang-up; also a group leader */
        }
        if (dup2(null_fd, STDIN_FILENO) < 0 || dup2(log_fd, STDOUT_FILENO) < 0 ||
            dup2(log_fd, STDERR_FILENO) < 0) {
            _exit(127);
        }
        (void)execvp(argv[0], (char *const *)argv);
        saved_errno = errno;
        report_result = write(report_pipe[1], &saved_errno, sizeof(saved_errno));
        (void)report_result; /* nothing more can be done; the parent sees EOF/short read */
        _exit(127);
    }
    (void)parent;

    spotic_close_fd(&report_pipe[1]);
    if (spotic_wait_exec_result(report_pipe[0]) != 0) {
        int status = 0;

        (void)waitpid(pid, &status, 0);
        goto cleanup;
    }
    out_child->pid = pid;
    rc = 0;

cleanup:
    spotic_close_fd(&log_fd);
    spotic_close_fd(&null_fd);
    spotic_close_fd(&report_pipe[0]);
    spotic_close_fd(&report_pipe[1]);
    return rc;
}

int platform_child_poll(spotic_child_t *child, int *out_exit_code)
{
    int status = 0;
    pid_t done;

    if (child == NULL || out_exit_code == NULL || child->pid == SPOTIC_INVALID_PID) {
        return -1;
    }
    do {
        done = waitpid(child->pid, &status, WNOHANG);
    } while (done < 0 && errno == EINTR);
    if (done == 0) {
        return 0;
    }
    if (done != child->pid) {
        return -1;
    }
    *out_exit_code = spotic_decode_status(status);
    child->pid = SPOTIC_INVALID_PID; /* reaped: the pid may be reused from now on */
    return 1;
}

void platform_child_detach(spotic_child_t *child)
{
    if (child != NULL) {
        child->pid = SPOTIC_INVALID_PID;
    }
}

/* Children are group leaders (setsid / setpgid), so signalling the negative pid
 * also reaches helper processes Soloist may have started. */
static void spotic_signal_child_group(pid_t pid, int signal_number)
{
    if (kill(-pid, signal_number) != 0) {
        (void)kill(pid, signal_number);
    }
}

void platform_child_terminate_and_close(spotic_child_t *child, uint32_t grace_ms)
{
    uint64_t deadline;
    bool reaped = false;

    if (child == NULL || child->pid == SPOTIC_INVALID_PID) {
        return;
    }
    if (grace_ms > 0U) {
        spotic_signal_child_group(child->pid, SIGTERM);
        deadline = platform_now_ms() + (uint64_t)grace_ms;
        while (!reaped) {
            int status = 0;
            const pid_t done = waitpid(child->pid, &status, WNOHANG);

            if (done == child->pid || (done < 0 && errno != EINTR)) {
                reaped = true;
            } else if (platform_now_ms() >= deadline) {
                break;
            } else {
                platform_sleep_ms(25U);
            }
        }
    }
    if (!reaped) {
        int status = 0;

        spotic_signal_child_group(child->pid, SIGKILL);
        while (waitpid(child->pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
    child->pid = SPOTIC_INVALID_PID;
}

/* kill(pid, 0) succeeds for zombies too; on Linux read the state from /proc so
 * an unreaped daemon (no init to reap it, e.g. in a container) counts as gone. */
static bool spotic_pid_alive(pid_t pid)
{
    if (pid <= 0) {
        return false;
    }
    if (kill(pid, 0) != 0 && errno != EPERM) {
        return false;
    }
#if defined(__linux__)
    {
        char path[64];
        char text[256];
        FILE *stat_file;
        size_t got;
        const char *state;

        (void)snprintf(path, sizeof(path), "/proc/%ld/stat", (long)pid);
        stat_file = fopen(path, "r");
        if (stat_file == NULL) {
            return true;
        }
        got = fread(text, 1U, sizeof(text) - 1U, stat_file);
        (void)fclose(stat_file);
        text[got] = '\0';
        /* Format: "pid (comm) S ..." and comm may contain ')' or spaces. */
        state = strrchr(text, ')');
        if (state != NULL && state[1] == ' ' && state[2] == 'Z') {
            return false;
        }
    }
#endif
    return true;
}

bool platform_pid_is_soloist(spotic_pid_t pid, const char *expected_name)
{
    char image[1024];

    if (pid <= 0 || expected_name == NULL || expected_name[0] == '\0' || !spotic_pid_alive(pid)) {
        return false;
    }
    image[0] = '\0';
#if defined(__linux__)
    {
        char path[64];
        ssize_t got;

        (void)snprintf(path, sizeof(path), "/proc/%ld/exe", (long)pid);
        got = readlink(path, image, sizeof(image) - 1U);
        if (got > 0) {
            image[got] = '\0';
        } else {
            FILE *comm;

            /* exe is unreadable for other users' processes; comm still names it. */
            (void)snprintf(path, sizeof(path), "/proc/%ld/comm", (long)pid);
            comm = fopen(path, "r");
            if (comm == NULL) {
                return false;
            }
            got = (ssize_t)fread(image, 1U, sizeof(image) - 1U, comm);
            (void)fclose(comm);
            image[(got > 0) ? got : 0] = '\0';
        }
    }
#elif defined(__APPLE__)
    if (proc_pidpath(pid, image, (uint32_t)sizeof(image)) <= 0) {
        return false;
    }
#else
    return false; /* no portable way to read the image name: refuse to signal */
#endif
    return spotic_ci_contains(spotic_basename(image), expected_name);
}

int platform_pid_stop(spotic_pid_t pid, uint32_t grace_ms)
{
    uint64_t deadline;
    bool group;
    pid_t target;

    if (pid <= 0) {
        return -1;
    }
    /* A daemon started by spotic leads its own session/process group, which also holds the
     * helper processes Soloist forks (e.g. its crash handler): signal and wait for all of
     * them, so none is left behind looking like an orphan. */
    group = (getpgid(pid) == pid);
    target = group ? -pid : pid;
    if (kill(target, SIGTERM) != 0) {
        return spotic_pid_alive(pid) ? -1 : 0;
    }
    deadline = platform_now_ms() + (uint64_t)grace_ms;
    while (spotic_pid_alive(pid)) {
        if (platform_now_ms() >= deadline) {
            (void)kill(target, SIGKILL);
            deadline = platform_now_ms() + 2000U;
            while (spotic_pid_alive(pid)) {
                if (platform_now_ms() >= deadline) {
                    return -1;
                }
                platform_sleep_ms(25U);
            }
            break;
        }
        platform_sleep_ms(25U);
    }
    if (group) {
        deadline = platform_now_ms() + 1000U;
        while (kill(-pid, 0) == 0 && platform_now_ms() < deadline) {
            platform_sleep_ms(25U);
        }
        (void)kill(-pid, SIGKILL); /* helpers that ignored SIGTERM; ESRCH when none is left */
    }
    return 0;
}

bool platform_same_file_path(const char *path_a, const char *path_b)
{
    char *real_a;
    char *real_b;
    bool same = false;

    if (path_a == NULL || path_b == NULL || path_a[0] == '\0' || path_b[0] == '\0') {
        return false;
    }
    real_a = realpath(path_a, NULL);
    real_b = realpath(path_b, NULL);
    if (real_a != NULL && real_b != NULL) {
        same = (strcmp(real_a, real_b) == 0);
    }
    free(real_a);
    free(real_b);
    return same;
}

/* Visits one candidate process; shared by the Linux and macOS enumerations. */
static int spotic_visit_candidate(pid_t pid, char *image, const char *name_part,
                                  platform_process_visit_fn fn, void *ctx)
{
    static const char deleted_suffix[] = " (deleted)";
    const size_t len = strlen(image);

    /* Linux appends this to the exe link of a replaced binary: the path is still ours. */
    if (len > sizeof(deleted_suffix) - 1U &&
        strcmp(image + len - (sizeof(deleted_suffix) - 1U), deleted_suffix) == 0) {
        image[len - (sizeof(deleted_suffix) - 1U)] = '\0';
    }
    if (!spotic_ci_contains(spotic_basename(image), name_part)) {
        return 0;
    }
    return fn(pid, image, ctx);
}

int platform_list_processes(const char *name_part, platform_process_visit_fn fn, void *ctx)
{
    if (name_part == NULL || name_part[0] == '\0' || fn == NULL) {
        return -1;
    }
#if defined(__linux__)
    {
        DIR *proc = opendir("/proc");
        struct dirent *entry;

        if (proc == NULL) {
            return -1;
        }
        while ((entry = readdir(proc)) != NULL) {
            char path[64];
            char image[1024];
            unsigned long value = 0UL;
            ssize_t got;
            pid_t pid;
            size_t i;
            bool numeric = (entry->d_name[0] != '\0');

            for (i = 0U; numeric && entry->d_name[i] != '\0'; ++i) {
                numeric = (entry->d_name[i] >= '0' && entry->d_name[i] <= '9');
            }
            if (!numeric || strlen(entry->d_name) > 9U) {
                continue;
            }
            value = strtoul(entry->d_name, NULL, 10);
            pid = (pid_t)value;
            if (pid <= 0 || pid == getpid() || !spotic_pid_alive(pid)) {
                continue;
            }
            (void)snprintf(path, sizeof(path), "/proc/%ld/exe", (long)pid);
            got = readlink(path, image, sizeof(image) - 1U);
            if (got > 0) {
                image[got] = '\0';
            } else {
                /* Not readable (other user): comm still names it, the path stays unknown. */
                FILE *comm;

                (void)snprintf(path, sizeof(path), "/proc/%ld/comm", (long)pid);
                comm = fopen(path, "r");
                if (comm == NULL) {
                    continue;
                }
                got = (ssize_t)fread(image, 1U, sizeof(image) - 1U, comm);
                (void)fclose(comm);
                image[(got > 0) ? got : 0] = '\0';
                image[strcspn(image, "\n")] = '\0';
                if (!spotic_ci_contains(image, name_part)) {
                    continue;
                }
                image[0] = '\0'; /* comm is a name, not a path */
                if (fn(pid, image, ctx) != 0) {
                    break;
                }
                continue;
            }
            if (spotic_visit_candidate(pid, image, name_part, fn, ctx) != 0) {
                break;
            }
        }
        (void)closedir(proc);
        return 0;
    }
#elif defined(__APPLE__)
    {
        int bytes = proc_listpids(PROC_ALL_PIDS, 0U, NULL, 0);
        pid_t *pids;
        int count;
        int i;

        if (bytes <= 0) {
            return -1;
        }
        pids = (pid_t *)malloc((size_t)bytes + (16U * sizeof(pid_t)));
        if (pids == NULL) {
            return -1;
        }
        bytes = proc_listpids(PROC_ALL_PIDS, 0U, pids, bytes);
        count = (bytes > 0) ? (bytes / (int)sizeof(pid_t)) : 0;
        for (i = 0; i < count; ++i) {
            char image[1024];

            if (pids[i] <= 0 || pids[i] == getpid() ||
                proc_pidpath(pids[i], image, (uint32_t)sizeof(image)) <= 0) {
                continue;
            }
            if (spotic_visit_candidate(pids[i], image, name_part, fn, ctx) != 0) {
                break;
            }
        }
        free(pids);
        return 0;
    }
#else
    (void)ctx;
    return -1;
#endif
}

/* ---- terminal input -------------------------------------------------- */

static struct termios g_saved_termios;

/* Async-signal-safe: restore the terminal, then die from the same signal. */
static void spotic_restore_termios_handler(int signal_number)
{
    (void)tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_termios);
    (void)signal(signal_number, SIG_DFL);
    (void)raise(signal_number);
}

int platform_read_secret_line(char *out_buf, size_t out_cap, bool force_stdin)
{
    static const int guarded_signals[] = {SIGINT, SIGTERM, SIGHUP};
    struct sigaction previous[3];
    struct termios hidden_mode;
    bool hidden = false;
    size_t len = 0U;
    size_t i;
    int rc = -1;

    if (out_buf == NULL || out_cap < 2U) {
        return -1;
    }
    out_buf[0] = '\0';

    if (!force_stdin && isatty(STDIN_FILENO) != 0) {
        struct sigaction action;

        if (tcgetattr(STDIN_FILENO, &g_saved_termios) != 0) {
            return -1;
        }
        memset(&action, 0, sizeof(action));
        action.sa_handler = spotic_restore_termios_handler;
        (void)sigemptyset(&action.sa_mask);
        for (i = 0U; i < 3U; ++i) {
            (void)sigaction(guarded_signals[i], &action, &previous[i]);
        }
        hidden_mode = g_saved_termios;
        hidden_mode.c_lflag &= (tcflag_t)~ECHO;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &hidden_mode) != 0) {
            for (i = 0U; i < 3U; ++i) {
                (void)sigaction(guarded_signals[i], &previous[i], NULL);
            }
            return -1; /* refuse to read a secret that would be echoed */
        }
        hidden = true;
    }

    for (;;) {
        char c = '\0';
        const ssize_t got = read(STDIN_FILENO, &c, 1U);

        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            rc = (len > 0U) ? 0 : -1; /* EOF: accept a final line without newline */
            break;
        }
        if (c == '\n') {
            rc = 0;
            break;
        }
        if (len + 1U >= out_cap) {
            rc = -1; /* too long: the caller wipes what was stored */
            break;
        }
        out_buf[len++] = c;
        out_buf[len] = '\0';
    }
    while (len > 0U && out_buf[len - 1U] == '\r') {
        out_buf[--len] = '\0';
    }

    if (hidden) {
        (void)tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_termios);
        for (i = 0U; i < 3U; ++i) {
            (void)sigaction(guarded_signals[i], &previous[i], NULL);
        }
        fputs("\n", stdout); /* the Enter key was not echoed */
        (void)fflush(stdout);
    }
    return rc;
}

/* ---- termination requests -------------------------------------------- */

static volatile sig_atomic_t g_stop_requested = 0;

static void spotic_stop_handler(int signal_number)
{
    (void)signal_number;
    g_stop_requested = 1;
}

int platform_stop_signals_install(void)
{
    static const int stop_signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};
    struct sigaction action;
    size_t i;

    memset(&action, 0, sizeof(action));
    action.sa_handler = spotic_stop_handler;
    (void)sigemptyset(&action.sa_mask);
    action.sa_flags = 0; /* no SA_RESTART: blocking calls return EINTR and re-check the flag */
    for (i = 0U; i < sizeof(stop_signals) / sizeof(stop_signals[0]); ++i) {
        if (sigaction(stop_signals[i], &action, NULL) != 0) {
            return -1;
        }
    }
    return 0;
}

bool platform_stop_requested(void)
{
    return g_stop_requested != 0;
}

void platform_request_stop(void)
{
    g_stop_requested = 1;
}

void platform_stop_signals_done(void)
{
}

#endif /* _WIN32 */
