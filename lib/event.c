/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @author Demizo (demizodemazo@gmail.com)
 * @brief Event implementation
 *
 *
 */

#include <gantry/error.h>
#include <gantry/event.h>
#include <gantry/memory.h>
#include <gantry/ownership.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

/**
 * @brief Logger for module
 */
LOG_MODULE_REGISTER(event, CONFIG_EVENT_LOG_LEVEL);

//**********************************************************
//* Static Function Declarations
//**********************************************************

static void release_event(void* block, void* next);

//**********************************************************
//* Static Variable Definitions
//**********************************************************

//**********************************************************
//* Static Function Definitions
//**********************************************************

/**
 * @brief Call the event type's on_free, if it has one, and hand back the next event, before the event's block is freed
 *
 * @param block The event being freed
 * @param[out] next The next event in the chain, whose reference passes to the caller
 */
static void release_event(void* block, void* next)
{
    event_t* event = block;
    if (event->type->on_free != NULL)
    {
        event->type->on_free(event);
    }
    *(event_t**)next = event->next_event;
}

//**********************************************************
//* Public Function Definitions
//**********************************************************

event_t* event_alloc(const event_type_t* type, size_t payload_size)
{
    // Account for event header size in total size
    size_t total_size = sizeof(event_t) + payload_size;
    event_t* event = mem_alloc(total_size);
    if (event == NULL)
    {
        LOG_ERR("Failed to allocate event");
        return NULL;
    }

    event_init(event, type, payload_size);

    LOG_DBG("Event allocated: type: %d, payload size: %zu", type->id, payload_size);

    return event;
}

void event_ref(event_t* event)
{
    mem_ref(event);
    LOG_DBG("Incremented reference count for event");
}

void event_unref(event_t* event)
{
    if (event == NULL)
    {
        return;
    }
    LOG_DBG("Decremented reference count for event");

    // The chain is read only once an event is freed, when nothing else holds it
    do
    {
        event_t* next = NULL;
        mem_unref_with(event, release_event, &next);
        event = next;
    } while (event != NULL);
}

void event_init(event_t* event, const event_type_t* type, size_t payload_size)
{
    event->next_event = NULL;
    event->type = type;
    event->data.len = payload_size;
}
