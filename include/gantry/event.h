/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Events for interprocess communication
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 *
 */

#pragma once

#include <gantry/buffer.h>
#include <gantry/memory.h>
#include <stddef.h>
#include <zephyr/kernel.h>

/**
 * @defgroup events Events
 *
 * @brief Events for interprocess communication
 *
 * @details Communication between threads is accomplished by passing events. There is a single event structure with a
 * type field to indicate event type. This ensures that all modules can communicate without needing to agree on
 * arbitrary event structures. Applications can define event types using @ref DEFINE_EVENT_TYPE.
 *
 * Events are pointers to reference counted memory blocks. Modules are responsible for
 * dereferencing events when finished. Modules may pass events to other modules via function calls, but it is the
 * receiving module's responsibility to reference count the event if it wishes to retain it.
 *
 * An event may link the next event in a chain, which it holds a reference to. Linking hands that reference to the
 * event, and freeing the event releases it.
 *
 * @{
 */

//**********************************************************
//* Definitions
//**********************************************************

/**
 * @brief Declare a custom @ref event_type_t to be used by other modules. The event must be defined using @ref
 * DEFINE_EVENT_TYPE in the corresponding source file.
 */
#define DECLARE_EVENT_TYPE(_name) extern const event_type_t _name

/**
 * @brief Define an @ref event_type_t. Event IDs will automatically be checked for collisions.
 */
#define DEFINE_EVENT_TYPE(_id, _name, _on_free)              \
    const uint8_t CONCAT(__event_collision_check_, _id) = 0; \
    const event_type_t _name = {                             \
        .id = _id,                                           \
        .on_free = _on_free,                                 \
    };

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

/** @cond DOXYGEN_SHOULD_SKIP_THIS */
typedef struct event_t event_t;
/** @endcond  */

/**
 * @brief Function called before an event is freed
 *
 * @param event The event being freed
 */
typedef void (*event_on_free_t)(event_t* event);

/**
 * @brief Event type
 *
 * @details Applications can define event types using @ref DEFINE_EVENT_TYPE. Event types may contain reference counted
 * memory in the payload. In this case @ref on_free should be defined to dereference the event payload when the event is
 * freed.
 */
typedef struct
{
    uint32_t id;             /**< Numeric ID representing the event type */
    event_on_free_t on_free; /**< Optional function to be called before the event is freed, can be NULL */
} event_type_t;

/**
 * @brief Universal event structure
 */
struct event_t
{
    event_t* next_event;      /**< Next event in the chain, which this event holds a reference to */
    const event_type_t* type; /**< Event type */
    buffer_t data;            /**< Event data buffer */
};

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief Allocate an event
 *
 * @details An event will be allocated based on the requested size.
 *
 * @note It is recommended that you always use the EVENT_ALLOC macro which calls this function with the debug
 * information filled in.
 *
 * @param[in] type The type of the event
 * @param[in] payload_size The requested event payload size in bytes
 *
 * @return The event, with a reference count of 1, or NULL when no free block fits it
 * @acquires memory return on-non-null
 */
event_t* event_alloc(const event_type_t* type, size_t payload_size);

/**
 * @brief Convenience macro for @ref event_alloc with memory tracing
 *
 * @acquires memory return on-non-null
 */
#define EVENT_ALLOC(type, payload_size) TRACE_WRAP(event_alloc(type, payload_size))

/**
 * @brief Increment the reference count of an event
 *
 * @note It is recommended that you always use the EVENT_REF macro which calls this function with the debug
 * information filled in.
 *
 * @param[in] event The event pointer to be reference counted
 * @acquires memory event
 */
void event_ref(event_t* event);

/**
 * @brief Convenience macro for @ref event_ref with memory tracing
 *
 * @acquires memory event
 */
#define EVENT_REF(event) TRACE_WRAP_VOID(event_ref(event))

/**
 * @brief Decrement the reference count of an event
 *
 * @details The last reference frees the event, which then releases the next event in its chain.
 *
 * @note It is recommended that you always use the EVENT_UNREF macro which calls this function with the debug
 * information filled in.
 *
 * @param[in] event The event to be dereferenced, NULL does nothing
 * @releases memory event
 */
void event_unref(event_t* event);

/**
 * @brief Convenience macro for @ref event_unref with memory tracing
 *
 * @releases memory event
 */
#define EVENT_UNREF(event) TRACE_WRAP_VOID(event_unref(event))

/**
 * @brief Initialize an event structure
 *
 * @details If there is a need to initialize an event in a pre-existing memory block, this helper can be used.
 *
 * @note The size is only the length of the event data buffer. When initializing in
 * a memory block ensure the size needed to hold the event header is taken into account.
 *
 * @param[in,out] event Pointer to the event structure to initialize
 * @param[in] type The type of the event
 * @param[in] payload_size Size of the event buffer
 */
void event_init(event_t* event, const event_type_t* type, size_t payload_size);

/**
 * @}
 */
