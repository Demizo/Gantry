/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "test_common.h"

static struct stow_connection connection_a;
static struct stow_connection connection_b;

static void before_each(void* fixture)
{
    (void)fixture;
    test_reset();
}

static void after_each(void* fixture)
{
    (void)fixture;
    stow_connection_close(&connection_a);
    stow_connection_close(&connection_b);
    test_sync();
    test_drain_captures();
}

ZTEST_SUITE(stow_protocol_subscribe, NULL, NULL, before_each, after_each, NULL);

/**
 * @brief Submit a Subscribe request and verify it returns OK
 */
static void subscribe_ok(struct stow_connection* connection, uint32_t item_id)
{
    uint8_t req[16];
    int len = test_build_with_id(req, sizeof(req), STOW_MSG_SUBSCRIBE, TEST_TAG, item_id);
    zassert_equal(test_submit_rx(connection, req, len), 0);

    struct test_capture cap = test_await_tx(K_SECONDS(1));
    zassert_not_null(cap.buf);
    zassert_equal_ptr(cap.connection, connection);

    uint32_t resp_cmd;
    zcbor_state_t dec[4];
    zassert_true(test_decode_response_header(cap.buf, &resp_cmd, NULL, dec, ARRAY_SIZE(dec)));
    zassert_equal(resp_cmd, STOW_MSG_OK, "expected OK (got %u)", resp_cmd);
    net_buf_unref(cap.buf);
}

ZTEST(stow_protocol_subscribe, test_multi_session_subscribe_fans_out_to_both)
{
    test_open(&connection_a, STOW_ROLE_GUEST);
    test_open(&connection_b, STOW_ROLE_GUEST);
    subscribe_ok(&connection_a, STOW_ID_TEST_INT);
    subscribe_ok(&connection_b, STOW_ID_TEST_INT);

    data_value_t v = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 99 };
    zassert_equal(stow_set(STOW_ID_TEST_INT, v), 0);

    // Expect updates for both sessions, in either order.
    bool got_a = false, got_b = false;
    for (int i = 0; i < 2; i++)
    {
        struct test_capture cap = test_await_tx(K_SECONDS(1));
        zassert_not_null(cap.buf, "missing update %d", i);

        uint32_t cmd;
        zcbor_state_t dec[4];
        zassert_true(test_decode_response_header(cap.buf, &cmd, NULL, dec, ARRAY_SIZE(dec)));
        zassert_equal(cmd, STOW_MSG_UPDATE);

        if (cap.connection == &connection_a) got_a = true;
        if (cap.connection == &connection_b) got_b = true;
        net_buf_unref(cap.buf);
    }
    zassert_true(got_a);
    zassert_true(got_b);
}

ZTEST(stow_protocol_subscribe, test_session_close_removes_subscription)
{
    test_open(&connection_a, STOW_ROLE_GUEST);
    test_open(&connection_b, STOW_ROLE_GUEST);
    subscribe_ok(&connection_a, STOW_ID_TEST_INT);
    subscribe_ok(&connection_b, STOW_ID_TEST_INT);

    // Close A
    stow_connection_close(&connection_a);
    test_sync();
    test_drain_captures();

    data_value_t v = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 1 };
    zassert_equal(stow_set(STOW_ID_TEST_INT, v), 0);

    // Only B should still receive an update
    struct test_capture cap = test_await_tx(K_SECONDS(1));
    zassert_not_null(cap.buf);
    zassert_equal_ptr(cap.connection, &connection_b);
    net_buf_unref(cap.buf);

    cap = test_await_tx(K_MSEC(50));
    zassert_is_null(cap.buf, "did not expect another update");
}

ZTEST(stow_protocol_subscribe, test_auth_drop_auto_revokes_subscription)
{
    // Start with SESSION role so we can subscribe to TestSessionInt
    test_open(&connection_a, STOW_ROLE_SESSION);
    subscribe_ok(&connection_a, STOW_ID_TEST_SESSION_INT);

    // Switch role to GUEST
    zassert_equal(stow_protocol_set_roles(&connection_a, STOW_ROLE_GUEST), 0);
    test_sync();
    test_drain_captures();

    // Modify the item internally
    data_value_t v = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 50 };
    zassert_equal(stow_set(STOW_ID_TEST_SESSION_INT, v), 0);

    // No update should arrive
    struct test_capture cap = test_await_tx(K_MSEC(200));
    zassert_is_null(cap.buf, "role-revoked subscription should not receive updates");
}

ZTEST(stow_protocol_subscribe, test_auth_raise_does_not_resubscribe)
{
    test_open(&connection_a, STOW_ROLE_SESSION);
    subscribe_ok(&connection_a, STOW_ID_TEST_SESSION_INT);

    // Drop then raise back, subscription should remain revoked
    zassert_equal(stow_protocol_set_roles(&connection_a, STOW_ROLE_GUEST), 0);
    zassert_equal(stow_protocol_set_roles(&connection_a, STOW_ROLE_SESSION), 0);
    test_sync();
    test_drain_captures();

    data_value_t v = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 77 };
    zassert_equal(stow_set(STOW_ID_TEST_SESSION_INT, v), 0);

    struct test_capture cap = test_await_tx(K_MSEC(200));
    zassert_is_null(cap.buf, "role switch should not re-arm subscription");
}
