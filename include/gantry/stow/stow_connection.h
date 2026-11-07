/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief A Stow connection: one carrier session carrying Stow in both directions
 *
 * @details A transport embeds one connection per carrier session. It opens the connection when the peer connects,
 * hands it each complete message, and closes it when the peer leaves. The connection gives requests to the server and
 * every other message to the client session opened on it with @ref stow_client_open.
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#pragma once

#include <gantry/stow/stow_transport.h>
#include <gantry/stow/types/stow_types.h>
#include <stdbool.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>

/**
 * @addtogroup stow_transport
 * @{
 */

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

/**
 * @brief One carrier session carrying Stow in both directions
 *
 * @details Embedded in the transport's state for the carrier session, which starts zeroed.
 */
struct stow_connection
{
    /** @cond INTERNAL_HIDDEN */
    struct stow_transport* transport;
    struct k_spinlock lock; /* Guards open: a client session opens only on an open connection, and a message read
                               before a close never reaches a session a reopen creates */
    bool open;
    /** @endcond */
};

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief The carrier session opened; open the connection, with a server session when the build has a server
 *
 * @param connection The connection
 * @param transport Transport that carries the connection's messages
 * @param roles Roles the server grants the peer
 *
 * @return SUCCESS when the connection is open
 * @return -EINVAL for a transport stow_transport_usable() rejects
 * @return -EALREADY when the connection is open
 * @return -ENOMEM when every server session is open or still referenced
 */
int stow_connection_open(struct stow_connection* connection, struct stow_transport* transport, stow_role_t roles);

/**
 * @brief The carrier session closed; close the client session, if one is open, then the server session
 *
 * @param connection The connection
 */
void stow_connection_close(struct stow_connection* connection);

/**
 * @brief One complete Stow message arrived
 *
 * @details A request, or a message whose code is unreadable or unknown, goes to the server. Without a server it is
 * answered with an Error. Any other message goes to the client session, or is dropped when none is open. A message on
 * a closed connection is dropped.
 *
 * @param connection The connection
 * @param buf The message; the caller keeps its reference
 */
void stow_connection_receive(struct stow_connection* connection, struct net_buf* buf);

/**
 * @}
 */
