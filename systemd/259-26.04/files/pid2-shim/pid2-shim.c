/* lets systemd run as a child of pid 1 (pebble in this rock) instead of being
 * pid 1 itself. its real pid can be any, not just 2. loaded via LD_PRELOAD,
 * and behaviour depends on argv[0]:
 *
 *   systemd            sees itself as pid 1, becomes subreaper, remounts
 *                      cgroups rw, tolerates an unmountable /run, halts on SIGTERM
 *   systemd-shutdown   exits immediately with systemd's exit code
 *   journalctl         creates /var/log/journal before main()
 *   anything else      left alone
 */
#define _GNU_SOURCE
#include <errno.h>
#include <ftw.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define SYSTEMD_HALT_SIG (SIGRTMIN + 3)

/* real pid of systemd -- inherited by forked children until exec, 0 elsewhere */
static pid_t systemd_pid;

/* true when systemd re-execed itself (e.g. daemon-reexec), not on boot */
static bool reexec;

static bool in_systemd(void) {
    return syscall(SYS_getpid) == systemd_pid;
}

static const char *arg_after(char **argv, const char *prefix) {
    size_t len = strlen(prefix);
    for (; *argv; argv++)
        if (!strncmp(*argv, prefix, len))
            return *argv + len;
    return NULL;
}

/* -- constructor (runs before main) -- */

static void start_systemd(char **argv);
static void start_shutdown(char **argv);
static void start_journalctl(void);

__attribute__((constructor)) static void start(int argc, char **argv) {
    const char *name = program_invocation_short_name;
    (void)argc;

    if (!strcmp(name, "systemd"))
        start_systemd(argv);
    else if (!strcmp(name, "systemd-shutdown"))
        start_shutdown(argv);
    else if (!strcmp(name, "journalctl"))
        start_journalctl();
}

static void start_systemd(char **argv) {
    systemd_pid = syscall(SYS_getpid);
    reexec = arg_after(argv, "--deserialize") != NULL;

    /* adopt orphaned descendants (otherwise reparented to pid 1), since systemd
     * has to see its daemons exit */
    prctl(PR_SET_CHILD_SUBREAPER, 1);

    /* docker mounts cgroups read-only unless writable-cgroups=true is set.
     * remounting requires CAP_SYS_ADMIN, and MS_BIND keeps the change
     * container-local instead of altering the host mount */
    mount(NULL, "/sys/fs/cgroup", NULL,
          MS_REMOUNT | MS_BIND | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
}

/* systemd execs systemd-shutdown once all units have stopped. killing remaining
 * processes and unmounting filesystems belongs to the container runtime */
static void start_shutdown(char **argv) {
    const char *code = arg_after(argv, "--exit-code=");
    _exit(code ? atoi(code) : 0);
}

/* journalctl does not watch a journal directory created after startup, and
 * /var/log may be mounted as an empty volume */
static void start_journalctl(void) {
    mkdir("/var/log/journal", 0755);
}

/* -- libc overrides: pid spoofing -- */

/* systemd only enters system mode as pid 1, which it is not here */
pid_t getpid(void) {
    return in_systemd() ? 1 : syscall(SYS_getpid);
}

/* direct pre-exec children of systemd check that their parent is still pid 1 */
pid_t getppid(void) {
    pid_t pid = syscall(SYS_getppid);
    return systemd_pid && pid == systemd_pid ? 1 : pid;
}

/* -- libc overrides: /run mount fallback -- */

/* systemd mounts on /proc/self/fd/N, which resolves to the real target */
static bool is_run(const char *target) {
    char path[sizeof("/run") + 1] = "";
    return readlink(target, path, sizeof(path) - 1) > 0 && !strcmp(path, "/run");
}

static int remove_below(const char *path, const struct stat *st, int type, struct FTW *ftw) {
    (void)st, (void)type;
    if (ftw->level > 0)
        remove(path);
    return 0;
}

/* systemd aborts if it cannot mount a tmpfs on /run (needs CAP_SYS_ADMIN).
 * fall back to the existing /run directory after clearing stale files from the
 * previous boot */
int mount(const char *source, const char *target, const char *type, unsigned long flags,
          const void *data) {
    bool is_run_tmpfs = in_systemd() && type && !strcmp(type, "tmpfs") && is_run(target);
    int r = syscall(SYS_mount, source, target, type, flags, data);

    /* seccomp denies mount() with EPERM, apparmor with EACCES */
    if (r == 0 || !is_run_tmpfs || (errno != EPERM && errno != EACCES))
        return r;
    /* FTW_PHYS removes symlinks without following them, FTW_MOUNT leaves
     * volumes mounted below /run alone */
    if (!reexec)
        nftw("/run", remove_below, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
    return 0;
}

/* -- libc overrides: SIGTERM -> halt -- */

static void halt(int sig) {
    (void)sig;
    /* forked children inherit this handler until exec */
    if (in_systemd())
        kill(systemd_pid, SYSTEMD_HALT_SIG);
}

/* supervisors like pebble stop their children with SIGTERM, which triggers
 * re-exec in systemd. remove SIGTERM from the signalfd mask and unblock it so
 * halt() intercepts SIGTERM and forwards SYSTEMD_HALT_SIG back into signalfd */
int signalfd(int fd, const sigset_t *mask, int flags) {
    sigset_t rest = *mask;

    if (in_systemd() && sigismember(mask, SIGTERM)) {
        sigset_t term;
        sigemptyset(&term);
        sigaddset(&term, SIGTERM);
        sigdelset(&rest, SIGTERM);
        sigaction(SIGTERM, &(struct sigaction){.sa_handler = halt, .sa_flags = SA_RESTART}, NULL);
        sigprocmask(SIG_UNBLOCK, &term, NULL);
    }
    return syscall(SYS_signalfd4, fd, &rest, _NSIG / 8, flags); /* kernel sigset size */
}
