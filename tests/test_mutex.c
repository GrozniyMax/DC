/* Проверяем сам протокол, подменяя только транспорт сообщений. */
#define main pa5_main
#include "../lab/pa5.c"
#undef main

#include <assert.h>

static Message incoming[4];
static local_id sources[4];
static int incoming_count;
static int received_count;
static Message sent[16];
static local_id destinations[16];
static int sent_count;

int __wrap_send(void * self, local_id dst, const Message * msg) {
    (void) self;
    assert(sent_count < 16);
    destinations[sent_count] = dst;
    sent[sent_count++] = *msg;
    return 0;
}

int __wrap_receive_any(void * self, Message * msg) {
    io_t * io = self;
    assert(received_count < incoming_count);
    io->last_from = sources[received_count];
    *msg = incoming[received_count++];
    return 0;
}

static void reset(io_t * io) {
    init_io(io, 4);
    io->id = 2;
    incoming_count = received_count = sent_count = 0;
}

static void enqueue(local_id from, int16_t type, timestamp_t time) {
    assert(incoming_count < 4);
    Message * msg = &incoming[incoming_count];
    memset(msg, 0, sizeof *msg);
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_type = type;
    msg->s_header.s_local_time = time;
    sources[incoming_count++] = from;
}

static void check_reply(int index, local_id to) {
    assert(destinations[index] == to);
    assert(sent[index].s_header.s_magic == MESSAGE_MAGIC);
    assert(sent[index].s_header.s_type == CS_REPLY);
    assert(sent[index].s_header.s_payload_len == 0);
}

static void check_priority(timestamp_t own, local_id from,
                           timestamp_t remote, int deferred) {
    io_t io;
    reset(&io);
    io.request_time = own;
    enqueue(from, CS_REQUEST, remote);
    assert(handle_message(&io) == 0);
    assert(io.request_time == own);
    assert(io.deferred[from] == deferred);
    assert(sent_count == !deferred);
    if (!deferred) {
        check_reply(0, from);
    }
    assert(release_cs(&io) == 0);
    assert(io.request_time == NO_REQUEST);
    assert(!io.deferred[from]);
    assert(sent_count == 1);
    check_reply(0, from);
    /* Повторный выход не рассылает ни RELEASE, ни лишние REPLY. */
    assert(release_cs(&io) == 0);
    assert(sent_count == 1);
}

int main(void) {
    check_priority(NO_REQUEST, 1, 10, 0);
    check_priority(10, 1, 9, 0);
    check_priority(10, 1, 11, 1);
    check_priority(10, 1, 10, 0);
    check_priority(10, 3, 10, 1);

    io_t io;
    reset(&io);
    io.request_time = 10;
    io.deferred[1] = io.deferred[3] = 1;
    assert(release_cs(&io) == 0);
    assert(sent_count == 2);
    check_reply(0, 1);
    check_reply(1, 3);
    assert(!io.deferred[1] && !io.deferred[3]);

    reset(&io);
    assert(!can_enter_cs(&io));
    io.replies[1] = 1;
    assert(!can_enter_cs(&io));
    io.replies[3] = 1;
    assert(can_enter_cs(&io));
    enqueue(1, CS_REPLY, 20);
    enqueue(3, DONE, 21);
    /* Новый запрос должен сбросить ответы на предыдущий запрос. */
    assert(request_cs(&io) == 0);
    assert(received_count == 2);
    assert(io.replies[1] && !io.replies[3] && io.done[3]);
    assert(sent_count == 2);
    for (int i = 0; i < sent_count; ++i) {
        assert(destinations[i] == (i == 0 ? 1 : 3));
        assert(sent[i].s_header.s_type == CS_REQUEST);
        assert(sent[i].s_header.s_payload_len == 0);
        assert(sent[i].s_header.s_local_time == io.request_time);
    }
    assert(release_cs(&io) == 0);
    assert(sent_count == 2);
    /* Закончив работу, процесс продолжает отвечать на запросы. */
    enqueue(1, CS_REQUEST, 30);
    assert(handle_message(&io) == 0);
    assert(sent_count == 3);
    check_reply(2, 1);

    puts("PASS: Ricart-Agrawala priorities, deferred replies, request and DONE handling");
    return 0;
}
