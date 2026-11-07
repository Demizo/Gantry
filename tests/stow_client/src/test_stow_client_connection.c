/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gantry/error.h>
#include <gantry/ownership.h>
#include <gantry/stow/stow_cobs_transport.h>
#include <gantry/stow/stow_msg.h>

#include "test_common.h"

NET_BUF_POOL_DEFINE(end_message_pool, 32, TEST_BUF_SIZE, 0, NULL);
NET_BUF_POOL_DEFINE(end_frame_pool, 32, TEST_BUF_SIZE + TEST_BUF_SIZE / 2, 0, NULL);

/**
 * @brief One end of a COBS link whose frames are fed straight into the other end
 */
struct end
{
    struct stow_cobs_transport cobs;
    struct end* other;
    struct k_mutex feeding;
    atomic_t written;
};

static struct end left;
static struct end right;
static struct end far_left;
static struct end far_right;

static int write_frame(struct net_buf* frame, void* user_data)
{
    struct end* end = user_data;
    struct end* other = end->other;
    atomic_inc(&end->written);
    struct k_mutex* feeding = &other->feeding;
    k_mutex_lock(feeding, K_FOREVER);
    int ret = stow_cobs_transport_feed(&other->cobs, frame->data, frame->len);
    k_mutex_unlock(feeding);
    if (ret != SUCCESS)
    {
        return ret;
    }
    net_buf_unref(frame);
    return SUCCESS;
}

static void end_init(struct end* end, struct end* other)
{
    end->other = other;
    k_mutex_init(&end->feeding);
    atomic_clear(&end->written);
    const struct stow_cobs_transport_config config = {
        .message_pool = &end_message_pool,
        .frame_pool = &end_frame_pool,
        .write = write_frame,
        .user_data = end,
    };
    zassert_equal(stow_cobs_transport_init(&end->cobs, &config), 0);
}

/**
 * @brief Feed a message to an end as one COBS frame
 *
 * @releases net_buf message
 */
static void feed(struct end* end, struct net_buf* message)
{
    struct net_buf* frame = NULL;
    zassert_equal(cobs_frame_encode(&end_frame_pool, message, &frame), 0);
    net_buf_unref(message);
    zassert_equal(stow_cobs_transport_feed(&end->cobs, frame->data, frame->len), 0);
    net_buf_unref(frame);
}

/**
 * @brief Write a message's fixed fields and its one entry, if it has one, and feed it to an end
 */
static void feed_msg(struct end* end, const struct stow_msg* msg, const struct stow_msg_entry* entry)
{
    struct net_buf* message = net_buf_alloc(&end_message_pool, K_NO_WAIT);
    zassert_not_null(message);
    struct stow_msg_writer writer;
    stow_msg_writer_init(&writer, net_buf_tail(message), net_buf_tailroom(message));
    (void)stow_msg_write(&writer, msg);
    if (entry != NULL)
    {
        (void)stow_msg_put_entry(&writer, entry);
    }
    size_t len = 0;
    zassert_equal(stow_msg_finish(&writer, &len), 0);
    net_buf_add(message, len);
    feed(end, message);
}

static void link_ends(struct end* one, struct end* other)
{
    end_init(one, other);
    end_init(other, one);
}

static void open_ends(struct end* one, struct end* other)
{
    zassert_equal(stow_cobs_transport_open(&one->cobs, STOW_ROLE_GUEST), 0);
    zassert_equal(stow_cobs_transport_open(&other->cobs, STOW_ROLE_GUEST), 0);
}

static struct stow_client_peer* open_client(struct end* end)
{
    zassert_equal(stow_client_open(&test_peer_client, &end->cobs.connection), 0);
    struct test_hook_event event = test_next_hook(TEST_WAIT);
    zassert_equal(event.hook, TEST_HOOK_CONNECTED);
    zassert_equal(event.err, 0, "connected with %d", event.err);
    struct stow_client_peer* peer = event.peer;
    struct stow_client_peer* found = stow_client_peer_find(&end->cobs.connection);
    zassert_equal_ptr(found, peer);
    stow_client_peer_unref(found);
    PASS_OWNERSHIP(peer);
    return peer;
}

static int get_counter(struct stow_client_peer* peer)
{
    struct stow_client_value value;
    zassert_equal(stow_client_get_one(peer, PEER_ID_COUNTER, &value), 0);
    int counter = value.value.data.int_value;
    stow_client_release(&test_peer_client, &value);
    return counter;
}

static void before_each(void* fixture)
{
    ARG_UNUSED(fixture);
    test_reset();
}

static void after_each(void* fixture)
{
    ARG_UNUSED(fixture);
    stow_cobs_transport_close(&left.cobs);
    stow_cobs_transport_close(&right.cobs);
    stow_cobs_transport_close(&far_left.cobs);
    stow_cobs_transport_close(&far_right.cobs);
    test_settle();
}

ZTEST_SUITE(stow_client_connection, NULL, NULL, before_each, after_each, NULL);

ZTEST(stow_client_connection, test_each_end_is_server_and_client_over_one_connection)
{
    link_ends(&left, &right);
    open_ends(&left, &right);
    zassert_equal(stow_set(STOW_ID_COUNTER, (data_value_t){ .type = STOW_ITEM_TYPE_INT, .data.int_value = 21 }), 0);

    struct stow_client_peer* from_left = open_client(&left);
    struct stow_client_peer* from_right = open_client(&right);
    zassert_equal(get_counter(from_left), 21);
    zassert_equal(get_counter(from_right), 21);

    stow_client_close(&left.cobs.connection);
    zassert_equal(test_next_hook(TEST_WAIT).hook, TEST_HOOK_DISCONNECTED);
    zassert_equal(get_counter(from_right), 21, "server session closed too");

    stow_cobs_transport_close(&right.cobs);
    zassert_equal(test_next_hook(TEST_WAIT).hook, TEST_HOOK_DISCONNECTED);
    stow_client_peer_unref(from_left);
    stow_client_peer_unref(from_right);
}

ZTEST(stow_client_connection, test_opening_an_open_connection_is_refused)
{
    link_ends(&left, &right);
    zassert_equal(stow_cobs_transport_open(&left.cobs, STOW_ROLE_GUEST), 0);
    zassert_equal(stow_cobs_transport_open(&left.cobs, STOW_ROLE_GUEST), -EALREADY);
}

ZTEST(stow_client_connection, test_two_connections_never_see_each_others_messages)
{
    link_ends(&left, &right);
    link_ends(&far_left, &far_right);
    open_ends(&left, &right);
    open_ends(&far_left, &far_right);

    struct stow_client_peer* near = open_client(&left);
    struct stow_client_peer* far = open_client(&far_left);
    atomic_clear(&right.written);
    atomic_clear(&far_right.written);

    (void)get_counter(near);
    zassert_equal(atomic_get(&right.written), 1);
    zassert_equal(atomic_get(&far_right.written), 0, "the other connection answered");
    (void)get_counter(far);
    zassert_equal(atomic_get(&right.written), 1, "the other connection answered");
    zassert_equal(atomic_get(&far_right.written), 1);

    stow_client_close(&left.cobs.connection);
    stow_client_close(&far_left.cobs.connection);
    zassert_equal(test_next_hook(TEST_WAIT).hook, TEST_HOOK_DISCONNECTED);
    zassert_equal(test_next_hook(TEST_WAIT).hook, TEST_HOOK_DISCONNECTED);
    stow_client_peer_unref(near);
    stow_client_peer_unref(far);
}

ZTEST(stow_client_connection, test_set_roles_changes_what_the_peer_may_write)
{
    link_ends(&left, &right);
    open_ends(&left, &right);
    struct stow_client_peer* peer = open_client(&left);
    const data_value_t value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 3 };
    zassert_equal(stow_client_set_one(peer, PEER_ID_LOCKED, value), -EACCES);

    zassert_equal(stow_server_set_roles(&right.cobs.connection, STOW_ROLE_DEV), 0);
    zassert_equal(stow_client_set_one(peer, PEER_ID_LOCKED, value), 0);

    stow_client_close(&left.cobs.connection);
    zassert_equal(test_next_hook(TEST_WAIT).hook, TEST_HOOK_DISCONNECTED);
    stow_client_peer_unref(peer);
}

ZTEST(stow_client_connection, test_a_request_before_the_connection_opens_is_dropped)
{
    link_ends(&left, &right);

    feed_msg(
        &left, &(struct stow_msg){ .code = STOW_MSG_GET, .tag = 1, .count = 1 }, &(struct stow_msg_entry){ .id = 1 });
    test_settle();
    zassert_equal(atomic_get(&left.written), 0, "a closed connection answered a request");
}

ZTEST(stow_client_connection, test_a_client_session_needs_an_open_connection)
{
    link_ends(&left, &right);
    zassert_equal(stow_client_open(&test_peer_client, &left.cobs.connection), -ENOTCONN);
    zassert_equal(stow_cobs_transport_open(&left.cobs, STOW_ROLE_GUEST), 0);
    stow_cobs_transport_close(&left.cobs);
    zassert_equal(stow_client_open(&test_peer_client, &left.cobs.connection), -ENOTCONN);
}

ZTEST(stow_client_connection, test_a_response_with_no_client_session_is_dropped)
{
    link_ends(&left, &right);
    zassert_equal(stow_cobs_transport_open(&left.cobs, STOW_ROLE_GUEST), 0);

    feed_msg(&left, &(struct stow_msg){ .code = STOW_MSG_OK, .tag = 5 }, NULL);

    /* The codec writes only valid tags */
    struct net_buf* bad_tag = net_buf_alloc(&end_message_pool, K_NO_WAIT);
    zassert_not_null(bad_tag);
    net_buf_add_mem(bad_tag, ((const uint8_t[]){ 0x82, STOW_MSG_OK, 0x18, STOW_TAG_MAX + 7U }), 4);
    feed(&left, bad_tag);
    test_settle();
    zassert_equal(atomic_get(&left.written), 0, "the server answered a response");
}
