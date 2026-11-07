/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief The link to the peer and the client for its Stow
 *
 * @author Demizo (demizodemazo@gmail.com)
 */

#pragma once

#include <gantry/stow/stow_client.h>

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

/**
 * @brief Client for the peer's Stow, defined by each app
 */
extern const struct stow_client peer_client;

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief The link came up; open its server session for the peer's client
 *
 * @return SUCCESS, or the transport's error
 */
int peer_link_up(void);

/**
 * @brief Open a client session to the peer's server over the link
 *
 * @details Call once the peer's side of the link is up too.
 *
 * @return the results of stow_client_open
 */
int peer_link_connect(void);

/**
 * @brief Take a reference to the peer connected over the link
 *
 * @return The peer, or NULL while none is connected
 * @acquires stow_client_peer return on-non-null
 */
struct stow_client_peer* peer_link_find_peer(void);

/**
 * @brief The link went down; close its client and server sessions
 */
void peer_link_down(void);
