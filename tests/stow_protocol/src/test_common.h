/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <gantry/memory.h>
#include <gantry/stow/stow.h>
#include <gantry/stow/stow_connection.h>
#include <gantry/stow/stow_msg.h>
#include <gantry/stow/stow_protocol.h>
#include <gantry/stow/stow_transport.h>
#include <generated_stow_items.h>
#include <stdint.h>
#include <string.h>
#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/ztest.h>
#include <zephyr/ztest_assert.h>

#include "test_settle.h"

/**
 * @brief Sessions available to tests; one slot is reserved for @ref test_sync
 */
#define TEST_FREE_SESSIONS (CONFIG_STOW_PROTOCOL_MAX_SESSIONS - 1)

/**
 * @brief Size of each buffer in the shared test pools
 */
#define TEST_BUF_DATA_SIZE 320

/**
 * @brief Tag used by requests that do not exercise tagging
 */
#define TEST_TAG 17U

/**
 * @brief Maximum number of TX responses buffered during a single test
 */
#define TEST_MAX_PENDING_TX 32

/**
 * @brief Number of buffers in the fake transport's pool
 */
#define TEST_TX_BUF_COUNT 32

/**
 * @brief Reserved headroom for the test TX pool (verifies app head usage)
 */
#define TEST_TX_HEADROOM 8

/**
 * @brief Reserved tailroom for the test TX pool (verifies app tail usage)
 */
#define TEST_TX_TAILROOM 4

/**
 * @brief A captured TX response and the connection it was sent on
 */
struct test_capture
{
    struct stow_connection* connection;
    struct net_buf* buf;
};

/**
 * @brief A captured Error response
 */
struct test_error
{
    enum stow_error_code code; /**< Error code */
    uint8_t tag;               /**< Tag, or @ref STOW_TAG_NONE */
    uint32_t item;             /**< Item, or @ref STOW_MSG_ABSENT */
    uint32_t index;            /**< Index, or @ref STOW_MSG_ABSENT */
};

/**
 * @brief Fake transport that captures every response
 */
extern struct stow_transport test_transport;

/**
 * @brief Make the fake transport refuse sends
 *
 * @param refuse Whether sends are refused
 */
void test_refuse_sends(bool refuse);

/**
 * @brief Make the fake transport block inside send until unblocked
 *
 * @param block Whether sends block
 */
void test_block_sends(bool block);

/**
 * @brief Wait until the protocol thread is blocked inside send
 */
void test_await_blocked_send(void);

/**
 * @brief Open a connection on the fake transport
 *
 * @param connection The connection
 * @param roles Roles granted to its server session
 */
void test_open(struct stow_connection* connection, stow_role_t roles);

/**
 * @brief Allocate an RX net_buf from the shared test pool
 *
 * @details The caller writes CBOR bytes into the buf using net_buf_add and
 * passes it to a connection. The protocol takes its own
 * reference; the caller should net_buf_unref after submitting.
 */
struct net_buf* test_alloc_rx(void);

/**
 * @brief Submit a hand-crafted CBOR request to the protocol
 *
 * @param connection Connection the request arrives on
 * @param data Encoded CBOR bytes
 * @param len Length of the encoded payload
 *
 * @return 0 when the request was handed to the connection, -ENOMEM when no RX buffer was free
 */
int test_submit_rx(struct stow_connection* connection, const uint8_t* data, size_t len);

/**
 * @brief Wait for and return the next captured TX response
 *
 * @return Captured response, or {0, NULL} on timeout
 */
struct test_capture test_await_tx(k_timeout_t timeout);

/**
 * @brief Drain any pending captures, releasing their buffers
 */
void test_drain_captures(void);

/**
 * @brief Force the protocol thread to flush pending events
 *
 * @details Sends a Hello request on a dedicated session and waits for its
 * response below the protocol thread's priority, so the thread is idle on return.
 */
void test_sync(void);

/**
 * @brief Decode the outer array header, message code and request tag of a captured response
 *
 * @param buf Captured response net_buf
 * @param[out] out_cmd Populated with the decoded message code
 * @param[out] out_tag Populated with the echoed tag, or @ref STOW_MSG_ABSENT for null; may be NULL
 * @param[out] dec Initialized decoder, positioned after the header.
 *                 Caller is responsible for finishing the list decode.
 * @param dec_states Number of states in @p dec
 *
 * @return true on success
 */
bool test_decode_response_header(
    struct net_buf* buf, uint32_t* out_cmd, uint32_t* out_tag, zcbor_state_t* dec, size_t dec_states);

/**
 * @brief Decode a captured Error response
 *
 * @param buf Captured response net_buf
 * @param[out] out_error Populated with the decoded error
 *
 * @return true when @p buf holds a well-formed Error
 */
bool test_decode_error(struct net_buf* buf, struct test_error* out_error);

/**
 * @brief Encode a request with no arguments [cmd, tag] into out_buf
 *
 * @return Encoded length on success, negative errno on failure
 */
int test_build_simple(uint8_t* out_buf, size_t out_buf_size, uint32_t cmd, uint32_t tag);

/**
 * @brief Encode a request with one item [cmd, tag, id]
 */
int test_build_with_id(uint8_t* out_buf, size_t out_buf_size, uint32_t cmd, uint32_t tag, uint32_t item_id);

/**
 * @brief Reset shared test state between tests
 */
void test_reset(void);
