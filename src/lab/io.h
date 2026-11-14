#ifndef __IFMO_DISTRIBUTED_CLASS_IO__H
#define __IFMO_DISTRIBUTED_CLASS_IO__H

#include "ipc.h"
#include <stddef.h>
#include <sys/types.h>

typedef struct {
    local_id id;
    int      process_cnt;
    int      read_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];  /* read_fd[i][j] — i читает из j */
    int      write_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1]; /* write_fd[i][j] — i пишет в j */
    local_id last_from;   /* курсор обхода в receive_any */
    pid_t    child_pids[MAX_PROCESS_ID + 1];
    char   * inbuf;   /* буферы пересборки, по MAX_MESSAGE_LEN на отправителя */
    size_t * inlen;   /* сколько байт уже накопилось в inbuf */
} io_t;

int ipc_init_buffers(io_t * io);
timestamp_t get_lamport_time(void);
timestamp_t lamport_send_time(void);

#endif
