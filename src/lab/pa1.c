/**
 * @file pa1.c
 * @brief Драйвер лабораторной работы №1.
 *
 * Родительский процесс (локальный id 0) настраивает полносвязную топологию из
 * неименованных каналов, создаёт X дочерних процессов через fork() и далее
 * только следит за ними. Каждый дочерний процесс синхронизируется со всеми
 * остальными процессами с помощью multicast-сообщений STARTED и DONE, как
 * описано в задании.
 *
 * Сборка (Linux):  clang -std=c99 -Wall -pedantic *.c
 * Запуск:          ./pa1 -p X        (X = число дочерних процессов, 1..10)
 */

#include "common.h"
#include "io.h"
#include "ipc.h"
#include "pa1.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>

#define MAX_CHILDREN 10

static FILE * event_log_fp;
static FILE * pipes_log_fp;

/* ------------------------------------------------------------------------ */
/* Вспомогательные функции логирования                                      */
/* ------------------------------------------------------------------------ */

/** Очищает файлы логов перед началом нового запуска. */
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

/** Открывает файлы логов процесса в режиме добавления (append). */
static void open_logs(void) {
    event_log_fp = fopen(events_log, "a");
    pipes_log_fp = fopen(pipes_log, "a");
}

/** Пишет строку в stdout (терминал) и в events.log. */
static void log_msg(const char * s) {
    fputs(s, stdout);
    fflush(stdout);
    if (event_log_fp) {
        fputs(s, event_log_fp);
        fflush(event_log_fp);
    }
}

/** Выводит открытые дескрипторы каналов этого процесса в pipes.log. */
static void log_pipes_file(const io_t * io) {
    if (!pipes_log_fp) {
        return;
    }
    fprintf(pipes_log_fp, "Process %d: read fds:", (int) io->id);
    for (local_id from = 1; from < io->process_cnt; ++from) {
        int fd = io->read_fd[io->id][from];
        if (fd >= 0) {
            fprintf(pipes_log_fp, " %d", fd);
        }
    }
    fprintf(pipes_log_fp, "; write fds:");
    for (local_id to = 1; to < io->process_cnt; ++to) {
        int fd = io->write_fd[io->id][to];
        if (fd >= 0) {
            fprintf(pipes_log_fp, " %d", fd);
        }
    }
    fprintf(pipes_log_fp, "\n");
    fflush(pipes_log_fp);
}

/* ------------------------------------------------------------------------ */
/* Настройка ввода-вывода                                                    */
/* ------------------------------------------------------------------------ */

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

/** Создаёт по одному каналу для каждой упорядоченной пары процессов (сетка). */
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
            io->write_fd[i][j] = p[1]; /* отправитель i пишет */
            io->read_fd[j][i] = p[0];  /* получатель j читает */
        }
    }
    return 0;
}

/**
 * Закрывает все дескрипторы, не принадлежащие этому процессу, т.е. все каналы,
 * где процесс не является ни отправителем, ни получателем. Родитель
 * дополнительно закрывает свои концы записи, так как он никогда не отправляет.
 */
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
    }
}

/** Заполняет заголовок сообщения и копирует строковое тело в буфер. */
static void msg_init(Message * msg, int16_t type, const char * payload) {
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_type = type;
    msg->s_header.s_local_time = 0;
    size_t len = strlen(payload);
    msg->s_header.s_payload_len = (uint16_t) len;
    memcpy(msg->s_payload, payload, len);
}

/* ------------------------------------------------------------------------ */
/* Поведение процесса                                                        */
/* ------------------------------------------------------------------------ */

static int child_work(io_t * io) {
    int n = io->process_cnt;
    char buf[256];
    Message msg;

    /* Фаза 1: сообщить о STARTED и дождаться всех остальных дочерних. */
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

    /* Фаза 2: в этом задании полезной работы нет. */

    /* Фаза 3: сообщить о DONE и дождаться всех остальных дочерних. */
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

/**
 * Разбирает аргумент командной строки "-p X". Возвращает X или -1, если
 * аргумент отсутствует или некорректен. Разбирается вручную (без getopt),
 * чтобы не было предупреждений при `clang -std=c99 -Wall -pedantic`.
 */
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
    int n = x + 1; /* общее число процессов: родитель + X дочерних */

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
            open_logs();
            log_pipes_file(&io);
            int rc = child_work(&io);
            return rc; /* дочерний процесс не должен продолжать цикл fork */
        } else {
            io.child_pids[id] = pid;
        }
    }

    /* Родитель: оставляет только свои концы чтения, затем следит за детьми. */
    close_unused_pipes(&io);
    open_logs();
    log_pipes_file(&io);

    /* Родитель обязан получить STARTED и DONE от каждого ребёнка. */
    for (local_id from = 1; from < n; ++from) {
        Message m;
        if (receive(&io, from, &m) != 0) {
            return 1;
        }
    }
    for (local_id from = 1; from < n; ++from) {
        Message m;
        if (receive(&io, from, &m) != 0) {
            return 1;
        }
    }

    /* Дождаться завершения всех дочерних процессов. */
    for (local_id id = 1; id < n; ++id) {
        if (io.child_pids[id] > 0) {
            waitpid(io.child_pids[id], NULL, 0);
        }
    }

    return 0;
}
