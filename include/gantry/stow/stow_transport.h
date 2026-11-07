/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Contract between Stow and the transport that carries its messages
 *
 * @details A transport delivers whole Stow messages to a @ref stow_connection and sends the ones Stow writes.
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <zephyr/net_buf.h>

/**
 * @addtogroup stow_transport Stow Transports
 * @{
 */

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

struct stow_connection;

/**
 * @brief A transport that carries Stow messages for one or more connections
 *
 * @details Transports embed this structure and recover their own state with `CONTAINER_OF`. A transport must deliver
 * any message up to the size of its pool's buffers.
 */
struct stow_transport
{
    /**
     * @brief Send one complete Stow message
     *
     * @details Never blocks: the transport queues the message or refuses it. Stow calls it from the server thread,
     * the client thread and, in a build without a server, the caller of @ref stow_connection_receive. A transport
     * that carries more than one connection recovers the carrier session from @p connection with `CONTAINER_OF`.
     *
     * @param transport The transport to send on
     * @param connection Connection the message belongs to
     * @param buf The message, ownership is always taken
     *
     * @return SUCCESS when the transport queued the message, otherwise a negative errno
     * @releases net_buf buf
     */
    int (*send)(struct stow_transport* transport, struct stow_connection* connection, struct net_buf* buf);
    struct net_buf_pool* pool; /**< Fixed-size pool that outgoing messages are allocated from */
    size_t headroom;           /**< Bytes reserved at the head of each outgoing message */
    size_t tailroom;           /**< Bytes reserved at the tail of each outgoing message */
};

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief Check that a transport can carry Stow messages: it sends, and its fixed-size buffers outlast its headroom and
 * tailroom
 *
 * @param transport The transport, or NULL
 *
 * @return true when connections may be opened on it
 */
static inline bool stow_transport_usable(const struct stow_transport* transport)
{
    return transport != NULL && transport->send != NULL && transport->pool != NULL &&
           transport->pool->alloc->cb == &net_buf_fixed_cb &&
           transport->headroom + transport->tailroom <= transport->pool->alloc->max_alloc_size;
}

/**
 * @}
 */
