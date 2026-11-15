#include "io.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

ssize_t __real_read(int fd, void * buf, size_t count);
ssize_t __real_write(int fd, const void * buf, size_t count);

static int read_fd = -1;
static int write_fd = -1;
static int fail_fd = -1;
static int read_interrupted;
static int write_interrupted;

ssize_t __wrap_read(int fd, void * buf, size_t count) {
    if (fd == read_fd) {
        if (!read_interrupted) {
            read_interrupted = 1;
            errno = EINTR;
            return -1;
        }
        if (count > 5) {
            count = 5;
        }
    }
    return __real_read(fd, buf, count);
}

ssize_t __wrap_write(int fd, const void * buf, size_t count) {
    if (fd == fail_fd) {
        errno = EIO;
        return -1;
    }
    if (fd == write_fd) {
        if (!write_interrupted) {
            write_interrupted = 1;
            errno = EINTR;
            return -1;
        }
        if (count > 7) {
            count = 7;
        }
    }
    return __real_write(fd, buf, count);
}

static void init_io(io_t * io, local_id id, int count) {
    memset(io, 0, sizeof *io);
    io->id = id;
    io->process_cnt = count;
    for (int i = 0; i <= MAX_PROCESS_ID; ++i) {
        for (int j = 0; j <= MAX_PROCESS_ID; ++j) {
            io->read_fd[i][j] = -1;
            io->write_fd[i][j] = -1;
        }
    }
}

static void make_message(Message * msg, size_t length) {
    memset(msg, 0xa5, sizeof *msg);
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_payload_len = (uint16_t) length;
    msg->s_header.s_type = STARTED;
    msg->s_header.s_local_time = 0;
    for (size_t i = 0; i < length; ++i) {
        msg->s_payload[i] = (char) (i % 251);
    }
}

static int test_messages(void) {
    io_t sender, receiver;
    init_io(&sender, 1, 3);
    init_io(&receiver, 2, 3);
    int channel[2];
    CHECK(pipe(channel) == 0);
    sender.write_fd[1][2] = channel[1];
    receiver.read_fd[2][1] = channel[0];
    read_fd = channel[0];
    write_fd = channel[1];
    const size_t lengths[] = {0, 1, 257, MAX_PAYLOAD_LEN};
    for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
        Message sent, received;
        make_message(&sent, lengths[i]);
        memset(&received, 0x5a, sizeof received);
        CHECK(send(&sender, 2, &sent) == 0);
        CHECK(receive(&receiver, 1, &received) == 0);
        CHECK(memcmp(&sent, &received, sizeof(MessageHeader) + lengths[i]) == 0);
    }
    CHECK(read_interrupted && write_interrupted);
    int flags = fcntl(channel[0], F_GETFL);
    CHECK(flags >= 0 && fcntl(channel[0], F_SETFL, flags | O_NONBLOCK) == 0);
    char extra;
    CHECK(__real_read(channel[0], &extra, 1) == -1 && errno == EAGAIN);
    read_fd = write_fd = -1;
    close(channel[0]);
    close(channel[1]);
    return 0;
}

static int test_multicast(void) {
    io_t sender;
    init_io(&sender, 2, 4);
    int channels[4][2];
    Message sent;
    make_message(&sent, 17);
    for (int id = 0; id < 4; ++id) {
        if (id != 2) {
            CHECK(pipe(channels[id]) == 0);
            sender.write_fd[2][id] = channels[id][1];
        }
    }
    CHECK(send_multicast(&sender, &sent) == 0);
    for (int id = 0; id < 4; ++id) {
        if (id != 2) {
            io_t receiver;
            init_io(&receiver, (local_id) id, 4);
            receiver.read_fd[id][2] = channels[id][0];
            Message received;
            CHECK(receive(&receiver, 2, &received) == 0);
            CHECK(memcmp(&sent, &received, sizeof(MessageHeader) + 17) == 0);
        }
    }
    fail_fd = channels[1][1];
    CHECK(send_multicast(&sender, &sent) != 0);
    fail_fd = -1;
    int flags = fcntl(channels[3][0], F_GETFL);
    CHECK(flags >= 0 && fcntl(channels[3][0], F_SETFL, flags | O_NONBLOCK) == 0);
    char extra;
    CHECK(__real_read(channels[3][0], &extra, 1) == -1 && errno == EAGAIN);
    for (int id = 0; id < 4; ++id) {
        if (id != 2) {
            close(channels[id][0]);
            close(channels[id][1]);
        }
    }
    return 0;
}

static int test_receive_errors(void) {
    io_t io;
    init_io(&io, 1, 3);
    Message msg;
    make_message(&msg, 10);
    const size_t lengths[] = {0, 3, sizeof(MessageHeader) + 2};
    for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
        int channel[2];
        CHECK(pipe(channel) == 0);
        io.read_fd[1][2] = channel[0];
        CHECK(__real_write(channel[1], &msg, lengths[i]) == (ssize_t) lengths[i]);
        close(channel[1]);
        CHECK(receive(&io, 2, &msg) != 0);
        close(channel[0]);
    }
    const local_id invalid[] = {-1, 1, 3};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        CHECK(send(&io, invalid[i], &msg) != 0);
        CHECK(receive(&io, invalid[i], &msg) != 0);
    }
    CHECK(send(&io, 0, &msg) != 0);
    CHECK(receive(&io, 0, &msg) != 0);
    return 0;
}

static int test_receive_any(void) {
    io_t io;
    init_io(&io, 1, 3);
    Message msg;
    make_message(&msg, 11);
    int channels[3][2];
    for (int from = 0; from < 3; from += 2) {
        CHECK(pipe(channels[from]) == 0);
        io.read_fd[1][from] = channels[from][0];
        CHECK(__real_write(channels[from][1], &msg, sizeof(MessageHeader) + 11) ==
              (ssize_t) sizeof(MessageHeader) + 11);
    }
    Message received;
    CHECK(receive_any(&io, &received) == 0 && io.last_from == 2);
    CHECK(memcmp(&msg, &received, sizeof(MessageHeader) + 11) == 0);
    CHECK(receive_any(&io, &received) == 0 && io.last_from == 0);
    close(channels[2][1]);
    CHECK(__real_write(channels[0][1], &msg, sizeof(MessageHeader) + 11) ==
          (ssize_t) sizeof(MessageHeader) + 11);
    CHECK(receive_any(&io, &received) == 0 && io.last_from == 0);
    close(channels[0][1]);
    CHECK(receive_any(&io, &received) != 0);
    close(channels[0][0]);
    close(channels[2][0]);
    return 0;
}

int main(void) {
    CHECK(test_messages() == 0);
    CHECK(test_multicast() == 0);
    CHECK(test_receive_errors() == 0);
    CHECK(test_receive_any() == 0);
    puts("IPC: messages, short I/O, EINTR, multicast, EOF and ready-channel rotation passed");
    return 0;
}
