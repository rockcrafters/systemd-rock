/* systemd runs in system mode only as pid 1, which is pebble here. preloaded,
 * this makes systemd, and nothing it starts, believe that it is pid 1 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static pid_t systemd;

__attribute__((constructor)) static void init(int argc, char **argv) {
    if (!strcmp(program_invocation_short_name, "systemd")) {
        systemd = syscall(SYS_getpid);
        /* orphans go to pid 1, and systemd has to see its daemons exit */
        prctl(PR_SET_CHILD_SUBREAPER, 1);
    }
    /* what systemd becomes once every unit has stopped. it kills and unmounts
     * all that is left, which is up to the container runtime */
    if (!strcmp(program_invocation_short_name, "systemd-shutdown")) {
        for (int i = 1; i < argc; i++)
            if (!strncmp(argv[i], "--exit-code=", 12))
                _exit(atoi(argv[i] + 12));
        _exit(0);
    }
}

pid_t getpid(void) {
    pid_t pid = syscall(SYS_getpid);
    return pid == systemd ? 1 : pid;
}
