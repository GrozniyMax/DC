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

/* точка изменения баланса, нужна для плотной истории */
typedef struct {
    timestamp_t t;
    balance_t   b;
} change_point;

static FILE * event_log_fp;
static FILE * pipes_log_fp;

/* ------------------------------------------------------------------------ */
/* Логирование                                                              */
/* ------------------------------------------------------------------------ */

/* обнуляем оба лога при старте (только родитель, до fork) */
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

/* открываем логи текущего процесса в режиме дописывания */
static void open_logs(void) {
    event_log_fp = fopen(events_log, "a");
    pipes_log_fp = fopen(pipes_log, "a");
}

/* пишем строку и в stdout, и в events.log */
static void log_msg(const char * s) {
    fputs(s, stdout);
    fflush(stdout);
    if (event_log_fp) {
        fputs(s, event_log_fp);
        fflush(event_log_fp);
    }
}

/* сбрасываем открытые read/write дескрипторы процесса в pipes.log */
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
/* Каналы и fork                                                            */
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

/* одна pipe на каждую упорядоченную пару процессов */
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
            io->write_fd[i][j] = p[1]; /* i пишет */
            io->read_fd[j][i] = p[0];  /* j читает */
        }
    }
    return 0;
}

/* закрываем все чужие дескрипторы. родитель оставляет свои write-концы:
 * он же шлёт TRANSFER и STOP детям. */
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
/* Сообщения                                                                */
/* ------------------------------------------------------------------------ */

static void msg_set_header(Message * msg, int16_t type, uint16_t payload_len) {
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_type = type;
    msg->s_header.s_payload_len = payload_len;
    msg->s_header.s_local_time = get_physical_time();
}

/* ------------------------------------------------------------------------ */
/* transfer() и плотная история баланса                                     */
/* ------------------------------------------------------------------------ */

/* шлём TRANSFER из src в dst и ждём ACK от получателя.
 * вызывает bank_robbery() в родителе. */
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

/* кладём точку изменения баланса, аккуратно чтобы не выйти за MAX_T+1 */
static void append_point(timestamp_t t, balance_t b,
                         change_point * points, int * point_cnt) {
    if (*point_cnt <= MAX_T) {
        points[*point_cnt].t = t;
        points[*point_cnt].b = b;
        (*point_cnt)++;
    }
}

/* ребёнок обработал TRANSFER: источник списывает и шлёт дальше,
 * получатель начисляет и ACK'ает родителю. */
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
        /* пересылаем тот же TRANSFER получателю без изменений */
        send(io, order->s_dst, msg);
    } else if (order->s_dst == io->id) {
        timestamp_t t = get_physical_time();
        *balance += order->s_amount;
        append_point(t, *balance, points, point_cnt);
        snprintf(buf, sizeof buf, log_transfer_in_fmt,
                 (int) t, (int) io->id,
                 (int) order->s_amount, (int) order->s_src);
        log_msg(buf);
        /* подтверждаем родителю */
        Message ack;
        msg_set_header(&ack, ACK, 0);
        send(io, PARENT_ID, &ack);
    }
}

/* собираем плотную историю (с gap-fill) и шлём родителю только
 * использованный префикс. */
static void send_history(io_t * io, const change_point * points, int point_cnt,
                         timestamp_t stop_t) {
    timestamp_t T = stop_t;
    for (int i = 0; i < point_cnt; ++i) {
        if (points[i].t > T) {
            T = points[i].t;
        }
    }
    /* print_history() требует s_time < MAX_T, а s_history_len — uint8_t,
     * так что последний валидный момент времени это MAX_T - 1. */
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
/* Поведение ребёнка (C)                                                    */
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

    /* ---- Фаза 1: STARTED ------------------------------------------- */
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

    /* ---- Фаза 2: основной цикл ------------------------------------- */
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

    /* ---- Фаза 3: DONE и история ------------------------------------ */
    timestamp_t stop_t = get_physical_time();

    snprintf(buf, sizeof buf, log_done_fmt,
             (int) get_physical_time(), (int) io->id, (int) balance);
    log_msg(buf);

    Message done;
    msg_set_header(&done, DONE, (uint16_t) strlen(buf));
    memcpy(done.s_payload, buf, strlen(buf));
    send_multicast(io, &done);

    /* ждём DONE от остальных детей (n-2 штуки), не теряя при этом
     * пересылаемые дальше TRANSFER */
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
/* Разбор аргументов (вручную, без getopt)                                  */
/* ------------------------------------------------------------------------ */

/* парсим "-p X b1 ... bX", заполняем balances[1..X] и возвращаем X.
 * -1, если аргументов не хватает или они невалидны. */
static int parse_args(int argc, char * argv[], int balances[MAX_CHILDREN + 1]) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            int x = atoi(argv[i + 1]);
            if (x < 1 || x > MAX_CHILDREN) {
                return -1;
            }
            if (i + 1 + x >= argc) {
                return -1; /* балансов не хватает */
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
    int n = x + 1; /* родитель + X детей */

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

    /* родитель (K) держит write-концы, чтобы слать TRANSFER и STOP */
    close_unused_pipes(&io);
    if (ipc_init_buffers(&io) != 0) {
        return 1;
    }
    open_logs();
    log_pipes_file(&io);

    /* ждём STARTED от всех X детей */
    {
        Message msg;
        for (int i = 0; i < x; ++i) {
            if (receive_any(&io, &msg) != 0) {
                return 1;
            }
        }
    }

    bank_robbery(&io, (local_id) x);

    /* шлём STOP всем детям */
    {
        Message stop;
        msg_set_header(&stop, STOP, 0);
        send_multicast(&io, &stop);
    }

    /* DONE и BALANCE_HISTORY собираем одним циклом: история ребёнка может
     * прийти раньше, чем родитель вычитает все DONE — разбивать на два
     * отдельных цикла нельзя, потеряем сообщение. */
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
                    /* print_history() идёт по s_history[0..len-1] и подписывает
                     * строку полем s_id записи, поэтому складываем истории
                     * подряд, а не по id процесса. */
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

    /* ждём завершения всех детей */
    for (local_id id = 1; id < n; ++id) {
        if (io.child_pids[id] > 0) {
            waitpid(io.child_pids[id], NULL, 0);
        }
    }

    return 0;
}
