/*
 * Неблокирующий IPC: по одной однонаправленной pipe на упорядоченную пару
 * процессов, все дескрипторы в O_NONBLOCK. receive()/receive_any() крутятся
 * в busy-poll, пока не соберут полное сообщение (заголовок + точный payload).
 * Никаких select/poll/потоков/разделяемой памяти.
 */

#include "ipc.h"
#include "io.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* длина сообщения: заголовок плюс реальный payload */
static size_t get_message_len(const Message * msg) {
    return sizeof(MessageHeader) + msg->s_header.s_payload_len;
}

/* переключаем дескриптор в O_NONBLOCK (идемпотентно) */
static int set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return -1;
    }
    return 0;
}

/* выгребаем доступные байты из канала `from` в его буфер. на EOF ставим
 * read-fd в -1, чтобы больше не качать этот канал и не крутиться вечно. */
static void pump_channel(io_t * io, local_id from) {
    if (from < 0 || from >= io->process_cnt || from == io->id) {
        return;
    }
    int fd = io->read_fd[io->id][from];
    if (fd < 0) {
        return; /* канал уже закрыт */
    }
    if (set_nonblocking(fd) != 0) {
        return; /* не смогли включить nonblock; пропускаем раунд */
    }
    size_t block_off = (size_t) from * MAX_MESSAGE_LEN;
    for (;;) {
        size_t used = io->inlen[from];
        if (used >= MAX_MESSAGE_LEN) {
            break; /* буфер канала заполнен */
        }
        ssize_t n = read(fd, io->inbuf + block_off + used, MAX_MESSAGE_LEN - used);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            /* EAGAIN/EWOULDBLOCK (или любая ошибка): данных сейчас нет,
             * прекращаем качать этот канал */
            break;
        }
        if (n == 0) {
            /* EOF: отправитель закрыл write-конец. помечаем канал закрытым
             * и освобождаем дескриптор. */
            close(fd);
            io->read_fd[io->id][from] = -1;
            break;
        }
        io->inlen[from] = used + (size_t) n;
    }
}

/* если в канале `from` накопилось целое сообщение — копируем в *msg,
 * сдвигаем хвост к началу блока и возвращаем 1, иначе 0 */
static int extract_message(io_t * io, local_id from, Message * msg) {
    if (from < 0 || from >= io->process_cnt) {
        return 0;
    }
    size_t used = io->inlen[from];
    if (used < sizeof(MessageHeader)) {
        return 0;
    }
    size_t block_off = (size_t) from * MAX_MESSAGE_LEN;
    const MessageHeader * hdr = (const MessageHeader *) (io->inbuf + block_off);
    size_t total = sizeof(MessageHeader) + hdr->s_payload_len;
    if (total > used) {
        return 0; /* сообщение ещё не пришло целиком */
    }
    memcpy(msg, io->inbuf + block_off, total);
    size_t remaining = used - total;
    if (remaining > 0) {
        memmove(io->inbuf + block_off, io->inbuf + block_off + total, remaining);
    }
    io->inlen[from] = remaining;
    return 1;
}

int ipc_init_buffers(io_t * io) {
    size_t n = (size_t) io->process_cnt;
    char * inbuf = malloc(n * MAX_MESSAGE_LEN);
    if (inbuf == NULL) {
        return -1;
    }
    size_t * inlen = calloc(n, sizeof(size_t));
    if (inlen == NULL) {
        free(inbuf);
        return -1;
    }
    io->inbuf = inbuf;
    io->inlen = inlen;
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
    if (set_nonblocking(fd) != 0) {
        return -1;
    }
    const char * p = (const char *) msg;
    size_t len = get_message_len(msg);
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, p + done, len - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                continue; /* pipe временно полна: пробуем ещё */
            }
            return -1;
        }
        done += (size_t) n;
    }
    return 0;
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
    for (;;) {
        if (io->read_fd[io->id][from] >= 0) {
            pump_channel(io, from);
        }
        if (extract_message(io, from, msg)) {
            return 0;
        }
        /* канал закрыт (EOF) и сообщений в буфере нет — читать больше нечего */
        if (io->read_fd[io->id][from] < 0) {
            return -1;
        }
    }
}

int receive_any(void * self, Message * msg) {
    io_t * io = (io_t *) self;
    int n = io->process_cnt;
    local_id from = io->last_from;
    for (;;) {
        for (int k = 0; k < n; ++k) {
            from = (local_id) ((from + 1) % n);
            if (from == io->id) {
                continue;
            }
            if (io->read_fd[io->id][from] >= 0) {
                pump_channel(io, from);
            }
            if (extract_message(io, from, msg)) {
                io->last_from = from;
                return 0;
            }
        }
    }
}
