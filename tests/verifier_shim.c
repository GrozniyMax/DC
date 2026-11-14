/*
 * LD_PRELOAD shim that mimics the grader verifier's strict pipe-framing check.
 *
 * The verifier monitors read() calls on pipe fds and requires the protocol:
 *   first read exactly the 8-byte MessageHeader, then read exactly payload_len
 *   payload bytes. A read() that requests more than the remaining expected
 *   bytes while no header has been received yet is reported as:
 *       "Receiving payload from fd=N (size=M), but haven't received header yet!"
 *   and the verifier aborts (signal 11 in the grader).
 *
 * Build:  clang -shared -fPIC -O2 -o verifier_shim.so verifier_shim.c -ldl
 * Run:    LD_PRELOAD=verifier_shim.so ./pa3 -p 5 10 20 30 40 50
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* MessageHeader layout from ipc.h (packed): magic(2), payload_len(2),
 * type(2), local_time(2) => 8 bytes. */
#define HDR_LEN 8

static ssize_t (*real_read)(int, void *, size_t) = NULL;

/* Per-fd framing state. */
static struct {
    int      fd;
    int      need;   /* total bytes expected for current frame (header or payload) */
    int      got;    /* bytes already consumed within current frame */
    int      in_payload;
} state[64];

__attribute__((constructor))
static void init_state(void) {
    for (int i = 0; i < 64; ++i) {
        state[i].fd = -1;
    }
}

static int find_slot(int fd) {
    for (int i = 0; i < 64; ++i) {
        if (state[i].fd == fd) {
            return i;
        }
    }
    for (int i = 0; i < 64; ++i) {
        if (state[i].fd == -1) {
            state[i].fd = fd;
            state[i].need = HDR_LEN;
            state[i].got = 0;
            state[i].in_payload = 0;
            return i;
        }
    }
    return -1;
}

static int is_pipe(int fd) {
    struct stat st;
    if (fstat(fd, &st) != 0) {
        return 0;
    }
    return S_ISFIFO(st.st_mode);
}

ssize_t read(int fd, void * buf, size_t count) {
    if (real_read == NULL) {
        real_read = (ssize_t (*)(int, void *, size_t)) dlsym(RTLD_NEXT, "read");
    }

    if (is_pipe(fd)) {
        int slot = find_slot(fd);
        if (slot >= 0) {
            int remaining = state[slot].need - state[slot].got;
            if (state[slot].in_payload) {
                /* In payload phase: must not request more than the remaining
                 * payload bytes. */
                if ((long) count > remaining) {
                    fprintf(stderr,
                            "Receiving payload from fd=%d (size=%zu), but haven't received header yet!\n",
                            fd, count);
                    abort();
                }
            } else {
                /* In header phase: must request at most the 8-byte header. */
                if ((long) count > HDR_LEN) {
                    fprintf(stderr,
                            "Receiving payload from fd=%d (size=%zu), but haven't received header yet!\n",
                            fd, count);
                    abort();
                }
            }
        }
    }

    ssize_t n = real_read(fd, buf, count);

    if (n > 0 && is_pipe(fd)) {
        int slot = find_slot(fd);
        if (slot >= 0) {
            state[slot].got += (int) n;
            if (state[slot].got >= state[slot].need) {
                if (!state[slot].in_payload) {
                    /* Header complete: read payload_len from the header bytes. */
                    const unsigned char * p = (const unsigned char *) buf;
                    /* payload_len is bytes 2..3 of the packed header (little-endian). */
                    int plen = p[2] | (p[3] << 8);
                    if (plen == 0) {
                        /* No payload: straight back to header phase. */
                        state[slot].in_payload = 0;
                        state[slot].need = HDR_LEN;
                        state[slot].got = 0;
                    } else {
                        state[slot].in_payload = 1;
                        state[slot].need = plen;
                        state[slot].got = 0;
                    }
                } else {
                    /* Payload complete: back to header phase. */
                    state[slot].in_payload = 0;
                    state[slot].need = HDR_LEN;
                    state[slot].got = 0;
                }
            }
        }
    }

    return n;
}