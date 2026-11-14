/**
 * @file ipc.c
 * @brief Реализация интерфейса обмена сообщениями, объявленного в ipc.h.
 *
 * Библиотека построена поверх однонаправленных неименованных каналов. Для
 * каждой упорядоченной пары процессов (отправитель, получатель) создаётся один
 * канал; процесс пишет в канал через свой конец записи и читает из каналов
 * через принадлежащие ему концы чтения.
 */

#include "ipc.h"
#include "io.h"

#include <errno.h>
#include <unistd.h>

/** Полная длина сообщения в байтах: заголовок плюс реальное тело. */
static size_t get_message_len(const Message * msg) {
    return sizeof(MessageHeader) + msg->s_header.s_payload_len;
}

/** Читает ровно @p len байт из @p fd, повторяя при коротких чтениях и EINTR. */
static int read_full(int fd, void * buf, size_t len) {
    char * p = (char *) buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, p + got, len - got);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1; /* неожиданный конец файла (EOF) */
        }
        got += (size_t) n;
    }
    return 0;
}

/** Пишет ровно @p len байт в @p fd, повторяя при коротких записях и EINTR. */
static int write_full(int fd, const void * buf, size_t len) {
    const char * p = (const char *) buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        done += (size_t) n;
    }
    return 0;
}

int send(void * self, local_id dst, const Message * msg) {
    io_t * io = (io_t *) self;
    if (dst < 0 || dst >= io->process_cnt || dst == io->id) {
        return -1;
    }
    int fd = io->write_fd[io->id][dst];
    if (fd < 0) {
        return -1;
    }
    return write_full(fd, msg, get_message_len(msg));
}

int send_multicast(void * self, const Message * msg) {
    io_t * io = (io_t *) self;
    int n = io->process_cnt;
    for (local_id dst = 0; dst < n; ++dst) {
        if (dst == io->id) {
            continue;
        }
        if (send(self, dst, msg) != 0) {
            return -1;
        }
    }
    return 0;
}

int receive(void * self, local_id from, Message * msg) {
    io_t * io = (io_t *) self;
    if (from < 0 || from >= io->process_cnt || from == io->id) {
        return -1;
    }
    int fd = io->read_fd[io->id][from];
    if (fd < 0) {
        return -1;
    }
    if (read_full(fd, msg, sizeof(MessageHeader)) < 0) {
        return -1;
    }
    if (read_full(fd, msg->s_payload, msg->s_header.s_payload_len) < 0) {
        return -1;
    }
    return 0;
}

int receive_any(void * self, Message * msg) {
    io_t * io = (io_t *) self;
    int n = io->process_cnt;
    local_id from = io->last_from;
    for (int k = 0; k < n; ++k) {
        from = (local_id) ((from + 1) % n);
        if (from == io->id) {
            continue;
        }
        if (receive(self, from, msg) == 0) {
            io->last_from = from;
            return 0;
        }
    }
    return -1;
}
