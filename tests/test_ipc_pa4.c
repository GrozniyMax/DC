#define _POSIX_C_SOURCE 200809L
#include "io.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void init(io_t * io, local_id id) {
    memset(io, 0, sizeof *io);
    io->process_cnt = 4;
    io->id = id;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            io->read_fd[i][j] = io->write_fd[i][j] = -1;
        }
    }
    assert(ipc_init_buffers(io) == 0);
}

static Message message(timestamp_t time, const char * payload) {
    Message msg;
    memset(&msg, 0, sizeof msg);
    msg.s_header.s_magic = MESSAGE_MAGIC;
    msg.s_header.s_type = STARTED;
    msg.s_header.s_local_time = time;
    msg.s_header.s_payload_len = (uint16_t) strlen(payload);
    memcpy(msg.s_payload, payload, strlen(payload));
    return msg;
}

int main(void) {
    io_t sender, receiver;
    init(&sender, 1);
    init(&receiver, 2);
    int channel[2];
    assert(pipe(channel) == 0);
    sender.write_fd[1][2] = channel[1];
    receiver.read_fd[2][1] = channel[0];
    Message first = message(100, "first");
    Message second = message(50, "second");
    assert(send(&sender, 2, &first) == 0);
    assert(fcntl(channel[1], F_GETFL) & O_NONBLOCK);
    assert(send(&sender, 2, &second) == 0);
    Message received;
    assert(receive(&receiver, 1, &received) == 0);
    assert(memcmp(&first, &received, sizeof(MessageHeader) + 5) == 0);
    assert(get_lamport_time() == 101);
    assert(fcntl(channel[0], F_GETFL) & O_NONBLOCK);
    assert(receive_any(&receiver, &received) == 0);
    assert(receiver.last_from == 1);
    assert(memcmp(&second, &received, sizeof(MessageHeader) + 6) == 0);
    assert(get_lamport_time() == 102);
    assert(lamport_send_time() == 103);
    close(channel[0]);
    close(channel[1]);

    assert(pipe(channel) == 0);
    receiver.read_fd[2][1] = channel[0];
    Message fragmented = message(200, "fragmented payload");
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(channel[0]);
        const char * bytes = (const char *) &fragmented;
        size_t length = sizeof(MessageHeader) + fragmented.s_header.s_payload_len;
        struct timespec delay = {0, 1000000};
        /* Передаём отдельно фрагмент заголовка, затем заголовок и часть тела. */
        assert(write(channel[1], bytes, 3) == 3);
        nanosleep(&delay, NULL);
        assert(write(channel[1], bytes + 3, 7) == 7);
        nanosleep(&delay, NULL);
        assert(write(channel[1], bytes + 10, length - 10) == (ssize_t) length - 10);
        close(channel[1]);
        _exit(0);
    }
    close(channel[1]);
    assert(receive_any(&receiver, &received) == 0);
    assert(receiver.last_from == 1);
    assert(memcmp(&fragmented, &received,
                  sizeof(MessageHeader) + fragmented.s_header.s_payload_len) == 0);
    assert(get_lamport_time() == 201);
    assert(receive(&receiver, 1, &received) != 0); /* EOF, а не зависание. */
    int status;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    int channels[4][2];
    for (local_id id = 0; id < 4; ++id) {
        if (id == sender.id) {
            continue;
        }
        assert(pipe(channels[id]) == 0);
        sender.write_fd[1][id] = channels[id][1];
    }
    assert(send_multicast(&sender, &first) == 0);
    for (local_id id = 0; id < 4; ++id) {
        if (id == sender.id) {
            continue;
        }
        assert(read(channels[id][0], &received, sizeof received) ==
               (ssize_t) (sizeof(MessageHeader) + first.s_header.s_payload_len));
        assert(memcmp(&first, &received, sizeof(MessageHeader) + 5) == 0);
        close(channels[id][0]);
        close(channels[id][1]);
    }
    free(sender.inbuf);
    free(sender.inlen);
    free(receiver.inbuf);
    free(receiver.inlen);
    puts("PASS: nonblocking pipes, framing, FIFO, Lamport clocks, EOF and multicast");
    return 0;
}
