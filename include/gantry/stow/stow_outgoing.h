/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Writing a Stow message into a buffer from a connection's transport and sending it
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#pragma once

#include <gantry/stow/stow_connection.h>
#include <gantry/stow/stow_msg.h>
#include <stdint.h>
#include <zephyr/net_buf.h>

/**
 * @addtogroup stow_internals
 * @{
 */

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

/**
 * @brief A Stow message on its way to a transport: a buffer from the transport's pool and the codec writer filling it
 *
 * @details Begin it with @ref stow_outgoing_begin, write it through @ref stow_outgoing.writer, then hand it on with
 * @ref stow_outgoing_send, @ref stow_outgoing_finish or @ref stow_outgoing_drop.
 */
struct stow_outgoing
{
    struct stow_msg_writer writer; /**< Writes the message with stow_msg_write and the stow_msg_put_* functions */
    /** @cond INTERNAL_HIDDEN */
    struct net_buf* buf;
    struct stow_connection* connection;
    /** @endcond */
};

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief Send one complete Stow message through an open connection's transport, dropping it when the transport refuses
 * it
 *
 * @param connection Connection the message belongs to
 * @param buf The message, ownership is always taken
 *
 * @return SUCCESS when the transport took the message, otherwise the transport's error
 * @releases net_buf buf
 */
int stow_transport_send(struct stow_connection* connection, struct net_buf* buf);

/**
 * @brief Begin an outgoing message on an open connection
 *
 * @details The writer's budget is the buffer's room after the transport's headroom and tailroom, capped at @p limit.
 *
 * @param[out] out The message
 * @param connection The connection the message is for
 * @param limit Largest message the receiver accepts, or 0 for no limit beyond the buffer
 *
 * @return SUCCESS when the message is begun
 * @return -EBUSY when the transport has no free buffer
 * @acquires stow_outgoing out on-success
 */
int stow_outgoing_begin(struct stow_outgoing* out, struct stow_connection* connection, uint32_t limit);

/**
 * @brief Finish an outgoing message and hand it to its connection's transport
 *
 * @details A response that does not fit is sent as an Error carrying the response's tag and the error. Any other
 * message that does not fit is dropped, as is one the transport refuses.
 *
 * @param out The message, always consumed
 *
 * @return SUCCESS when the transport took the message, otherwise the codec's or the transport's error
 * @releases stow_outgoing out
 */
int stow_outgoing_send(struct stow_outgoing* out);

/**
 * @brief Finish an outgoing message into a buffer the caller sends later with @ref stow_transport_send
 *
 * @details A response that does not fit becomes an Error, as in @ref stow_outgoing_send.
 *
 * @param out The message, always consumed
 * @param[out] buf_out The finished message
 *
 * @return SUCCESS, or the codec's error when the message does not fit
 * @releases stow_outgoing out
 * @acquires net_buf buf_out on-success
 */
int stow_outgoing_finish(struct stow_outgoing* out, struct net_buf** buf_out);

/**
 * @brief Drop an outgoing message that will not be sent
 *
 * @param out The message
 * @releases stow_outgoing out
 */
void stow_outgoing_drop(struct stow_outgoing* out);

/**
 * @}
 */
