#ifndef __IFMO_DISTRIBUTED_CLASS_IO__H
#define __IFMO_DISTRIBUTED_CLASS_IO__H

#include "ipc.h"

#include <sys/types.h>

typedef struct {
    local_id id;
    int      process_cnt;
    int      read_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    int      write_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    local_id last_from;
    pid_t    child_pids[MAX_PROCESS_ID + 1];
} io_t;

#endif
