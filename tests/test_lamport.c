/* Проверяем реальный протокол ЛР4, подменяя только транспорт. */
#define main pa4_main
#include "../lab/pa4.c"
#undef main

#include <assert.h>

static Message incoming[32];
static local_id sources[32];
static int incoming_count;
static int received_count;
static Message sent[64];
static local_id destinations[64];
static int sent_count;

int __wrap_send(void * self, local_id dst, const Message * msg) {
    (void) self;
    assert(sent_count < 64);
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
    assert(incoming_count < 32);
    Message * msg = &incoming[incoming_count];
    memset(msg, 0, sizeof *msg);
    msg->s_header.s_magic = MESSAGE_MAGIC;
    msg->s_header.s_type = type;
    msg->s_header.s_local_time = time;
    sources[incoming_count++] = from;
}

static void check_sent(int index, local_id to, int16_t type) {
    assert(destinations[index] == to);
    assert(sent[index].s_header.s_magic == MESSAGE_MAGIC);
    assert(sent[index].s_header.s_type == type);
    assert(sent[index].s_header.s_payload_len == 0);
}

static void check_priority(timestamp_t own, local_id from,
                           timestamp_t remote, int allowed) {
    io_t io;
    reset(&io);
    io.requests[io.id] = own;
    io.replies[1] = io.replies[3] = 1;
    enqueue(from, CS_REQUEST, remote);
    assert(handle_message(&io) == 0);
    assert(io.requests[from] == remote);
    /* Даже при приоритете собственного запроса ответ отправляется сразу. */
    assert(sent_count == 1);
    check_sent(0, from, CS_REPLY);
    assert(can_enter_cs(&io) == allowed);
    enqueue(from, CS_RELEASE, remote + 1);
    assert(handle_message(&io) == 0);
    assert(io.requests[from] == NO_REQUEST);
    assert(can_enter_cs(&io));
}

int main(void) {
    check_priority(10, 1, 9, 0);
    check_priority(10, 1, 11, 1);
    check_priority(10, 1, 10, 0);
    check_priority(10, 3, 10, 1);

    io_t io;
    reset(&io);
    assert(!can_enter_cs(&io));
    io.requests[io.id] = 10;
    assert(!can_enter_cs(&io));
    io.replies[1] = 1;
    assert(!can_enter_cs(&io));
    io.replies[3] = 1;
    assert(can_enter_cs(&io));
    assert(release_cs(&io) == 0);
    assert(io.requests[io.id] == NO_REQUEST);
    assert(sent_count == 2);
    check_sent(0, 1, CS_RELEASE);
    check_sent(1, 3, CS_RELEASE);
    assert(sent[0].s_header.s_local_time == sent[1].s_header.s_local_time);

    reset(&io);
    io.replies[1] = io.replies[3] = 1;
    timestamp_t expected = get_lamport_time() + 1;
    enqueue(1, CS_REQUEST, expected);
    enqueue(1, CS_REPLY, expected + 1);
    enqueue(3, CS_REPLY, expected + 1);
    enqueue(1, CS_RELEASE, expected + 2);
    /* Старые ответы сбрасываются. Одних новых ответов недостаточно:
       запрос с меньшим ID должен сначала покинуть очередь. */
    assert(request_cs(&io) == 0);
    assert(received_count == 4);
    assert(io.requests[io.id] == expected);
    assert(io.requests[1] == NO_REQUEST);
    assert(sent_count == 3);
    check_sent(0, 1, CS_REQUEST);
    check_sent(1, 3, CS_REQUEST);
    check_sent(2, 1, CS_REPLY);
    assert(sent[0].s_header.s_local_time == expected);
    assert(sent[1].s_header.s_local_time == expected);
    assert(release_cs(&io) == 0);
    check_sent(3, 1, CS_RELEASE);
    check_sent(4, 3, CS_RELEASE);

    reset(&io);
    enqueue(1, DONE, 20);
    enqueue(3, CS_REPLY, 21);
    assert(request_cs(&io) == 0);
    assert(io.done[1] && !io.replies[1]);
    assert(release_cs(&io) == 0);
    enqueue(3, CS_REQUEST, 30);
    assert(handle_message(&io) == 0);
    check_sent(4, 3, CS_REPLY);
    enqueue(3, CS_RELEASE, 31);
    enqueue(3, DONE, 32);
    assert(handle_message(&io) == 0);
    assert(handle_message(&io) == 0);
    assert(all_done(&io));

    puts("PASS: Lamport queue, ties, immediate replies, RELEASE, reply reset and DONE");
    return 0;
}
