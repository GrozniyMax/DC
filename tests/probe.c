#include "io.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

FILE * __real_fopen(const char * path, const char * mode);
pid_t __real_fork(void);
pid_t __real_waitpid(pid_t pid, int * status, int options);
int __real_receive(void * self, local_id from, Message * msg);

static int is_child;
static int fork_calls;
static int interrupted;

static void record_pid(const char * path, pid_t pid) {
    FILE * trace = __real_fopen(path, "a");
    if (!trace) {
        _exit(3);
    }
    fprintf(trace, "%d\n", (int) pid);
    fclose(trace);
}

static int mode_is(const char * expected) {
    const char * mode = getenv("DC_TEST_MODE");
    return mode && strcmp(mode, expected) == 0;
}

pid_t __wrap_fork(void) {
    if (mode_is("fork-error") && ++fork_calls == 2) {
        errno = EAGAIN;
        return -1;
    }
    pid_t pid = __real_fork();
    if (pid == 0) {
        is_child = 1;
    } else if (pid > 0) {
        record_pid("spawned.log", pid);
    }
    return pid;
}

FILE * __wrap_fopen(const char * path, const char * mode) {
    int event = strcmp(path, "events.log") == 0;
    int pipes = strcmp(path, "pipes.log") == 0;
    int reset = strcmp(mode, "w") == 0;
    int append = strcmp(mode, "a") == 0;
    if ((reset && ((event && mode_is("event-reset")) ||
                   (pipes && mode_is("pipe-reset")))) ||
        (append && is_child &&
            ((event && mode_is("event-append-child")) ||
             (pipes && mode_is("pipe-append-child")))) ||
        (append && !is_child &&
            ((event && mode_is("event-append-parent")) ||
             (pipes && mode_is("pipe-append-parent"))))) {
        errno = EACCES;
        return NULL;
    }
    FILE * result = __real_fopen(path, mode);
    if (result && pipes && append && mode_is("trace")) {
        FILE * trace = __real_fopen("fd-trace.log", "a");
        if (!trace) {
            _exit(3);
        }
        fprintf(trace, "%d", (int) getpid());
        for (int direction = O_RDONLY; direction <= O_WRONLY; ++direction) {
            fprintf(trace, ";");
            for (int fd = 3; fd < 1024; ++fd) {
                struct stat info;
                if (fstat(fd, &info) == 0 && S_ISFIFO(info.st_mode) &&
                    (fcntl(fd, F_GETFL) & O_ACCMODE) == direction) {
                    fprintf(trace, " %d:%llu", fd,
                            (unsigned long long) info.st_ino);
                }
            }
        }
        fprintf(trace, "\n");
        fclose(trace);
    }
    return result;
}

int __wrap_receive(void * self, local_id from, Message * msg) {
    int rc = __real_receive(self, from, msg);
    const io_t * io = self;
    if (rc == 0 && mode_is("trace")) {
        FILE * trace = __real_fopen("packets.log", "a");
        if (!trace) {
            _exit(3);
        }
        fprintf(trace, "%d %d %d %u %d ", (int) io->id, (int) from,
                (int) msg->s_header.s_type, (unsigned) msg->s_header.s_magic,
                (int) msg->s_header.s_local_time);
        for (size_t i = 0; i < msg->s_header.s_payload_len; ++i) {
            fprintf(trace, "%02x", (unsigned char) msg->s_payload[i]);
        }
        fprintf(trace, "\n");
        fclose(trace);
    }
    if (rc == 0 && io->id != PARENT_ID && msg->s_header.s_type == DONE) {
        if (mode_is("child-exit")) {
            return -1;
        }
        if (mode_is("child-signal")) {
            raise(SIGTERM);
        }
    }
    return rc;
}

pid_t __wrap_waitpid(pid_t pid, int * status, int options) {
    if (mode_is("wait-eintr") && !interrupted) {
        interrupted = 1;
        errno = EINTR;
        return -1;
    }
    int child_status;
    if (!status) {
        status = &child_status;
    }
    pid_t result = __real_waitpid(pid, status, options);
    if (result > 0) {
        record_pid("reaped.log", result);
    }
    if (mode_is("wait-error") && result > 0) {
        errno = ECHILD;
        return -1;
    }
    return result;
}
