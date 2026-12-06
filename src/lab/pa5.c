#include "common.h"
#include "io.h"
#include "ipc.h"
#include "pa2345.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/types.h>

#define MAX_CHILDREN 10

static FILE * event_log_fp;
static FILE * pipes_log_fp;

static void reset_log_files(void) {
    FILE * f = fopen(events_log, "w");
    if (f) {
        fclose(f);
    }
    f = fopen(pipes_log, "w");
    if (f) {
        fclose(f);
    }
}

static void open_logs(void) {
    event_log_fp = fopen(events_log, "a");
    pipes_log_fp = fopen(pipes_log, "a");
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
    memset(io, 0, sizeof *io);
    io->id = PARENT_ID;
    io->process_cnt = n;
    io->request_time = NO_REQUEST;
    for (local_id i = 0; i <= MAX_PROCESS_ID; ++i) {
        io->requests[i] = NO_REQUEST;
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
            int fl = fcntl(p[0], F_GETFL, 0);
            if (fl >= 0) {
                fcntl(p[0], F_SETFL, fl | O_NONBLOCK);
            }
            fl = fcntl(p[1], F_GETFL, 0);
            if (fl >= 0) {
                fcntl(p[1], F_SETFL, fl | O_NONBLOCK);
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
        if (i == io->id) {
            continue;
        }
        for (local_id j = 0; j < n; ++j) {
            if (i == j) {
                continue;
            }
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

static void msg_set_header(Message * msg, int16_t type, uint16_t payload_len) {
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_type = type;
    msg->s_header.s_payload_len = payload_len;
    msg->s_header.s_local_time = lamport_send_time();
}

static int send_status(io_t * io, int16_t type, const char * text) {
    Message msg;
    size_t len = strlen(text);
    msg_set_header(&msg, type, (uint16_t) len);
    memcpy(msg.s_payload, text, len);
    log_msg(text);
    return send_multicast(io, &msg);
}

/* CS-сообщения нужны только дочерним процессам. */
static int send_to_children(io_t * io, const Message * msg) {
    for (local_id id = 1; id < io->process_cnt; ++id) {
        if (id != io->id && send(io, id, msg) != 0) {
            return -1;
        }
    }
    return 0;
}

static int handle_message(io_t * io) {
    Message msg;
    if (receive_any(io, &msg) != 0) {
        return -1;
    }
    local_id from = io->last_from;
    if (from <= PARENT_ID || from >= io->process_cnt || from == io->id) {
        return -1;
    }
    switch (msg.s_header.s_type) {
        case CS_REQUEST: {
            /* Свой более ранний запрос имеет приоритет; ответим при выходе. */
            if (io->request_time != NO_REQUEST &&
                (io->request_time < msg.s_header.s_local_time ||
                 (io->request_time == msg.s_header.s_local_time && io->id < from))) {
                io->deferred[from] = 1;
                break;
            }
            Message reply;
            msg_set_header(&reply, CS_REPLY, 0);
            return send(io, from, &reply);
        }
        case CS_REPLY:
            io->replies[from] = 1;
            break;
        case DONE:
            /* DONE отправляется после выхода из последней критической секции. */
            io->done[from] = 1;
            break;
        default:
            return -1;
    }
    return 0;
}

static int can_enter_cs(const io_t * io) {
    for (local_id id = 1; id < io->process_cnt; ++id) {
        if (id == io->id) {
            continue;
        }
        if (!io->done[id] && !io->replies[id]) {
            return 0;
        }
    }
    return 1;
}

int request_cs(const void * self) {
    io_t * io = (io_t *) self;
    Message msg;
    memset(io->replies, 0, sizeof io->replies);
    msg_set_header(&msg, CS_REQUEST, 0);
    io->request_time = msg.s_header.s_local_time;
    if (send_to_children(io, &msg) != 0) {
        return -1;
    }
    while (!can_enter_cs(io)) {
        if (handle_message(io) != 0) {
            return -1;
        }
    }
    return 0;
}

int release_cs(const void * self) {
    io_t * io = (io_t *) self;
    io->request_time = NO_REQUEST;
    for (local_id id = 1; id < io->process_cnt; ++id) {
        if (io->deferred[id]) {
            Message reply;
            msg_set_header(&reply, CS_REPLY, 0);
            if (send(io, id, &reply) != 0) {
                return -1;
            }
            io->deferred[id] = 0;
        }
    }
    return 0;
}

static int all_done(const io_t * io) {
    for (local_id id = 1; id < io->process_cnt; ++id) {
        if (id != io->id && !io->done[id]) {
            return 0;
        }
    }
    return 1;
}

static int child_work(io_t * io, int mutex) {
    /* Выданная библиотека print() пишет в fd 2; вывод программы направляем в stdout. */
    if (dup2(STDOUT_FILENO, STDERR_FILENO) < 0) {
        return -1;
    }
    char buf[256];
    Message msg;
    snprintf(buf, sizeof buf, log_started_fmt,
             (int) get_lamport_time(), (int) io->id,
             (int) getpid(), (int) getppid(), 0);
    if (send_status(io, STARTED, buf) != 0) {
        return -1;
    }
    for (local_id from = 1; from < io->process_cnt; ++from) {
        if (from != io->id &&
            (receive(io, from, &msg) != 0 || msg.s_header.s_type != STARTED)) {
            return -1;
        }
    }
    snprintf(buf, sizeof buf, log_received_all_started_fmt,
             (int) get_lamport_time(), (int) io->id);
    log_msg(buf);

    int count = io->id * 5;
    for (int i = 1; i <= count; ++i) {
        if (mutex && request_cs(io) != 0) {
            return -1;
        }
        snprintf(buf, sizeof buf, log_loop_operation_fmt, (int) io->id, i, count);
        print(buf);
        if (mutex && release_cs(io) != 0) {
            return -1;
        }
    }
    snprintf(buf, sizeof buf, log_done_fmt,
             (int) get_lamport_time(), (int) io->id, 0);
    if (send_status(io, DONE, buf) != 0) {
        return -1;
    }
    /* Свои итерации закончились, но остальные ещё могут ждать наших ответов. */
    while (!all_done(io)) {
        if (handle_message(io) != 0) {
            return -1;
        }
    }
    snprintf(buf, sizeof buf, log_received_all_done_fmt,
             (int) get_lamport_time(), (int) io->id);
    log_msg(buf);
    return 0;
}

static int parse_args(int argc, char * argv[], int * mutex) {
    int count = -1;
    *mutex = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--mutexl") == 0 && !*mutex) {
            *mutex = 1;
        } else if (strcmp(argv[i], "-p") == 0 && count == -1 && i + 1 < argc) {
            char * end;
            long value = strtol(argv[++i], &end, 10);
            if (*end || value < 1 || value > MAX_CHILDREN) {
                return -1;
            }
            count = (int) value;
        } else {
            return -1;
        }
    }
    return count;
}

static void cleanup(io_t * io) {
    for (local_id id = 0; id < io->process_cnt; ++id) {
        if (io->read_fd[io->id][id] >= 0) {
            close(io->read_fd[io->id][id]);
        }
        if (io->write_fd[io->id][id] >= 0) {
            close(io->write_fd[io->id][id]);
        }
    }
    free(io->inbuf);
    free(io->inlen);
    if (event_log_fp) {
        fclose(event_log_fp);
    }
    if (pipes_log_fp) {
        fclose(pipes_log_fp);
    }
}

int main(int argc, char * argv[]) {
    int mutex;
    int count = parse_args(argc, argv, &mutex);
    if (count < 1) {
        return 1;
    }
    reset_log_files();
    io_t io;
    init_io(&io, count + 1);
    if (create_pipes(&io) != 0) {
        return 1;
    }
    for (local_id id = 1; id < io.process_cnt; ++id) {
        pid_t pid = fork();
        if (pid < 0) {
            return 1;
        }
        if (pid == 0) {
            io.id = id;
            close_unused_pipes(&io);
            if (ipc_init_buffers(&io) != 0) {
                return 1;
            }
            open_logs();
            log_pipes_file(&io);
            int rc = child_work(&io, mutex);
            cleanup(&io);
            return rc != 0;
        }
        io.child_pids[id] = pid;
    }
    close_unused_pipes(&io);
    if (ipc_init_buffers(&io) != 0) {
        return 1;
    }
    open_logs();
    log_pipes_file(&io);
    for (local_id id = 1; id < io.process_cnt; ++id) {
        Message msg;
        if (receive(&io, id, &msg) != 0 || msg.s_header.s_type != STARTED) {
            return 1;
        }
    }
    for (local_id id = 1; id < io.process_cnt; ++id) {
        Message msg;
        if (receive(&io, id, &msg) != 0 || msg.s_header.s_type != DONE) {
            return 1;
        }
    }
    int rc = 0;
    for (local_id id = 1; id < io.process_cnt; ++id) {
        int status;
        if (waitpid(io.child_pids[id], &status, 0) < 0 ||
            !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            rc = 1;
        }
    }
    cleanup(&io);
    return rc;
}
