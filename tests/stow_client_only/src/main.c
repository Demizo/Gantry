/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gantry/error.h>
#include <gantry/ownership.h>
#include <gantry/stow/stow_client.h>
#include <gantry/stow/stow_cobs_transport.h>
#include <gantry/stow/stow_msg.h>
#include <generated_device_stow_client.h>
#include <zephyr/data/cobs.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/ztest.h>

NET_BUF_POOL_DEFINE(message_pool, 4, 128, 0, NULL);
NET_BUF_POOL_DEFINE(frame_pool, 4, 160, 0, NULL);
K_MSGQ_DEFINE(frames, sizeof(struct net_buf*), 4, sizeof(void*));
K_MSGQ_DEFINE(verifications, sizeof(int), 4, sizeof(int));

STOW_CLIENT_DEFINE(device_client, &device_stow_client_schema, 0);

static struct stow_client_peer* device;

static int write_frame(struct net_buf* frame, void* user_data)
{
    ARG_UNUSED(user_data);
    return (k_msgq_put(&frames, &frame, K_NO_WAIT) == 0) ? SUCCESS : -ENOBUFS;
}

static void on_connected(struct stow_client_peer* peer, int err)
{
    stow_client_peer_ref(peer);
    device = peer;
    PASS_OWNERSHIP(peer);
    (void)k_msgq_put(&verifications, &err, K_NO_WAIT);
}

STOW_CLIENT_CB_DEFINE(client_only_hooks) = {
    .connected = on_connected,
};

static struct stow_cobs_transport link;

static void* setup(void)
{
    const struct stow_cobs_transport_config config = {
        .message_pool = &message_pool,
        .frame_pool = &frame_pool,
        .write = write_frame,
    };
    zassert_equal(stow_cobs_transport_init(&link, &config), 0);
    return NULL;
}

static void after_each(void* fixture)
{
    ARG_UNUSED(fixture);
    stow_cobs_transport_close(&link);
}

ZTEST_SUITE(stow_client_only, NULL, setup, NULL, after_each, NULL);

/** @acquires net_buf return on-non-null */
static struct net_buf* new_message(void)
{
    struct net_buf* message = net_buf_alloc(&message_pool, K_NO_WAIT);
    zassert_not_null(message);
    return message;
}

/**
 * @brief Feed a message to the link as one COBS frame
 *
 * @releases net_buf message
 */
static void feed(struct net_buf* message)
{
    struct net_buf* frame = NULL;
    zassert_equal(cobs_frame_encode(&frame_pool, message, &frame), 0);
    net_buf_unref(message);
    zassert_equal(stow_cobs_transport_feed(&link, frame->data, frame->len), 0);
    net_buf_unref(frame);
}

static void feed_msg(const struct stow_msg* msg)
{
    struct net_buf* message = new_message();
    struct stow_msg_writer writer;
    stow_msg_writer_init(&writer, net_buf_tail(message), net_buf_tailroom(message));
    (void)stow_msg_write(&writer, msg);
    size_t len = 0;
    zassert_equal(stow_msg_finish(&writer, &len), 0);
    net_buf_add(message, len);
    feed(message);
}

/**
 * @brief Read the next message the link wrote
 */
static struct stow_msg next_written(void)
{
    struct net_buf* frame = NULL;
    zassert_equal(k_msgq_get(&frames, &frame, K_SECONDS(1)), 0, "no frame written");
    struct net_buf* message = new_message();
    zassert_equal(cobs_decode(frame, message, COBS_FLAG_TRAILING_DELIMITER), 0);
    net_buf_unref(frame);

    struct stow_msg_reader reader;
    struct stow_msg msg;
    const struct stow_msg_items items = { 0 };
    zassert_equal(stow_msg_read(&reader, message->data, message->len, &items, &msg), 0);
    net_buf_unref(message);
    return msg;
}

ZTEST(stow_client_only, test_a_client_without_a_local_stow_greets_its_peer)
{
    zassert_equal(stow_cobs_transport_open(&link, 0), 0);
    zassert_equal(stow_client_open(&device_client, &link.connection), 0);
    zassert_equal(stow_client_open(&device_client, &link.connection), -EALREADY);

    zassert_equal(next_written().code, STOW_MSG_HELLO);

    stow_cobs_transport_close(&link);
    int err = 0;
    zassert_equal(k_msgq_get(&verifications, &err, K_SECONDS(1)), 0);
    zassert_equal(err, -ENOTCONN);
    struct stow_client_peer* found = stow_client_peer_find(&link.connection);
    zassert_is_null(found, "found a peer on a closed connection");
    stow_client_peer_unref(found);

    device_Point_t point = { .x = 1 };
    data_value_t value = { .type = STOW_ITEM_TYPE_STRUCT, .data.raw_value = &point };
    zassert_equal(stow_client_set_one(device, DEVICE_ID_POSITION, value), -ENOTCONN);
    stow_client_peer_unref(device);
    device = NULL;
}

ZTEST(stow_client_only, test_a_request_with_no_server_is_answered_at_once)
{
    zassert_equal(stow_cobs_transport_open(&link, 0), 0);

    feed_msg(&(struct stow_msg){ .code = STOW_MSG_HELLO, .tag = 1 });
    struct stow_msg answer = next_written();
    zassert_equal(answer.code, STOW_MSG_ERROR);
    zassert_equal(answer.tag, 1);
    zassert_equal(answer.error.err, -EPROTO);

    struct net_buf* unreadable = new_message();
    net_buf_add_u8(unreadable, 0xFF);
    feed(unreadable);
    answer = next_written();
    zassert_equal(answer.code, STOW_MSG_ERROR);
    zassert_equal(answer.tag, STOW_TAG_NONE);
    zassert_equal(answer.error.err, -EBADMSG);

    /* The codec writes only known codes */
    struct net_buf* unknown = new_message();
    net_buf_add_mem(unknown, ((const uint8_t[]){ 0x82, 0x18, 0x63, 0x03 }), 4); /* [99, 3] */
    feed(unknown);
    answer = next_written();
    zassert_equal(answer.code, STOW_MSG_ERROR);
    zassert_equal(answer.tag, 3);
    zassert_equal(answer.error.err, -EPROTO);

    feed_msg(
        &(struct stow_msg){ .code = STOW_MSG_ERROR, .tag = 1, .error = { -EPROTO, STOW_MSG_ABSENT, STOW_MSG_ABSENT } });
    zassert_equal(k_msgq_num_used_get(&frames), 0, "an Error was answered");
}
