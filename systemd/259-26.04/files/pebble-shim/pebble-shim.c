/* preloaded into what pebble starts, so that systemd runs as a child of pebble
 * without a shell script around it. does nothing in any other program */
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

static pid_t systemd;
static bool booting = true;

__attribute__((constructor)) static void init(int argc, char **argv) {
    const char *name = program_invocation_short_name;

    if (!strcmp(name, "systemd")) {
        systemd = syscall(SYS_getpid);
        /* orphans go to pid 1, and systemd has to see its daemons exit */
        prctl(PR_SET_CHILD_SUBREAPER, 1);
        /* docker mounts the cgroups read-only unless it runs with
         * writable-cgroups=true. this takes SYS_ADMIN, and without either
         * systemd gives up */
        mount(NULL, "/sys/fs/cgroup", NULL,
              MS_REMOUNT | MS_BIND | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
        /* a re-exec, which has to find /run as it left it */
        for (int i = 1; i < argc; i++)
            if (!strncmp(argv[i], "--deserialize", 13))
                booting = false;
    }

    /* what systemd becomes once every unit has stopped. it kills and unmounts
     * all that is left, which is up to the container runtime */
    if (!strcmp(name, "systemd-shutdown")) {
        for (int i = 1; i < argc; i++)
            if (!strncmp(argv[i], "--exit-code=", 12))
                _exit(atoi(argv[i] + 12));
        _exit(0);
    }

    /* journalctl never sees a journal directory created after it started, and
     * /var/log can be an empty volume */
    if (!strcmp(name, "journalctl"))
        mkdir("/var/log/journal", 0755);
}

/* systemd runs in system mode only as pid 1, which is pebble here */
pid_t getpid(void) {
    pid_t pid = syscall(SYS_getpid);
    return pid == systemd ? 1 : pid;
}

/* what systemd forks off checks that its parent is still the pid it saw */
pid_t getppid(void) {
    pid_t pid = syscall(SYS_getppid);
    return systemd && pid == systemd ? 1 : pid;
}

static int clear(const char *path, const struct stat *st, int type, struct FTW *ftw) {
    (void)st, (void)type;
    if (ftw->level)
        remove(path);
    return 0;
}

/* systemd gives up when it cannot mount a tmpfs on /run, which takes SYS_ADMIN.
 * the directory in the image does as well, once what the last boot left in it
 * is gone */
int mount(const char *source, const char *target, const char *type, unsigned long flags,
          const void *data) {
    char path[8] = "";
    int r = syscall(SYS_mount, source, target, type, flags, data), err = errno;

    /* seccomp refuses with the first, apparmor with the second */
    if (r == 0 || (err != EPERM && err != EACCES) || syscall(SYS_getpid) != systemd)
        return r;
    /* systemd mounts on /proc/self/fd/N */
    if (!type || strcmp(type, "tmpfs") || readlink(target, path, sizeof(path) - 1) != 4 ||
        strcmp(path, "/run")) {
        errno = err;
        return r;
    }
    if (booting)
        nftw("/run", clear, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
    return 0;
}

static void halt(int sig) {
    (void)sig;
    if (syscall(SYS_getpid) == systemd)
        kill(systemd, SIGRTMIN + 3);
}

/* pebble stops services with SIGTERM, which means re-exec to systemd. it reads
 * its signals from here, so take that one out and send the one for halt */
int signalfd(int fd, const sigset_t *mask, int flags) {
    sigset_t rest = *mask;

    if (syscall(SYS_getpid) == systemd && sigismember(mask, SIGTERM)) {
        sigset_t term;
        sigemptyset(&term);
        sigaddset(&term, SIGTERM);
        sigdelset(&rest, SIGTERM);
        sigaction(SIGTERM, &(struct sigaction){.sa_handler = halt, .sa_flags = SA_RESTART}, NULL);
        sigprocmask(SIG_UNBLOCK, &term, NULL);
    }
    return syscall(SYS_signalfd4, fd, &rest, _NSIG / 8, flags);
}
