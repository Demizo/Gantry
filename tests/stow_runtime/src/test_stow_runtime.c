/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gantry/error.h>
#include <gantry/event.h>
#include <gantry/memory.h>
#include <gantry/stow/stow_connection.h>
#include <gantry/stow/stow_runtime.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/ztest.h>

#define TEST_QUEUE_SIZE 4
#define TEST_BUF_COUNT 8
#define TEST_BUF_SIZE 16
#define TEST_EVENT_ID 0x7E57

#define CONNECTION_A (&connections[0])
#define CONNECTION_B (&connections[1])
#define CONNECTION_C (&connections[2])

/**
 * @brief What an input carried, kept after it was handed back
 */
struct taken
{
    enum stow_runtime_input_kind kind;
    struct stow_connection* connection;
    struct stow_session* session;
    uint32_t value; /* First byte of the buffer, the event's ID, or the work's argument */
};

struct test_session
{
    struct stow_session session;
};

NET_BUF_POOL_DEFINE(message_pool, TEST_BUF_COUNT, TEST_BUF_SIZE, 0, NULL);
DEFINE_EVENT_TYPE(TEST_EVENT_ID, test_event, NULL);

static struct test_session sessions[2];
static struct test_session fresh_sessions[1];
static struct stow_connection connections[3];

STOW_RUNTIME_DEFINE(runtime, sessions, session, TEST_QUEUE_SIZE);
STOW_RUNTIME_DEFINE(fresh, fresh_sessions, session, TEST_QUEUE_SIZE);

static struct net_buf* message(uint8_t first)
{
    struct net_buf* buf = net_buf_alloc(&message_pool, K_NO_WAIT);
    zassert_not_null(buf);
    net_buf_add_u8(buf, first);
    return buf;
}

static void deliver(struct stow_runtime* on, struct stow_connection* connection, uint8_t first)
{
    struct net_buf* buf = message(first);
    stow_runtime_receive(on, connection, buf);
    net_buf_unref(buf);
}

static int post(struct stow_connection* connection, uint32_t arg)
{
    return stow_runtime_post(&runtime, connection, arg, NULL);
}

static event_t* new_event(void)
{
    event_t* event = EVENT_ALLOC(&test_event, 0);
    zassert_not_null(event);
    return event;
}

static size_t free_buffers(void)
{
    struct net_buf* taken[TEST_BUF_COUNT];
    size_t count = 0;
    while (count < ARRAY_SIZE(taken) && (taken[count] = net_buf_alloc(&message_pool, K_NO_WAIT)) != NULL)
    {
        count++;
    }
    for (size_t i = 0; i < count; i++)
    {
        net_buf_unref(taken[i]);
    }
    return count;
}

static uint32_t blocks_in_use(void)
{
    uint32_t total_used = 0;
    for (uint8_t pool = 0; pool < CONFIG_MEM_POOL_COUNT; pool++)
    {
        uint32_t used = 0;
        uint32_t total = 0;
        (void)mem_get_pool_usage(pool, &used, &total);
        total_used += used;
    }
    return total_used;
}

/**
 * @brief Take the next input from an instance, note what it carried and hand it back
 */
static struct taken take_from(struct stow_runtime* from)
{
    struct stow_runtime_input input;
    zassert_equal(stow_runtime_next(from, K_NO_WAIT, &input), 0, "an input is missing");
    struct taken taken = {
        .kind = input.kind,
        .connection = input.session->connection,
        .session = input.session,
        .value = input.arg,
    };
    if (input.buf != NULL)
    {
        taken.value = input.buf->data[0];
    }
    if (input.event != NULL)
    {
        taken.value = input.event->type->id;
    }
    stow_runtime_done(&input);
    return taken;
}

static struct taken expect_from(
    struct stow_runtime* from, enum stow_runtime_input_kind kind, struct stow_connection* connection)
{
    struct taken taken = take_from(from);
    zassert_equal(taken.kind, kind, "input %d instead of %d", taken.kind, kind);
    zassert_equal_ptr(taken.connection, connection, "an input for another connection");
    return taken;
}

static struct taken expect(enum stow_runtime_input_kind kind, struct stow_connection* connection)
{
    return expect_from(&runtime, kind, connection);
}

static void expect_nothing(void)
{
    struct stow_runtime_input input;
    zassert_equal(stow_runtime_next(&runtime, K_NO_WAIT, &input), -EAGAIN, "an unexpected input");
}

/**
 * @brief Open a session and take its OPENED
 */
static struct stow_session* open_session(struct stow_connection* connection)
{
    zassert_equal(stow_runtime_open(&runtime, connection, NULL), 0);
    return expect(STOW_RUNTIME_OPENED, connection).session;
}

static void drain(struct stow_runtime* from)
{
    struct stow_runtime_input input;
    while (stow_runtime_next(from, K_NO_WAIT, &input) == SUCCESS)
    {
        stow_runtime_done(&input);
    }
}

static void after_each(void* fixture)
{
    ARG_UNUSED(fixture);
    for (size_t i = 0; i < ARRAY_SIZE(connections); i++)
    {
        stow_runtime_close(&runtime, &connections[i]);
        stow_runtime_close(&fresh, &connections[i]);
    }
    drain(&runtime);
    drain(&fresh);
    zassert_equal(free_buffers(), TEST_BUF_COUNT, "a message leaked");
    zassert_equal(blocks_in_use(), 0, "an event leaked");
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_A, NULL), 0, "a slot stayed taken");
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_B, NULL), 0, "a slot stayed taken");
    stow_runtime_close(&runtime, CONNECTION_A);
    stow_runtime_close(&runtime, CONNECTION_B);
    drain(&runtime);
}

ZTEST_SUITE(stow_runtime, NULL, NULL, NULL, after_each, NULL);

ZTEST(stow_runtime, test_an_open_is_refused_for_a_duplicate_or_a_full_table)
{
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_A, NULL), 0);
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_A, NULL), -EALREADY);
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_B, NULL), 0);
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_C, NULL), -ENOMEM);
}

ZTEST(stow_runtime, test_a_session_keeps_what_it_was_opened_with)
{
    static const int context;
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_A, &context), 0);
    zassert_equal_ptr(expect(STOW_RUNTIME_OPENED, CONNECTION_A).session->context, &context);
}

ZTEST(stow_runtime, test_opened_comes_before_any_other_input)
{
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_A, NULL), 0);
    deliver(&runtime, CONNECTION_A, 7);
    zassert_equal(post(CONNECTION_A, 8), 0);
    zassert_equal(stow_runtime_broadcast(&runtime, new_event()), 0);

    expect(STOW_RUNTIME_OPENED, CONNECTION_A);
    zassert_equal(expect(STOW_RUNTIME_MESSAGE, CONNECTION_A).value, 7);
    zassert_equal(expect(STOW_RUNTIME_WORK, CONNECTION_A).value, 8);
    zassert_equal(expect(STOW_RUNTIME_BROADCAST, CONNECTION_A).value, TEST_EVENT_ID);
    expect_nothing();
}

ZTEST(stow_runtime, test_a_session_opened_before_the_first_next_is_opened)
{
    zassert_equal(stow_runtime_open(&fresh, CONNECTION_A, NULL), 0);
    deliver(&fresh, CONNECTION_A, 6);

    expect_from(&fresh, STOW_RUNTIME_OPENED, CONNECTION_A);
    zassert_equal(expect_from(&fresh, STOW_RUNTIME_MESSAGE, CONNECTION_A).value, 6);
}

ZTEST(stow_runtime, test_closed_comes_only_for_an_opened_session)
{
    open_session(CONNECTION_A);
    stow_runtime_close(&runtime, CONNECTION_A);
    expect(STOW_RUNTIME_CLOSED, CONNECTION_A);
    expect_nothing();
}

ZTEST(stow_runtime, test_a_session_closed_before_its_opened_gives_no_input)
{
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_A, NULL), 0);
    deliver(&runtime, CONNECTION_A, 1);
    stow_runtime_close(&runtime, CONNECTION_A);
    expect_nothing();
}

ZTEST(stow_runtime, test_open_and_close_survive_a_full_queue)
{
    open_session(CONNECTION_A);
    while (post(CONNECTION_A, 1) == SUCCESS)
    {
    }

    stow_runtime_close(&runtime, CONNECTION_A);
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_B, NULL), 0);
    expect(STOW_RUNTIME_CLOSED, CONNECTION_A);
    expect(STOW_RUNTIME_OPENED, CONNECTION_B);
    expect_nothing();
}

ZTEST(stow_runtime, test_entries_for_an_earlier_session_in_the_slot_are_dropped)
{
    struct stow_session* earlier = open_session(CONNECTION_A);
    zassert_equal(post(CONNECTION_A, 1), 0);
    deliver(&runtime, CONNECTION_A, 2);
    stow_runtime_close(&runtime, CONNECTION_A);
    expect(STOW_RUNTIME_CLOSED, CONNECTION_A);

    zassert_equal_ptr(open_session(CONNECTION_A), earlier, "the session did not reopen in its slot");
    expect_nothing();
}

ZTEST(stow_runtime, test_post_refuses_a_closed_session_and_a_full_queue_and_releases_the_buffer)
{
    zassert_equal(stow_runtime_post(&runtime, CONNECTION_A, 0, message(1)), -ENOTCONN);
    zassert_equal(free_buffers(), TEST_BUF_COUNT);

    open_session(CONNECTION_A);
    for (int i = 0; i < TEST_QUEUE_SIZE; i++)
    {
        zassert_equal(stow_runtime_post(&runtime, CONNECTION_A, 0, message(i)), 0);
    }
    zassert_equal(stow_runtime_post(&runtime, CONNECTION_A, 0, message(TEST_QUEUE_SIZE)), -ENOBUFS);
    zassert_equal(free_buffers(), TEST_BUF_COUNT - TEST_QUEUE_SIZE);

    for (int i = 0; i < TEST_QUEUE_SIZE; i++)
    {
        zassert_equal(expect(STOW_RUNTIME_WORK, CONNECTION_A).value, i, "work lent the wrong buffer");
    }
    expect_nothing();
}

ZTEST(stow_runtime, test_a_broadcast_reaches_each_open_session_once_and_is_released_after_the_last)
{
    open_session(CONNECTION_A);
    open_session(CONNECTION_B);
    zassert_equal(stow_runtime_broadcast(&runtime, new_event()), 0);

    struct stow_connection* expected[] = { CONNECTION_A, CONNECTION_B };
    for (size_t i = 0; i < ARRAY_SIZE(expected); i++)
    {
        struct stow_runtime_input input;
        zassert_equal(stow_runtime_next(&runtime, K_NO_WAIT, &input), 0);
        zassert_equal(input.kind, STOW_RUNTIME_BROADCAST);
        zassert_equal_ptr(input.session->connection, expected[i]);
        zassert_equal(blocks_in_use(), 1, "the event was released while lent");
        stow_runtime_done(&input);
    }
    expect_nothing();
    zassert_equal(blocks_in_use(), 0, "the event was not released after the last session");

    stow_runtime_close(&runtime, CONNECTION_B);
    zassert_equal(stow_runtime_broadcast(&runtime, new_event()), 0);
    expect(STOW_RUNTIME_CLOSED, CONNECTION_B);
    expect(STOW_RUNTIME_BROADCAST, CONNECTION_A);
    expect_nothing();
}

ZTEST(stow_runtime, test_broadcast_releases_the_event_when_the_queue_is_full)
{
    open_session(CONNECTION_A);
    while (post(CONNECTION_A, 1) == SUCCESS)
    {
    }

    zassert_equal(stow_runtime_broadcast(&runtime, new_event()), -ENOBUFS);
    zassert_equal(blocks_in_use(), 0);
}

ZTEST(stow_runtime, test_a_reference_keeps_the_slot_past_closed)
{
    struct stow_session* session = open_session(CONNECTION_A);
    stow_session_ref(session);
    stow_runtime_close(&runtime, CONNECTION_A);
    expect(STOW_RUNTIME_CLOSED, CONNECTION_A);

    zassert_equal(stow_runtime_open(&runtime, CONNECTION_B, NULL), 0);
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_C, NULL), -ENOMEM, "a referenced slot was reused");
    stow_session_unref(session);
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_C, NULL), 0);
}

ZTEST(stow_runtime, test_next_returns_eagain_at_the_timeout)
{
    struct stow_runtime_input input;
    int64_t start = k_uptime_get();
    zassert_equal(stow_runtime_next(&runtime, K_MSEC(20), &input), -EAGAIN);
    zassert_true(k_uptime_get() - start >= 20, "returned before the timeout");
}

ZTEST(stow_runtime, test_closing_a_session_closes_only_it_and_only_once)
{
    struct stow_session* session = open_session(CONNECTION_A);
    open_session(CONNECTION_B);
    stow_session_ref(session);

    stow_session_close(session);
    zassert_equal(post(CONNECTION_A, 1), -ENOTCONN);
    zassert_equal(post(CONNECTION_B, 2), 0);
    expect(STOW_RUNTIME_CLOSED, CONNECTION_A);
    zassert_equal(expect(STOW_RUNTIME_WORK, CONNECTION_B).value, 2);
    stow_session_close(session);
    expect_nothing();
    stow_session_unref(session);
}

ZTEST(stow_runtime, test_find_takes_a_reference_to_an_open_session_only)
{
    struct stow_session* missing = stow_runtime_find(&runtime, CONNECTION_A);
    zassert_is_null(missing, "found a session never opened");
    stow_session_unref(missing);

    struct stow_session* opened = open_session(CONNECTION_A);
    struct stow_session* found = stow_runtime_find(&runtime, CONNECTION_A);
    zassert_equal_ptr(found, opened);
    missing = stow_runtime_find(&runtime, CONNECTION_B);
    zassert_is_null(missing, "found another connection's session");
    stow_session_unref(missing);

    stow_runtime_close(&runtime, CONNECTION_A);
    missing = stow_runtime_find(&runtime, CONNECTION_A);
    zassert_is_null(missing, "found a closed session");
    stow_session_unref(missing);
    expect(STOW_RUNTIME_CLOSED, CONNECTION_A);
    zassert_equal(stow_runtime_open(&runtime, CONNECTION_B, NULL), 0);
    zassert_equal(
        stow_runtime_open(&runtime, CONNECTION_C, NULL), -ENOMEM, "the found reference did not keep the slot");
    stow_session_unref(found);
}
