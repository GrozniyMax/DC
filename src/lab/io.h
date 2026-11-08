#ifndef __IFMO_DISTRIBUTED_CLASS_IO__H
#define __IFMO_DISTRIBUTED_CLASS_IO__H

#include "ipc.h"
#include <stddef.h>
#include <sys/types.h>

typedef struct {
    local_id id;          /* id процесса: 0 — родитель/координатор */
    int      process_cnt; /* всего процессов, N */
    int      read_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    int      write_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    local_id last_from;   /* курсор round-robin для receive_any */
    pid_t    child_pids[MAX_PROCESS_ID + 1];
    char   * inbuf; /* сборка сообщений: по одному блоку MAX_MESSAGE_LEN на отправителя */
    size_t * inlen; /* сколько байт уже накопилось по каждому каналу */
} io_t;

/* читаемые/записываемые дескрипторы: read_fd[мой][чужой] и write_fd[мой][чужой] */

/* Выделить буферы сборки сообщений. Звать один раз в каждом процессе после
 * fork(), когда io->id уже проставлен. 0 — ок, -1 — ошибка. */
int ipc_init_buffers(io_t * io);

#endif
