#ifndef __IFMO_DISTRIBUTED_CLASS_IO__H
#define __IFMO_DISTRIBUTED_CLASS_IO__H

#include "ipc.h"
#include <stddef.h>
#include <sys/types.h>

/* дескрипторы: read_fd[мой][чужой] и write_fd[мой][чужой] */
typedef struct {
    local_id id;          /* 0 — родитель/координатор */
    int      process_cnt;
    int      read_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    int      write_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    local_id last_from;   /* курсор round-robin для receive_any */
    pid_t    child_pids[MAX_PROCESS_ID + 1];
    char   * inbuf;
    size_t * inlen;
} io_t;

int ipc_init_buffers(io_t * io);

#endif
