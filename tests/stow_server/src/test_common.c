/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "test_common.h"

#include <gantry/error.h>
#include <gantry/event.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(test_common, 3);

//**********************************************************
//* Pools
//**********************************************************

#define TEST_BUF_USER_DATA 0

NET_BUF_POOL_DEFINE(test_tx_pool, TEST_TX_BUF_COUNT, TEST_BUF_DATA_SIZE, TEST_BUF_USER_DATA, NULL);
NET_BUF_POOL_DEFINE(test_rx_pool, 16, TEST_BUF_DATA_SIZE, TEST_BUF_USER_DATA, NULL);

K_MSGQ_DEFINE(test_capture_msgq, sizeof(struct test_capture), TEST_MAX_PENDING_TX, sizeof(void*));
K_MSGQ_DEFINE(test_sync_msgq, sizeof(struct net_buf*), 1, sizeof(void*));

static struct stow_connection g_sync_connection;
static bool g_sync_connection_open;

static atomic_t g_refuse_sends;
static atomic_t g_block_sends;

K_SEM_DEFINE(test_send_gate, 0, 1);
K_SEM_DEFINE(test_send_blocked, 0, 1);

//**********************************************************
//* Fake Transport
//**********************************************************

static int test_send(struct stow_transport* transport, struct stow_connection* connection, struct net_buf* buf)
{
    ARG_UNUSED(transport);

    if (connection == &g_sync_connection)
    {
        if (k_msgq_put(&test_sync_msgq, &buf, K_NO_WAIT) != 0)
        {
            net_buf_unref(buf);
            return -EIO;
        }
        return 0;
    }

    /* Breaks the never-block rule on purpose, to stall the server thread */
    if (atomic_get(&g_block_sends) != 0)
    {
        k_sem_give(&test_send_blocked);
        k_sem_take(&test_send_gate, K_FOREVER);
    }

    if (atomic_get(&g_refuse_sends) != 0)
    {
        net_buf_unref(buf);
        return -ENOBUFS;
    }

    struct test_capture cap = { .connection = connection, .buf = buf };
    if (k_msgq_put(&test_capture_msgq, &cap, K_NO_WAIT) != 0)
    {
        LOG_WRN("Test capture queue full, refusing TX");
        net_buf_unref(buf);
        return -ENOBUFS;
    }
    return 0;
}

struct stow_transport test_transport = {
    .send = test_send,
    .pool = &test_tx_pool,
    .headroom = TEST_TX_HEADROOM,
    .tailroom = TEST_TX_TAILROOM,
};

void test_refuse_sends(bool refuse) { atomic_set(&g_refuse_sends, refuse ? 1 : 0); }

void test_block_sends(bool block)
{
    k_sem_reset(&test_send_blocked);
    atomic_set(&g_block_sends, block ? 1 : 0);
    if (!block)
    {
        k_sem_give(&test_send_gate);
    }
}

void test_await_blocked_send(void)
{
    zassert_equal(k_sem_take(&test_send_blocked, K_SECONDS(1)), 0, "send did not block");
}

//**********************************************************
//* Lifecycle
//**********************************************************

static void ensure_sync_connection_open(void)
{
    if (g_sync_connection_open)
    {
        return;
    }
    stow_init();
    int ret = stow_connection_open(&g_sync_connection, &test_transport, STOW_ROLE_GUEST);
    zassert_equal(ret, 0, "sync session open failed: %d", ret);
    g_sync_connection_open = true;
}

void test_drain_captures(void)
{
    struct test_capture cap;
    while (k_msgq_get(&test_capture_msgq, &cap, K_NO_WAIT) == 0)
    {
        if (cap.buf != NULL)
        {
            net_buf_unref(cap.buf);
        }
    }
}

void test_sync(void)
{
    uint8_t buf[8];
    int len = test_build_simple(buf, sizeof(buf), STOW_MSG_HELLO, TEST_TAG);
    zassert_true(len > 0);

    k_tid_t self = k_current_get();
    int priority = k_thread_priority_get(self);
    k_thread_priority_set(self, CONFIG_STOW_SERVER_THREAD_PRIORITY + 1);

    int ret = test_submit_rx(&g_sync_connection, buf, (size_t)len);
    struct net_buf* response = NULL;
    int got = k_msgq_get(&test_sync_msgq, &response, K_SECONDS(1));
    k_thread_priority_set(self, priority);

    zassert_equal(ret, 0);
    zassert_equal(got, 0, "sync response missing");
    net_buf_unref(response);
}

void test_reset(void)
{
    ensure_sync_connection_open();
    test_refuse_sends(false);
    test_drain_captures();
}

void test_open(struct stow_connection* connection, stow_role_t roles)
{
    int ret = stow_connection_open(connection, &test_transport, roles);
    zassert_equal(ret, 0, "open failed: %d", ret);
}

//**********************************************************
//* RX Helpers
//**********************************************************

struct net_buf* test_alloc_rx(void) { return net_buf_alloc(&test_rx_pool, K_NO_WAIT); }

int test_submit_rx(struct stow_connection* connection, const uint8_t* data, size_t len)
{
    struct net_buf* buf = test_alloc_rx();
    if (buf == NULL)
    {
        return -ENOMEM;
    }
    void* dest = net_buf_add(buf, len);
    memcpy(dest, data, len);

    stow_connection_receive(connection, buf);
    net_buf_unref(buf);
    return SUCCESS;
}

//**********************************************************
//* TX Helpers
//**********************************************************

struct test_capture test_await_tx(k_timeout_t timeout)
{
    struct test_capture cap = { 0 };
    if (k_msgq_get(&test_capture_msgq, &cap, timeout) != 0)
    {
        return (struct test_capture){ 0 };
    }
    return cap;
}

bool test_decode_response_header(
    struct net_buf* buf, uint32_t* out_cmd, uint32_t* out_tag, zcbor_state_t* dec, size_t dec_states)
{
    zcbor_new_decode_state(dec, dec_states, buf->data, buf->len, 1, NULL, 0);
    if (!zcbor_list_start_decode(dec))
    {
        return false;
    }
    if (!zcbor_uint32_decode(dec, out_cmd))
    {
        return false;
    }
    uint32_t tag = STOW_TAG_NONE;
    if (!zcbor_uint32_decode(dec, &tag) && !zcbor_nil_expect(dec, NULL))
    {
        return false;
    }
    if (out_tag != NULL)
    {
        *out_tag = tag;
    }
    return true;
}

bool test_decode_error(struct net_buf* buf, struct test_error* out_error)
{
    zcbor_state_t dec[4];
    uint32_t cmd = 0;
    uint32_t tag = STOW_TAG_NONE;
    if (!test_decode_response_header(buf, &cmd, &tag, dec, ARRAY_SIZE(dec)) || cmd != STOW_MSG_ERROR)
    {
        return false;
    }
    out_error->tag = (uint8_t)tag;

    uint32_t code = 0;
    if (!zcbor_uint32_decode(dec, &code))
    {
        return false;
    }
    out_error->code = (enum stow_error_code)code;
    out_error->item = STOW_MSG_ABSENT;
    out_error->index = STOW_MSG_ABSENT;

    if (!zcbor_array_at_end(dec) && !zcbor_uint32_decode(dec, &out_error->item) && !zcbor_nil_expect(dec, NULL))
    {
        return false;
    }
    if (!zcbor_array_at_end(dec) && !zcbor_uint32_decode(dec, &out_error->index))
    {
        return false;
    }
    return zcbor_list_end_decode(dec);
}

//**********************************************************
//* Request Builders
//**********************************************************

int test_build_simple(uint8_t* out_buf, size_t out_buf_size, uint32_t cmd, uint32_t tag)
{
    zcbor_state_t enc[4];
    zcbor_new_encode_state(enc, ARRAY_SIZE(enc), out_buf, out_buf_size, 1);
    if (!zcbor_list_start_encode(enc, 2) || !zcbor_uint32_put(enc, cmd) || !zcbor_uint32_put(enc, tag) ||
        !zcbor_list_end_encode(enc, 2))
    {
        return -ENOMEM;
    }
    return (int)(enc[0].payload - out_buf);
}

int test_build_with_id(uint8_t* out_buf, size_t out_buf_size, uint32_t cmd, uint32_t tag, uint32_t item_id)
{
    zcbor_state_t enc[4];
    zcbor_new_encode_state(enc, ARRAY_SIZE(enc), out_buf, out_buf_size, 1);
    if (!zcbor_list_start_encode(enc, 3) || !zcbor_uint32_put(enc, cmd) || !zcbor_uint32_put(enc, tag) ||
        !zcbor_uint32_put(enc, item_id) || !zcbor_list_end_encode(enc, 3))
    {
        return -ENOMEM;
    }
    return (int)(enc[0].payload - out_buf);
}
