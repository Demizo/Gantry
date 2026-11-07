/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Stow connections, which route each message to the server or the client session by its direction
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#include <gantry/error.h>
#include <gantry/stow/stow_connection.h>
#include <gantry/stow/stow_msg.h>
#include <gantry/stow/stow_outgoing.h>
#include <gantry/stow/stow_runtime.h>
#include <gantry/stow/stow_transport.h>
#include <stdbool.h>
#include <sys/errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/util.h>

#include "stow_connection_internal.h"

/**
 * @brief Logger for module
 */
LOG_MODULE_REGISTER(stow_connection, CONFIG_STOW_RUNTIME_LOG_LEVEL);

//**********************************************************
//* Static Function Declarations
//**********************************************************

static void answer_without_server(struct stow_connection* connection, uint32_t code, uint8_t tag);

//**********************************************************
//* Static Function Definitions
//**********************************************************

/**
 * @brief Answer a request in a build without a server
 *
 * @details The answer is an Error, which is never itself answered, so two such nodes cannot keep answering each other.
 */
static void answer_without_server(struct stow_connection* connection, uint32_t code, uint8_t tag)
{
    struct stow_outgoing out;
    if (stow_outgoing_begin(&out, connection, 0U) != SUCCESS)
    {
        LOG_WRN("Dropped a request with no server, no buffer to answer it");
        return;
    }

    const struct stow_msg error = {
        .code = STOW_MSG_ERROR,
        .tag = tag,
        .error = { (code == STOW_MSG_ABSENT) ? -EBADMSG : -EPROTO, STOW_MSG_ABSENT, STOW_MSG_ABSENT },
    };
    (void)stow_msg_write(&out.writer, &error);
    int ret = stow_outgoing_send(&out);
    if (ret != SUCCESS)
    {
        LOG_WRN("Dropped the answer to a request with no server (%d)", ret);
    }
}

//**********************************************************
//* Public Function Definitions
//**********************************************************

int stow_connection_open(struct stow_connection* connection, struct stow_transport* transport, stow_role_t roles)
{
    if (!stow_transport_usable(transport))
    {
        return -EINVAL;
    }

    k_spinlock_key_t key = k_spin_lock(&connection->lock);
    int ret = connection->open ? -EALREADY : SUCCESS;
    if (ret == SUCCESS)
    {
        connection->transport = transport;
        if (IS_ENABLED(CONFIG_STOW_SERVER))
        {
            ret = stow_runtime_open(&stow_server_runtime, connection, UINT_TO_POINTER(roles));
        }
        connection->open = (ret == SUCCESS);
    }
    k_spin_unlock(&connection->lock, key);
    return ret;
}

void stow_connection_close(struct stow_connection* connection)
{
    k_spinlock_key_t key = k_spin_lock(&connection->lock);
    connection->open = false;
    if (IS_ENABLED(CONFIG_STOW_CLIENT))
    {
        stow_runtime_close(&stow_client_runtime, connection);
    }
    if (IS_ENABLED(CONFIG_STOW_SERVER))
    {
        stow_runtime_close(&stow_server_runtime, connection);
    }
    k_spin_unlock(&connection->lock, key);
}

void stow_connection_receive(struct stow_connection* connection, struct net_buf* buf)
{
    uint32_t code = STOW_MSG_ABSENT;
    uint8_t tag = STOW_TAG_NONE;
    (void)stow_msg_peek(buf->data, buf->len, &code, &tag);
    bool to_server = code >= STOW_MSG_COUNT || stow_msg_is_request(code);

    struct stow_runtime* runtime = NULL;
    if (to_server && IS_ENABLED(CONFIG_STOW_SERVER))
    {
        runtime = &stow_server_runtime;
    }
    else if (!to_server && IS_ENABLED(CONFIG_STOW_CLIENT))
    {
        runtime = &stow_client_runtime;
    }

    k_spinlock_key_t key = k_spin_lock(&connection->lock);
    bool open = connection->open;
    if (open && runtime != NULL)
    {
        stow_runtime_receive(runtime, connection, buf);
    }
    k_spin_unlock(&connection->lock, key);

    if (!open)
    {
        LOG_WRN("Dropped a message on a closed connection");
    }
    else if (runtime == NULL && to_server)
    {
        /* Answered outside the spinlock, so the transport's send does not run with interrupts masked */
        answer_without_server(connection, code, tag);
    }
    else if (runtime == NULL)
    {
        LOG_WRN("Dropped message %u, which only a client takes", code);
    }
}

int z_stow_connection_open_client(struct stow_connection* connection, const struct stow_client* client)
{
    int ret = -ENOTCONN;
    k_spinlock_key_t key = k_spin_lock(&connection->lock);
    if (IS_ENABLED(CONFIG_STOW_CLIENT) && connection->open)
    {
        ret = stow_runtime_open(&stow_client_runtime, connection, client);
    }
    k_spin_unlock(&connection->lock, key);
    return ret;
}
