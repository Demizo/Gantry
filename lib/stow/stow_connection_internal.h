/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief The server and client runtime instances that a connection opens sessions on, and the client's way onto a
 * connection
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#pragma once

#include <gantry/stow/stow_runtime.h>

struct stow_client_endpoint;
struct stow_connection;

/**
 * @brief The server's sessions, one per open connection, in a build with a server
 */
extern struct stow_runtime stow_protocol_runtime;

/**
 * @brief The client's sessions, one per connection a client opened on
 */
extern struct stow_runtime stow_client_runtime;

/**
 * @brief Open a client session on a connection, only while the connection is open
 *
 * @param connection The connection
 * @param client Client the session is opened with
 *
 * @return SUCCESS, -ENOTCONN when the connection is not open, or the error of stow_runtime_open()
 */
int z_stow_connection_open_client(struct stow_connection* connection, const struct stow_client_endpoint* client);
