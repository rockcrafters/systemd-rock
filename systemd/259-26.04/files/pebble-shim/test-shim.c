/* re-execs itself once per case with the shim preloaded and argv[0] set to the
 * simulated program name.
 *
 * because ELF lookup checks the main executable (-rdynamic) before libc, the
 * shim calls the syscall(), nftw() and mkdir() mocks below instead of touching
 * the host or needing root */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define check(what)                                                              \
    do {                                                                         \
        if (!(what)) {                                                           \
            fprintf(stderr, "%s:%d: not true: %s\n", __FILE__, __LINE__, #what); \
            _exit(1);                                                            \
        }                                                                        \
    } while (0)

/* -- mocks and recorded calls -- */

static int mount_errno = EPERM; /* 0 lets every mount succeed */
static char last_mount_target[64];
static unsigned long mount_flags;
static char last_mkdir_path[64];
static char fake_run_dir[] = "run-XXXXXX";
static int wipe_flags; /* 0 until /run gets emptied */

long syscall(long nr, ...) {
    long a[6];
    va_list ap;
    va_start(ap, nr);
    for (int i = 0; i < 6; i++)
        a[i] = va_arg(ap, long);
    va_end(ap);

    if (nr == SYS_mount) {
        snprintf(last_mount_target, sizeof(last_mount_target), "%s", (char *)a[1]);
        mount_flags = a[3];
        /* poison errno on success so the shim must check the return value */
        errno = mount_errno ? mount_errno : EPERM;
        return mount_errno ? -1 : 0;
    }
    long (*real)(long, ...) = dlsym(RTLD_NEXT, "syscall");
    return real(nr, a[0], a[1], a[2], a[3], a[4], a[5]);
}

int mkdir(const char *path, mode_t mode) {
    (void)mode;
    snprintf(last_mkdir_path, sizeof(last_mkdir_path), "%s", path);
    return 0;
}

int nftw(const char *path, __nftw_func_t fn, int fds, int flags) {
    int (*real)(const char *, __nftw_func_t, int, int) = dlsym(RTLD_NEXT, "nftw");
    check(!strcmp(path, "/run"));
    wipe_flags = flags;
    return real(fake_run_dir, fn, fds, flags);
}

/* -- helpers -- */

static pid_t real_pid(void) { return syscall(SYS_getpid); }

static int mount_on(const char *dir, const char *type) {
    char target[32];
    int fd = open(dir, O_PATH | O_DIRECTORY);
    check(fd >= 0);
    snprintf(target, sizeof(target), "/proc/self/fd/%d", fd);
    int r = mount(type, target, type, MS_NOSUID | MS_NODEV, "mode=0755");
    int err = errno;
    close(fd);
    errno = err;
    return r;
}

static void refused(const char *dir, const char *type, int err) {
    mount_errno = err;
    check(mount_on(dir, type) == -1 && errno == err && !wipe_flags);
}

static int forked(void (*fn)(void)) {
    int status;
    pid_t pid = fork();
    if (pid == 0) {
        fn();
        _exit(0);
    }
    check(waitpid(pid, &status, 0) == pid && WIFEXITED(status));
    return WEXITSTATUS(status);
}

static int watch_signals(void) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGHUP);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGRTMIN + 3);
    check(!sigprocmask(SIG_BLOCK, &mask, NULL));
    int fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    check(fd >= 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC);
    return fd;
}

static int received(int sig) {
    struct signalfd_siginfo info;
    int fd = watch_signals();
    check(!kill(real_pid(), sig));
    check(read(fd, &info, sizeof(info)) == sizeof(info));
    return info.ssi_signo;
}

/* -- as systemd -- */

static void grandchild(void) { check(getppid() == syscall(SYS_getppid)); }

static void child(void) {
    check(getpid() == real_pid());
    check(getppid() == 1 && syscall(SYS_getppid) != 1);
    check(forked(grandchild) == 0);
}

static void is_pid_1(void) {
    check(getpid() == 1 && real_pid() != 1);
    check(getppid() == syscall(SYS_getppid));
    check(forked(child) == 0);
}

static void gets_the_orphans(void) {
    int on = 0;
    check(!prctl(PR_GET_CHILD_SUBREAPER, &on) && on);
}

static void remounts_the_cgroups(void) {
    check(!strcmp(last_mount_target, "/sys/fs/cgroup"));
    check((mount_flags & (MS_REMOUNT | MS_BIND)) == (MS_REMOUNT | MS_BIND));
    check(!(mount_flags & MS_RDONLY));
}

static void sigterm_halts(void) { check(received(SIGTERM) == SIGRTMIN + 3); }

static void other_signals_stay(void) { check(received(SIGHUP) == SIGHUP); }

static void get_sigterm(void) { check(!kill(real_pid(), SIGTERM)); }

static void sigterm_in_child_does_not_halt(void) {
    struct signalfd_siginfo info;
    int fd = watch_signals();
    check(forked(get_sigterm) == 0);
    check(read(fd, &info, sizeof(info)) == -1 && errno == EAGAIN);
}

static void signalfd_without_sigterm(void) {
    sigset_t mask, blocked;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    check(!sigprocmask(SIG_BLOCK, &mask, NULL));
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    check(signalfd(-1, &mask, 0) >= 0);
    check(!sigprocmask(SIG_BLOCK, NULL, &blocked) && sigismember(&blocked, SIGTERM));
}

static void empties_run(void) {
    char outside[] = "outside-XXXXXX", link[32];
    int dir, kept;

    check(mkdtemp(fake_run_dir) && mkdtemp(outside));
    check((dir = open(fake_run_dir, O_DIRECTORY)) >= 0 && (kept = open(outside, O_DIRECTORY)) >= 0);
    snprintf(link, sizeof(link), "../%s", outside);
    check(!mknodat(kept, "file", S_IFREG | 0600, 0));
    check(!symlinkat(link, dir, "link"));
    check(!mknodat(dir, "fifo", S_IFIFO | 0600, 0));
    check(!mkdirat(dir, "dir", 0700));
    check(!mknodat(dir, "dir/file", S_IFREG | 0600, 0));

    check(mount_on("/run", "tmpfs") == 0);
    check(wipe_flags & FTW_MOUNT);
    /* rmdir succeeds iff /run itself stayed intact and is now empty */
    check(!rmdir(fake_run_dir));
    check(!unlinkat(kept, "file", 0) && !rmdir(outside));
}

static void apparmor_refuses(void) {
    mount_errno = EACCES;
    check(mount_on("/run", "tmpfs") == 0 && wipe_flags);
}

static void reexec_keeps_run(void) { check(mount_on("/run", "tmpfs") == 0 && !wipe_flags); }

static void run_gets_its_tmpfs(void) {
    mount_errno = 0;
    check(mount_on("/run", "tmpfs") == 0 && !wipe_flags);
}

static void refused_in_child(void) { refused("/run", "tmpfs", EPERM); }

static void other_mounts_fail(void) {
    refused("/run", "tmpfs", ENOMEM);
    refused("/run", "proc", EPERM);
    refused("/usr", "tmpfs", EPERM);
    check(mount(NULL, "/run", NULL, MS_REMOUNT, NULL) == -1);
    check(forked(refused_in_child) == 0);
}

/* -- as the rest -- */

static void not_reached(void) { check(!"systemd-shutdown got to main()"); }

static void makes_the_directory(void) { check(!strcmp(last_mkdir_path, "/var/log/journal")); }

static void is_left_alone(void) {
    int on = 0;
    check(!*last_mkdir_path && !*last_mount_target);
    check(!prctl(PR_GET_CHILD_SUBREAPER, &on) && !on);
    check(getpid() == real_pid() && getppid() == syscall(SYS_getppid));
    refused("/run", "tmpfs", EPERM);
    check(received(SIGTERM) == SIGTERM);
}

enum { TIMEOUT_S = 10 };

#define CASE(program, arg, fn, code) {program, arg, #fn, fn, code}
static const struct {
    char *program, *arg, *name;
    void (*fn)(void);
    int code;
} cases[] = {
    CASE("systemd", "--system", is_pid_1, 0),
    CASE("/usr/lib/systemd/systemd", "--system", is_pid_1, 0),
    CASE("systemd", "--system", gets_the_orphans, 0),
    CASE("systemd", "--system", remounts_the_cgroups, 0),
    CASE("systemd", "--system", sigterm_halts, 0),
    CASE("systemd", "--system", other_signals_stay, 0),
    CASE("systemd", "--system", sigterm_in_child_does_not_halt, 0),
    CASE("systemd", "--system", signalfd_without_sigterm, 0),
    CASE("systemd", "--system", empties_run, 0),
    CASE("systemd", "--system", apparmor_refuses, 0),
    CASE("systemd", "--deserialize=27", reexec_keeps_run, 0),
    CASE("systemd", "--system", run_gets_its_tmpfs, 0),
    CASE("systemd", "--system", other_mounts_fail, 0),

    CASE("systemd-shutdown", "--exit-code=7", not_reached, 7),
    CASE("systemd-shutdown", "--log-level=6", not_reached, 0),

    CASE("journalctl", "--follow", makes_the_directory, 0),

    CASE("systemctl", "status", is_left_alone, 0),
    CASE("systemd-executor", "--deserialize=27", is_left_alone, 0),
};

static int run(size_t i) {
    int status;
    char env[32], why[64] = "";
    pid_t pid = fork();
    if (pid == 0) {
        snprintf(env, sizeof(env), "TEST_SHIM_CASE=%zu", i);
        alarm(TIMEOUT_S); /* stays armed across execve */
        execve("/proc/self/exe", (char *[]){cases[i].program, cases[i].arg, NULL},
               (char *[]){"LD_PRELOAD=./pebble-shim.so", env, NULL});
        _exit(127);
    }
    check(waitpid(pid, &status, 0) == pid);
    int ok = WIFEXITED(status) && WEXITSTATUS(status) == cases[i].code;
    if (WIFSIGNALED(status))
        snprintf(why, sizeof(why), " (killed by signal %d%s)", WTERMSIG(status),
                 WTERMSIG(status) == SIGALRM ? ", timed out" : "");
    else if (!ok)
        snprintf(why, sizeof(why), " (exit %d, want %d)", WEXITSTATUS(status), cases[i].code);
    printf("%-4s %s %s%s\n", ok ? "ok" : "FAIL", cases[i].program, cases[i].name, why);
    return ok;
}

/* usage: test-shim [-l | case_name] */
int main(int argc, char **argv) {
    const char *nr = getenv("TEST_SHIM_CASE");
    int found = 0, failed = 0;

    if (nr) {
        /* guard against missing -rdynamic, or the shim would wipe the real /run */
        check(dlsym(RTLD_DEFAULT, "nftw") == (void *)nftw);
        cases[atoi(nr)].fn();
        return 0;
    }
    const char *only = argc > 1 ? argv[1] : NULL;
    int list = only && !strcmp(only, "-l");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        if (list) {
            printf("%s %s\n", cases[i].program, cases[i].name);
        } else if (!only || !strcmp(only, cases[i].name)) {
            found = 1;
            failed += !run(i);
        }
    }
    if (!list && !found) {
        fprintf(stderr, "no such case: %s (-l lists them)\n", only);
        return 2;
    }
    return failed != 0;
}
