/* preloaded into what pebble starts, so that systemd runs as a child of pebble
 * without a shell script around it. what it does depends on the program:
 *
 *   systemd            takes itself for pid 1, stops on SIGTERM, and boots
 *                      without the right to mount
 *   systemd-shutdown   only exits, with the code systemd gave it
 *   journalctl         has a journal directory to watch
 *   anything else      is left alone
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

/* the real pid of systemd. also set in what it forks, up to their exec, and 0
 * in any other program */
static pid_t systemd;

/* systemd replaced itself, e.g. after an upgrade, and this is not a boot */
static bool reexec;

static bool in_systemd(void) {
    return syscall(SYS_getpid) == systemd;
}

/* what follows PREFIX in the argument which starts with it */
static const char *argument(char **argv, const char *prefix) {
    for (; *argv; argv++)
        if (!strncmp(*argv, prefix, strlen(prefix)))
            return *argv + strlen(prefix);
    return NULL;
}

/* -- what happens before main() -- */

static void start_systemd(char **argv) {
    systemd = syscall(SYS_getpid);
    reexec = argument(argv, "--deserialize");

    /* orphans go to pid 1, and systemd has to see its daemons exit */
    prctl(PR_SET_CHILD_SUBREAPER, 1);

    /* docker mounts the cgroups read-only unless it runs with
     * writable-cgroups=true. this takes SYS_ADMIN, and without either systemd
     * gives up */
    mount(NULL, "/sys/fs/cgroup", NULL,
          MS_REMOUNT | MS_BIND | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
}

/* what systemd becomes once every unit has stopped. it kills and unmounts all
 * that is left, which is up to the container runtime */
static void start_shutdown(char **argv) {
    const char *code = argument(argv, "--exit-code=");
    _exit(code ? atoi(code) : 0);
}

/* it never sees a journal directory created after it started, and /var/log can
 * be an empty volume */
static void start_journalctl(void) {
    mkdir("/var/log/journal", 0755);
}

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

/* -- libc functions which systemd gets from here -- */

/* systemd runs in system mode only as pid 1, which is pebble here */
pid_t getpid(void) {
    return in_systemd() ? 1 : syscall(SYS_getpid);
}

/* what systemd forks off checks that its parent is still the pid it saw */
pid_t getppid(void) {
    pid_t pid = syscall(SYS_getppid);
    return systemd && pid == systemd ? 1 : pid;
}

/* systemd mounts on /proc/self/fd/N, which links to the real target */
static bool is_run(const char *target) {
    char path[8] = "";
    return readlink(target, path, sizeof(path) - 1) > 0 && !strcmp(path, "/run");
}

static int remove_below(const char *path, const struct stat *st, int type, struct FTW *ftw) {
    (void)st, (void)type;
    if (ftw->level > 0)
        remove(path);
    return 0;
}

/* systemd gives up when it cannot mount a tmpfs on /run, which takes SYS_ADMIN.
 * the directory in the image does as well, once what the last boot left in it
 * is gone */
int mount(const char *source, const char *target, const char *type, unsigned long flags,
          const void *data) {
    bool optional = in_systemd() && type && !strcmp(type, "tmpfs") && is_run(target);
    int r = syscall(SYS_mount, source, target, type, flags, data);

    /* seccomp refuses with the first, apparmor with the second */
    if (r == 0 || !optional || (errno != EPERM && errno != EACCES))
        return r;
    if (!reexec)
        nftw("/run", remove_below, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
    return 0;
}

static void halt(int sig) {
    (void)sig;
    if (in_systemd())
        kill(systemd, SIGRTMIN + 3);
}

/* pebble stops services with SIGTERM, which means re-exec to systemd. it reads
 * its signals from here, so take that one out and send the one for halt */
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
    return syscall(SYS_signalfd4, fd, &rest, _NSIG / 8, flags);
}
