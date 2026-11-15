#include "common.h"
#include "io.h"
#include "ipc.h"
#include "pa1.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>

#define MAX_CHILDREN 10

static FILE * event_log_fp;
static FILE * pipes_log_fp;

static int reset_log_files(void) {
    FILE * f = fopen(events_log, "w");
    if (!f || fclose(f) != 0) {
        return -1;
    }
    f = fopen(pipes_log, "w");
    if (!f || fclose(f) != 0) {
        return -1;
    }
    return 0;
}

static int open_logs(void) {
    event_log_fp = fopen(events_log, "a");
    if (!event_log_fp) {
        return -1;
    }
    pipes_log_fp = fopen(pipes_log, "a");
    if (!pipes_log_fp) {
        fclose(event_log_fp);
        event_log_fp = NULL;
        return -1;
    }
    return 0;
}

static void log_msg(const char * s) {
    fputs(s, stdout);
    fflush(stdout);
    if (event_log_fp) {
        fputs(s, event_log_fp);
        fflush(event_log_fp);
    }
}

static void log_pipes_file(const io_t * io) {
    if (!pipes_log_fp) {
        return;
    }
    fprintf(pipes_log_fp, "Process %d: read fds:", (int) io->id);
    for (local_id from = 0; from < io->process_cnt; ++from) {
        int fd = io->read_fd[io->id][from];
        if (fd >= 0) {
            fprintf(pipes_log_fp, " %d", fd);
        }
    }
    fprintf(pipes_log_fp, "; write fds:");
    for (local_id to = 0; to < io->process_cnt; ++to) {
        int fd = io->write_fd[io->id][to];
        if (fd >= 0) {
            fprintf(pipes_log_fp, " %d", fd);
        }
    }
    fprintf(pipes_log_fp, "\n");
    fflush(pipes_log_fp);
}

static void init_io(io_t * io, int n) {
    io->id = PARENT_ID;
    io->process_cnt = n;
    io->last_from = 0;
    for (local_id i = 0; i <= MAX_PROCESS_ID; ++i) {
        io->child_pids[i] = -1;
        for (local_id j = 0; j <= MAX_PROCESS_ID; ++j) {
            io->read_fd[i][j] = -1;
            io->write_fd[i][j] = -1;
        }
    }
}

static int create_pipes(io_t * io) {
    int n = io->process_cnt;
    for (local_id i = 0; i < n; ++i) {
        for (local_id j = 0; j < n; ++j) {
            if (i == j) {
                continue;
            }
            int p[2];
            if (pipe(p) != 0) {
                return -1;
            }
            io->write_fd[i][j] = p[1];
            io->read_fd[j][i] = p[0];
        }
    }
    return 0;
}

static void close_unused_pipes(io_t * io) {
    int n = io->process_cnt;
    for (local_id i = 0; i < n; ++i) {
        for (local_id j = 0; j < n; ++j) {
            if (i == j) {
                continue;
            }
            if (i != io->id) {
                if (io->write_fd[i][j] >= 0) {
                    close(io->write_fd[i][j]);
                }
                io->write_fd[i][j] = -1;
                if (io->read_fd[i][j] >= 0) {
                    close(io->read_fd[i][j]);
                }
                io->read_fd[i][j] = -1;
            }
        }
    }
    if (io->id == PARENT_ID) {
        for (local_id j = 1; j < n; ++j) {
            if (io->write_fd[0][j] >= 0) {
                close(io->write_fd[0][j]);
            }
            io->write_fd[0][j] = -1;
        }
    } else {
        if (io->read_fd[io->id][PARENT_ID] >= 0) {
            close(io->read_fd[io->id][PARENT_ID]);
        }
        io->read_fd[io->id][PARENT_ID] = -1;
    }
}

static void close_pipes(io_t * io) {
    for (local_id i = 0; i < io->process_cnt; ++i) {
        for (local_id j = 0; j < io->process_cnt; ++j) {
            if (io->read_fd[i][j] >= 0) {
                close(io->read_fd[i][j]);
                io->read_fd[i][j] = -1;
            }
            if (io->write_fd[i][j] >= 0) {
                close(io->write_fd[i][j]);
                io->write_fd[i][j] = -1;
            }
        }
    }
}

static int wait_children(const io_t * io) {
    int rc = 0;
    for (local_id id = 1; id < io->process_cnt; ++id) {
        if (io->child_pids[id] < 0) {
            continue;
        }
        int status;
        pid_t pid;
        do {
            pid = waitpid(io->child_pids[id], &status, 0);
        } while (pid < 0 && errno == EINTR);
        if (pid < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            rc = 1;
        }
    }
    return rc;
}

static void msg_init(Message * msg, int16_t type, const char * payload) {
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_type = type;
    msg->s_header.s_local_time = 0;
    size_t len = strlen(payload);
    msg->s_header.s_payload_len = (uint16_t) len;
    memcpy(msg->s_payload, payload, len);
}

static int child_work(io_t * io) {
    int n = io->process_cnt;
    char buf[256];
    Message msg;

    snprintf(buf, sizeof buf, log_started_fmt,
             (int) io->id, (int) getpid(), (int) getppid());
    log_msg(buf);
    msg_init(&msg, STARTED, buf);
    if (send_multicast(io, &msg) != 0) {
        return -1;
    }
    for (local_id from = 1; from < n; ++from) {
        if (from == io->id) {
            continue;
        }
        if (receive(io, from, &msg) != 0) {
            return -1;
        }
    }
    snprintf(buf, sizeof buf, log_received_all_started_fmt, (int) io->id);
    log_msg(buf);

    snprintf(buf, sizeof buf, log_done_fmt, (int) io->id);
    log_msg(buf);
    msg_init(&msg, DONE, buf);
    if (send_multicast(io, &msg) != 0) {
        return -1;
    }
    for (local_id from = 1; from < n; ++from) {
        if (from == io->id) {
            continue;
        }
        if (receive(io, from, &msg) != 0) {
            return -1;
        }
    }
    snprintf(buf, sizeof buf, log_received_all_done_fmt, (int) io->id);
    log_msg(buf);

    return 0;
}

static int parse_args(int argc, char * argv[]) {
    int x = -1;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            x = atoi(argv[i + 1]);
        }
    }
    return x;
}

int main(int argc, char * argv[]) {
    int x = parse_args(argc, argv);
    if (x < 1 || x > MAX_CHILDREN) {
        return 1;
    }
    int n = x + 1;

    if (reset_log_files() != 0) {
        return 1;
    }

    io_t io;
    init_io(&io, n);
    if (create_pipes(&io) != 0) {
        close_pipes(&io);
        return 1;
    }

    for (local_id id = 1; id < n; ++id) {
        pid_t pid = fork();
        if (pid < 0) {
            close_pipes(&io);
            wait_children(&io);
            return 1;
        }
        if (pid == 0) {
            io.id = id;
            close_unused_pipes(&io);
            if (open_logs() != 0) {
                return 1;
            }
            log_pipes_file(&io);
            int rc = child_work(&io);
            return rc;
        } else {
            io.child_pids[id] = pid;
        }
    }

    close_unused_pipes(&io);
    int rc = open_logs() != 0;
    if (rc == 0) {
        log_pipes_file(&io);
        for (int phase = 0; phase < 2 && rc == 0; ++phase) {
            for (local_id from = 1; from < n; ++from) {
                Message m;
                if (receive(&io, from, &m) != 0) {
                    rc = 1;
                    break;
                }
            }
        }
    }
    close_pipes(&io);
    if (wait_children(&io) != 0) {
        rc = 1;
    }
    return rc;
}
