/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Message event
 *
 * @author Demizo (demizodemazo@gmail.com)
 */

#include "msg_event.h"

#include <gantry/error.h>
#include <gantry/event.h>
#include <gantry/ownership.h>

//**********************************************************
//* Local Definitions
//**********************************************************

//**********************************************************
//* Static Function Declarations
//**********************************************************

static void on_free(event_t* event);

//**********************************************************
//* Static Variable Definitions
//**********************************************************

DEFINE_EVENT_TYPE(EVENT_ID_MSG, msg_event, on_free);

//**********************************************************
//* Static Function Definitions
//**********************************************************

static void on_free(event_t* event)
{
    struct msg_event_payload* payload = (struct msg_event_payload*)event->data.buf;
    if (payload->buf != NULL)
    {
        struct net_buf* buf = payload->buf;
        net_buf_unref(buf);
        payload->buf = NULL;
    }
}

//**********************************************************
//* Public Function Definitions
//**********************************************************

int msg_event_alloc(struct net_buf* buf, event_t** event_ptr)
{
    event_t* event = EVENT_ALLOC(&msg_event, sizeof(struct msg_event_payload));
    if (event == NULL)
    {
        return -ENOMEM;
    }

    struct msg_event_payload* payload = (struct msg_event_payload*)event->data.buf;
    payload->buf = buf;
    PASS_OWNERSHIP(buf);

    *event_ptr = event;
    return SUCCESS;
}
