/**
 * @file pa2.c
 * @brief Driver for the distributed-systems lab PA2 (banking system).
 *
 * Process model:
 *   - Parent (local id 0) is the coordinator ("K"): it creates the full-mesh
 *     pipes, forks the children, runs bank_robbery() (which issues TRANSFER
 *     orders via transfer()), multicasts STOP, then collects a dense
 *     BalanceHistory from every child and prints it.
 *   - Children (local ids 1..N-1) each own one account ("C"). They report
 *     STARTED, process TRANSFER orders (source debits and forwards, sink
 *     credits and ACKs the parent), report DONE on STOP, and finally send
 *     their dense, gap-filled balance history to the parent.
 *
 * Compile (Linux): clang -std=c99 -Wall -pedantic
 * Run:             ./pa2 -p X b1 b2 ... bX
 *
 * NOTE: unlike PA1, the parent DOES send messages (TRANSFER, STOP), so it must
 * keep its own write ends open. close_unused_pipes() therefore keeps only each
 * process's own read/write rows and closes everything else.
 */

#include "common.h"
#include "io.h"
#include "ipc.h"
#include "banking.h"
#include "pa2345.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>

#define MAX_CHILDREN 10

/* A recorded balance-change point for the dense-history finalization. */
typedef struct {
    timestamp_t t;
    balance_t   b;
} change_point;

static FILE * event_log_fp;
static FILE * pipes_log_fp;

/* ------------------------------------------------------------------------ */
/* Logging helpers                                                          */
/* ------------------------------------------------------------------------ */

/** Truncates both logs at program start (parent only, before fork). */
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

/** Opens this process's log files in append mode. */
static void open_logs(void) {
    event_log_fp = fopen(events_log, "a");
    pipes_log_fp = fopen(pipes_log, "a");
}

/** Writes a line to both stdout and events.log. */
static void log_msg(const char * s) {
    fputs(s, stdout);
    fflush(stdout);
    if (event_log_fp) {
        fputs(s, event_log_fp);
        fflush(event_log_fp);
    }
}

/** Dumps this process's open read/write fds into pipes.log. */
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

/* ------------------------------------------------------------------------ */
/* Pipe / fork scaffolding                                                  */
/* ------------------------------------------------------------------------ */

static void init_io(io_t * io, int n) {
    io->id = PARENT_ID;
    io->process_cnt = n;
    io->last_from = 0;
    io->inbuf = NULL;
    io->inlen = NULL;
    for (local_id i = 0; i <= MAX_PROCESS_ID; ++i) {
        io->child_pids[i] = -1;
        for (local_id j = 0; j <= MAX_PROCESS_ID; ++j) {
            io->read_fd[i][j] = -1;
            io->write_fd[i][j] = -1;
        }
    }
}

/** Creates one pipe per ordered pair of processes (full mesh). */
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
            io->write_fd[i][j] = p[1]; /* sender i writes */
            io->read_fd[j][i] = p[0];  /* receiver j reads */
        }
    }
    return 0;
}

/**
 * Closes every descriptor that does not belong to this process. Each process
 * keeps ONLY its own write row (write_fd[io->id][*]) and its own read row
 * (read_fd[io->id][*]) open, and closes everything else. The parent (K) keeps
 * its write ends because it sends TRANSFER and STOP to the children.
 */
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

/* ------------------------------------------------------------------------ */
/* Message construction                                                     */
/* ------------------------------------------------------------------------ */

/** Fills a message header: magic, type, payload length and physical time. */
static void msg_set_header(Message * msg, int16_t type, uint16_t payload_len) {
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_type = type;
    msg->s_header.s_payload_len = payload_len;
    msg->s_header.s_local_time = get_physical_time();
}

/* ------------------------------------------------------------------------ */
/* Banking: transfer() and balance-history helpers                          */
/* ------------------------------------------------------------------------ */

/**
 * Sends a TRANSFER order from src to dst and waits for the sink's ACK.
 * Called by bank_robbery() in the parent process.
 */
void transfer(void * parent_data, local_id src, local_id dst, balance_t amount) {
    TransferOrder order;
    order.s_src = src;
    order.s_dst = dst;
    order.s_amount = amount;

    Message msg;
    msg_set_header(&msg, TRANSFER, (uint16_t) sizeof(TransferOrder));
    memcpy(msg.s_payload, &order, sizeof(TransferOrder));
    send(parent_data, src, &msg);

    Message ack;
    receive(parent_data, dst, &ack);
}

/** Appends a balance-change point, guarding point_cnt so it stays <= MAX_T+1. */
static void append_point(timestamp_t t, balance_t b,
                         change_point * points, int * point_cnt) {
    if (*point_cnt <= MAX_T) {
        points[*point_cnt].t = t;
        points[*point_cnt].b = b;
        (*point_cnt)++;
    }
}

/**
 * Handles one TRANSFER message received by a child. The source debits its
 * balance and forwards the (unchanged) message to the sink; the sink credits
 * its balance and ACKs the parent.
 */
static void process_transfer(io_t * io, const Message * msg,
                             balance_t * balance,
                             change_point * points, int * point_cnt) {
    const TransferOrder * order = (const TransferOrder *) msg->s_payload;
    char buf[128];

    if (order->s_src == io->id) {
        timestamp_t t = get_physical_time();
        *balance -= order->s_amount;
        append_point(t, *balance, points, point_cnt);
        snprintf(buf, sizeof buf, log_transfer_out_fmt,
                 (int) t, (int) io->id,
                 (int) order->s_amount, (int) order->s_dst);
        log_msg(buf);
        /* Forward the same TRANSFER (unchanged) to the sink. */
        send(io, order->s_dst, msg);
    } else if (order->s_dst == io->id) {
        timestamp_t t = get_physical_time();
        *balance += order->s_amount;
        append_point(t, *balance, points, point_cnt);
        snprintf(buf, sizeof buf, log_transfer_in_fmt,
                 (int) t, (int) io->id,
                 (int) order->s_amount, (int) order->s_src);
        log_msg(buf);
        /* Acknowledge the parent. */
        Message ack;
        msg_set_header(&ack, ACK, 0);
        send(io, PARENT_ID, &ack);
    }
}

/**
 * Finalizes the dense, gap-filled balance history and sends its USED prefix
 * to the parent as a BALANCE_HISTORY message.
 */
static void send_history(io_t * io, const change_point * points, int point_cnt,
                         timestamp_t stop_t) {
    timestamp_t T = stop_t;
    for (int i = 0; i < point_cnt; ++i) {
        if (points[i].t > T) {
            T = points[i].t;
        }
    }
    /* print_history() requires every s_time < MAX_T, and s_history_len is a
     * uint8_t, so the largest usable timestamp is MAX_T - 1 (length MAX_T). */
    if (T >= MAX_T) {
        T = MAX_T - 1;
    }

    BalanceHistory hist;
    hist.s_id = io->id;
    hist.s_history_len = (uint8_t) (T + 1);

    int pi = 0;
    for (timestamp_t t = 0; t <= T; ++t) {
        while (pi + 1 < point_cnt && points[pi + 1].t <= t) {
            pi++;
        }
        hist.s_history[t].s_time = t;
        hist.s_history[t].s_balance = points[pi].b;
        hist.s_history[t].s_balance_pending_in = 0;
    }

    size_t used = sizeof(local_id) + sizeof(uint8_t) +
                  hist.s_history_len * sizeof(BalanceState);
    Message msg;
    msg_set_header(&msg, BALANCE_HISTORY, (uint16_t) used);
    memcpy(msg.s_payload, &hist, used);
    send(io, PARENT_ID, &msg);
}

/* ------------------------------------------------------------------------ */
/* Child (C) behaviour                                                      */
/* ------------------------------------------------------------------------ */

static int child_work(io_t * io, balance_t initial_balance) {
    int n = io->process_cnt;
    balance_t balance = initial_balance;
    change_point points[MAX_T + 1];
    int point_cnt = 1;
    points[0].t = 0;
    points[0].b = initial_balance;

    char buf[256];
    Message msg;

    /* ---- Phase 1: STARTED ------------------------------------------ */
    snprintf(buf, sizeof buf, log_started_fmt,
             (int) get_physical_time(), (int) io->id,
             (int) getpid(), (int) getppid(), (int) balance);
    log_msg(buf);

    Message started;
    msg_set_header(&started, STARTED, (uint16_t) strlen(buf));
    memcpy(started.s_payload, buf, strlen(buf));
    send_multicast(io, &started);

    for (local_id from = 1; from < n; ++from) {
        if (from == io->id) {
            continue;
        }
        if (receive(io, from, &msg) != 0) {
            return -1;
        }
    }
    snprintf(buf, sizeof buf, log_received_all_started_fmt,
             (int) get_physical_time(), (int) io->id);
    log_msg(buf);

    /* ---- Phase 2: main loop ---------------------------------------- */
    for (;;) {
        if (receive_any(io, &msg) != 0) {
            return -1;
        }
        if (msg.s_header.s_type == TRANSFER) {
            process_transfer(io, &msg, &balance, points, &point_cnt);
        } else if (msg.s_header.s_type == STOP) {
            break;
        }
    }

    /* ---- Phase 3: DONE, history ------------------------------------ */
    timestamp_t stop_t = get_physical_time();

    snprintf(buf, sizeof buf, log_done_fmt,
             (int) get_physical_time(), (int) io->id, (int) balance);
    log_msg(buf);

    Message done;
    msg_set_header(&done, DONE, (uint16_t) strlen(buf));
    memcpy(done.s_payload, buf, strlen(buf));
    send_multicast(io, &done);

    /* Wait for DONE from all OTHER children (n - 2 of them), still
     * dispatching any forwarded TRANSFER that arrives meanwhile. */
    int done_cnt = 0;
    while (done_cnt < n - 2) {
        if (receive_any(io, &msg) != 0) {
            return -1;
        }
        if (msg.s_header.s_type == DONE) {
            done_cnt++;
        } else if (msg.s_header.s_type == TRANSFER) {
            process_transfer(io, &msg, &balance, points, &point_cnt);
        }
    }
    snprintf(buf, sizeof buf, log_received_all_done_fmt,
             (int) get_physical_time(), (int) io->id);
    log_msg(buf);

    send_history(io, points, point_cnt, stop_t);

    return 0;
}

/* ------------------------------------------------------------------------ */
/* Argument parsing (manual, no getopt)                                     */
/* ------------------------------------------------------------------------ */

/**
 * Parses "-p X b1 ... bX". Writes balances[1..X] and returns X, or -1 if the
 * argument is absent/invalid or there are not enough balance args.
 */
static int parse_args(int argc, char * argv[], int balances[MAX_CHILDREN + 1]) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            int x = atoi(argv[i + 1]);
            if (x < 1 || x > MAX_CHILDREN) {
                return -1;
            }
            if (i + 1 + x >= argc) {
                return -1; /* not enough balance arguments */
            }
            for (int k = 1; k <= x; ++k) {
                balances[k] = atoi(argv[i + 1 + k]);
            }
            return x;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------------ */
/* main                                                                     */
/* ------------------------------------------------------------------------ */

int main(int argc, char * argv[]) {
    int balances[MAX_CHILDREN + 1];
    int x = parse_args(argc, argv, balances);
    if (x < 1 || x > MAX_CHILDREN) {
        return 1;
    }
    int n = x + 1; /* parent + X children */

    reset_log_files();

    io_t io;
    init_io(&io, n);
    if (create_pipes(&io) != 0) {
        return 1;
    }

    for (local_id id = 1; id < n; ++id) {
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
            int rc = child_work(&io, (balance_t) balances[id]);
            return rc;
        } else {
            io.child_pids[id] = pid;
        }
    }

    /* Parent (K) keeps its write ends so it can send TRANSFER / STOP. */
    close_unused_pipes(&io);
    if (ipc_init_buffers(&io) != 0) {
        return 1;
    }
    open_logs();
    log_pipes_file(&io);

    /* Wait for STARTED from all X children. */
    {
        Message msg;
        for (int i = 0; i < x; ++i) {
            if (receive_any(&io, &msg) != 0) {
                return 1;
            }
        }
    }

    bank_robbery(&io, (local_id) x);

    /* Multicast STOP to all children. */
    {
        Message stop;
        msg_set_header(&stop, STOP, 0);
        send_multicast(&io, &stop);
    }

    /* Collect DONE and BALANCE_HISTORY from all X children in a single
     * dispatch loop so no message is ever dropped: a child's
     * BALANCE_HISTORY can arrive before the parent has drained all DONE. */
    AllHistory all;
    all.s_history_len = (uint8_t) x;
    int done_cnt = 0;
    int hist_cnt = 0;
    {
        int got[MAX_PROCESS_ID + 1];
        memset(got, 0, sizeof got);
        Message msg;
        while (done_cnt < x || hist_cnt < x) {
            if (receive_any(&io, &msg) != 0) {
                return 1;
            }
            switch (msg.s_header.s_type) {
                case DONE:
                    ++done_cnt;
                    break;
                case BALANCE_HISTORY: {
                    const BalanceHistory * bh =
                        (const BalanceHistory *) msg.s_payload;
                    local_id sid = bh->s_id;
                    if (sid < 1 || sid > x || got[sid] ||
                        bh->s_history_len > MAX_T) {
                        continue;
                    }
                    got[sid] = 1;
                    size_t used = sizeof(local_id) + sizeof(uint8_t) +
                                  bh->s_history_len * sizeof(BalanceState);
                    /* print_history() reads s_history[0 .. s_history_len-1]
                     * and labels each row by that entry's s_id, so store the
                     * histories sequentially rather than by process id. */
                    memcpy(&all.s_history[hist_cnt], msg.s_payload, used);
                    ++hist_cnt;
                    break;
                }
                default:
                    break;
            }
        }
    }

    print_history(&all);

    /* Wait for all children to finish. */
    for (local_id id = 1; id < n; ++id) {
        if (io.child_pids[id] > 0) {
            waitpid(io.child_pids[id], NULL, 0);
        }
    }

    return 0;
}
