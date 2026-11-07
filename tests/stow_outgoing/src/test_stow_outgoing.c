/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gantry/error.h>
#include <gantry/stow/stow_connection.h>
#include <gantry/stow/stow_msg.h>
#include <gantry/stow/stow_outgoing.h>
#include <gantry/stow/types/stow_type_int.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/ztest.h>

#define TEST_BUF_COUNT 4
#define TEST_BUF_SIZE 128
#define TEST_HEADROOM 8
#define TEST_TAILROOM 4
#define TEST_BUDGET (TEST_BUF_SIZE - TEST_HEADROOM - TEST_TAILROOM)
#define TEST_TAG 5

/** A stow hash this long encodes with a two-byte header, as does every length up to 255 */
#define MEASURED_HASH_LEN 30

NET_BUF_POOL_DEFINE(pool, TEST_BUF_COUNT, TEST_BUF_SIZE, 0, NULL);
K_MSGQ_DEFINE(sent, sizeof(struct net_buf*), TEST_BUF_COUNT, sizeof(void*));

static atomic_t refuse_sends;

static int capture_send(struct stow_transport* transport, struct stow_connection* connection, struct net_buf* buf)
{
    ARG_UNUSED(transport);
    ARG_UNUSED(connection);
    if (atomic_get(&refuse_sends) != 0)
    {
        net_buf_unref(buf);
        return -EIO;
    }
    if (k_msgq_put(&sent, &buf, K_NO_WAIT) != 0)
    {
        net_buf_unref(buf);
        return -ENOBUFS;
    }
    return SUCCESS;
}

static struct stow_transport transport = {
    .send = capture_send,
    .pool = &pool,
    .headroom = TEST_HEADROOM,
    .tailroom = TEST_TAILROOM,
};

static struct stow_connection connection;

static size_t free_buffers(void)
{
    struct net_buf* taken[TEST_BUF_COUNT];
    size_t count = 0;
    while (count < ARRAY_SIZE(taken) && (taken[count] = net_buf_alloc(&pool, K_NO_WAIT)) != NULL)
    {
        count++;
    }
    for (size_t i = 0; i < count; i++)
    {
        net_buf_unref(taken[i]);
    }
    return count;
}

static struct net_buf* next_sent(void)
{
    struct net_buf* buf = NULL;
    zassert_equal(k_msgq_get(&sent, &buf, K_NO_WAIT), 0, "nothing was sent");
    return buf;
}

static void expect_nothing_sent(void) { zassert_equal(k_msgq_num_used_get(&sent), 0, "a message was sent"); }

static struct stow_msg read_sent(struct net_buf* buf)
{
    struct stow_msg_reader reader;
    struct stow_msg msg;
    const struct stow_msg_items items = { 0 };
    zassert_equal(stow_msg_read(&reader, buf->data, buf->len, &items, &msg), 0);
    return msg;
}

/**
 * @brief Begin and send a Hello Response whose stow hash has @p hash_len bytes
 *
 * @return The sent message
 */
static struct net_buf* send_hello(uint32_t limit, size_t hash_len)
{
    static const char hash[TEST_BUF_SIZE] = { [0 ... TEST_BUF_SIZE - 1] = 'h' };
    struct stow_outgoing out;
    zassert_equal(stow_outgoing_begin(&out, &connection, limit), 0);
    const struct stow_msg hello = {
        .code = STOW_MSG_HELLO_RESPONSE,
        .tag = TEST_TAG,
        .hello = { .stow_hash = { .value = (const uint8_t*)hash, .len = hash_len } },
    };
    (void)stow_msg_write(&out.writer, &hello);
    zassert_equal(stow_outgoing_send(&out), 0);
    return next_sent();
}

/**
 * @brief Check that a Hello Response fills exactly @p budget bytes, and one byte more becomes an Error
 */
static void expect_budget(uint32_t limit, size_t budget)
{
    struct net_buf* measured = send_hello(limit, MEASURED_HASH_LEN);
    size_t filling = MEASURED_HASH_LEN + budget - measured->len;
    net_buf_unref(measured);

    struct net_buf* full = send_hello(limit, filling);
    zassert_equal(read_sent(full).code, STOW_MSG_HELLO_RESPONSE);
    zassert_equal(full->len, budget);
    zassert_equal(net_buf_headroom(full), TEST_HEADROOM);
    net_buf_unref(full);

    struct net_buf* over = send_hello(limit, filling + 1U);
    zassert_equal(read_sent(over).code, STOW_MSG_ERROR);
    net_buf_unref(over);
}

static void before_each(void* fixture)
{
    ARG_UNUSED(fixture);
    atomic_clear(&refuse_sends);
}

static void after_each(void* fixture)
{
    ARG_UNUSED(fixture);
    struct net_buf* buf = NULL;
    while (k_msgq_get(&sent, &buf, K_NO_WAIT) == 0)
    {
        net_buf_unref(buf);
    }
    zassert_equal(free_buffers(), TEST_BUF_COUNT, "a buffer leaked");
}

static void* setup(void)
{
    zassert_equal(stow_connection_open(&connection, &transport, 0), 0);
    return NULL;
}

ZTEST_SUITE(stow_outgoing, NULL, setup, before_each, after_each, NULL);

ZTEST(stow_outgoing, test_a_message_fills_the_room_between_headroom_and_tailroom)
{
    expect_budget(0U, TEST_BUDGET);
    expect_budget(TEST_BUDGET + 1U, TEST_BUDGET);
}

ZTEST(stow_outgoing, test_a_limit_caps_the_message)
{
    const uint32_t limit = TEST_BUDGET / 2U;
    expect_budget(limit, limit);
}

ZTEST(stow_outgoing, test_a_response_is_sent_with_its_tag)
{
    struct stow_outgoing out;
    zassert_equal(stow_outgoing_begin(&out, &connection, 0U), 0);
    (void)stow_msg_write(&out.writer, &(struct stow_msg){ .code = STOW_MSG_OK, .tag = TEST_TAG });
    zassert_equal(stow_outgoing_send(&out), 0);

    struct net_buf* buf = next_sent();
    struct stow_msg msg = read_sent(buf);
    zassert_equal(msg.code, STOW_MSG_OK);
    zassert_equal(msg.tag, TEST_TAG);
    net_buf_unref(buf);
}

ZTEST(stow_outgoing, test_a_response_that_does_not_fit_becomes_an_error_with_its_tag)
{
    struct net_buf* buf = send_hello(0U, TEST_BUF_SIZE);
    struct stow_msg msg = read_sent(buf);
    zassert_equal(msg.code, STOW_MSG_ERROR);
    zassert_equal(msg.tag, TEST_TAG);
    zassert_equal(msg.error.err, -E2BIG);
    net_buf_unref(buf);
}

ZTEST(stow_outgoing, test_an_update_or_request_that_does_not_fit_is_dropped)
{
    const uint32_t tiny = 2U;
    struct stow_outgoing out;
    zassert_equal(stow_outgoing_begin(&out, &connection, tiny), 0);
    (void)stow_msg_write(&out.writer, &(struct stow_msg){ .code = STOW_MSG_UPDATE, .tag = STOW_TAG_NONE, .count = 1 });
    const struct stow_msg_entry entry = {
        .id = 1,
        .codec = &stow_int_interface,
        .value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 5 },
    };
    (void)stow_msg_put_entry(&out.writer, &entry);
    zassert_equal(stow_outgoing_send(&out), -E2BIG);

    zassert_equal(stow_outgoing_begin(&out, &connection, tiny), 0);
    (void)stow_msg_write(&out.writer, &(struct stow_msg){ .code = STOW_MSG_HELLO, .tag = TEST_TAG });
    zassert_equal(stow_outgoing_send(&out), -E2BIG);
    expect_nothing_sent();
}

ZTEST(stow_outgoing, test_a_refused_send_releases_the_buffer)
{
    atomic_set(&refuse_sends, 1);
    struct stow_outgoing out;
    zassert_equal(stow_outgoing_begin(&out, &connection, 0U), 0);
    (void)stow_msg_write(&out.writer, &(struct stow_msg){ .code = STOW_MSG_OK, .tag = TEST_TAG });
    zassert_equal(stow_outgoing_send(&out), -EIO);
    expect_nothing_sent();
}

ZTEST(stow_outgoing, test_finish_yields_a_message_sent_later)
{
    struct stow_outgoing out;
    zassert_equal(stow_outgoing_begin(&out, &connection, 0U), 0);
    (void)stow_msg_write(&out.writer, &(struct stow_msg){ .code = STOW_MSG_HELLO, .tag = TEST_TAG });
    struct net_buf* finished = NULL;
    zassert_equal(stow_outgoing_finish(&out, &finished), 0);
    expect_nothing_sent();

    zassert_equal(transport.send(&transport, &connection, finished), 0);
    struct net_buf* buf = next_sent();
    zassert_equal(read_sent(buf).code, STOW_MSG_HELLO);
    net_buf_unref(buf);
}

ZTEST(stow_outgoing, test_drop_sends_nothing)
{
    struct stow_outgoing out;
    zassert_equal(stow_outgoing_begin(&out, &connection, 0U), 0);
    (void)stow_msg_write(&out.writer, &(struct stow_msg){ .code = STOW_MSG_OK, .tag = TEST_TAG });
    stow_outgoing_drop(&out);
    expect_nothing_sent();
}

ZTEST(stow_outgoing, test_begin_is_refused_when_the_pool_is_empty)
{
    struct net_buf* taken[TEST_BUF_COUNT];
    for (size_t i = 0; i < ARRAY_SIZE(taken); i++)
    {
        taken[i] = net_buf_alloc(&pool, K_NO_WAIT);
        zassert_not_null(taken[i]);
    }
    struct stow_outgoing out;
    zassert_equal(stow_outgoing_begin(&out, &connection, 0U), -EBUSY);
    for (size_t i = 0; i < ARRAY_SIZE(taken); i++)
    {
        net_buf_unref(taken[i]);
    }
}
