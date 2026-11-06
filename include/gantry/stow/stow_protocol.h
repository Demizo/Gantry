/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Stow protocol
 *
 * @details Owns a dedicated thread that bridges external sessions
 * to the internal Stow API. Each open @ref stow_connection has a session.
 * Responses are allocated from the connection's transport pool with its headroom and tailroom so the
 * transport can wrap the Stow protocol without copying.
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#pragma once

#include <gantry/stow/stow_connection.h>
#include <gantry/stow/types/stow_types.h>
#include <stdint.h>

/**
 * @addtogroup stow_protocol Stow Protocol
 * @{
 */

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief Update the roles of a connection's server session
 *
 * @details Updates the session's roles. Active subscriptions that no longer satisfy
 * the new roles are automatically revoked.
 *
 * @note A session with no roles has no access to any item.
 *
 * @param connection The connection whose session to update
 * @param roles The new role bitmask
 *
 * @return SUCCESS when the change is queued, or the connection has no server session
 * @return -ENOBUFS when the protocol queue is full
 */
int stow_protocol_set_roles(struct stow_connection* connection, stow_role_t roles);

/**
 * @}
 */
