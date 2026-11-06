/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Outgoing Stow messages, from a buffer of the transport's pool to the transport
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#include <gantry/error.h>
#include <gantry/ownership.h>
#include <gantry/stow/stow_connection.h>
#include <gantry/stow/stow_msg.h>
#include <gantry/stow/stow_transport.h>
#include <stdbool.h>
#include <sys/errno.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/__assert.h>

//**********************************************************
//* Public Function Definitions
//**********************************************************

int stow_transport_send(struct stow_connection* connection, struct net_buf* buf)
{
    struct stow_transport* transport = connection->transport;
    int ret = transport->send(transport, connection, buf);
    if (ret != SUCCESS)
    {
        net_buf_unref(buf);
    }
    return ret;
}

int stow_outgoing_begin(struct stow_outgoing* out, struct stow_connection* connection, uint32_t limit)
{
    struct stow_transport* transport = connection->transport;
    struct net_buf* buf = net_buf_alloc(transport->pool, K_NO_WAIT);
    if (buf == NULL)
    {
        return -EBUSY;
    }
    __ASSERT(
        transport->headroom + transport->tailroom <= buf->size,
        "Begin only on a connection opened on a transport stow_transport_usable accepts");
    net_buf_reserve(buf, transport->headroom);

    size_t budget = net_buf_tailroom(buf) - transport->tailroom;
    if (limit != 0U && limit < budget)
    {
        budget = limit;
    }
    stow_msg_writer_init(&out->writer, net_buf_tail(buf), budget);
    out->buf = buf;
    out->connection = connection;
    PASS_OWNERSHIP(buf);
    return SUCCESS;
}

int stow_outgoing_send(struct stow_outgoing* out)
{
    struct stow_connection* connection = out->connection;
    struct net_buf* buf = NULL;
    int ret = stow_outgoing_finish(out, &buf);
    if (ret != SUCCESS)
    {
        return ret;
    }
    return stow_transport_send(connection, buf);
}

int stow_outgoing_finish(struct stow_outgoing* out, struct net_buf** buf_out)
{
    struct stow_msg_writer* writer = &out->writer;
    const struct stow_msg written = writer->msg;
    bool response =
        !stow_msg_is_request(written.code) && written.code != STOW_MSG_UPDATE && written.code != STOW_MSG_ERROR;

    size_t len = 0;
    int ret = stow_msg_finish(writer, &len);
    if (ret != SUCCESS && response)
    {
        const struct stow_msg error = {
            .code = STOW_MSG_ERROR,
            .tag = written.tag,
            .error = { ret, STOW_MSG_ABSENT, STOW_MSG_ABSENT },
        };
        (void)stow_msg_write(writer, &error);
        ret = stow_msg_finish(writer, &len);
    }

    struct net_buf* buf = out->buf;
    PASS_OWNERSHIP(out);
    if (ret != SUCCESS)
    {
        net_buf_unref(buf);
        return ret;
    }
    net_buf_add(buf, len);
    *buf_out = buf;
    return SUCCESS;
}

void stow_outgoing_drop(struct stow_outgoing* out)
{
    struct net_buf* buf = out->buf;
    net_buf_unref(buf);
    PASS_OWNERSHIP(out);
}
