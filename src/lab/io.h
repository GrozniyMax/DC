#ifndef __IFMO_DISTRIBUTED_CLASS_IO__H
#define __IFMO_DISTRIBUTED_CLASS_IO__H

#include "ipc.h"
#include <stddef.h>
#include <sys/types.h>

typedef struct {
    local_id id;                            /* this process's id (0 = parent/K) */
    int      process_cnt;                   /* total number of processes (N) */
    int      read_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    int      write_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    local_id last_from;                     /* round-robin cursor for receive_any */
    pid_t    child_pids[MAX_PROCESS_ID + 1];
    char   * inbuf;                         /* reassembly buffers, one MAX_MESSAGE_LEN block per sender */
    size_t * inlen;                         /* valid bytes buffered per sender channel */
} io_t;

/* Allocate per-channel reassembly buffers. Must be called once per process
 * after fork(), once io->id is set. Returns 0 on success, -1 on failure. */
int ipc_init_buffers(io_t * io);

#endif
