/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Stow's internal session runtime, which the Stow server and client each drain
 *
 * @details An instance owns a table of sessions, the signals that open and close them, and a queue. A connection
 * opens, closes and delivers to its session on an instance from its transport's context. The side that owns the
 * instance takes each input in its own thread's loop with @ref stow_runtime_next and hands it back with
 * @ref stow_runtime_done.
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#pragma once

#include <gantry/event.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

/**
 * @addtogroup stow_internals Stow Internals
 * @{
 */

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

struct stow_connection;
struct stow_runtime;

/**
 * @brief A session, embedded in the side's per-session struct
 *
 * @details The side reads the first two fields; the rest belong to the runtime.
 */
struct stow_session
{
    struct stow_connection* connection; /**< Connection the session is on */
    const void* context;                /**< The server's granted roles, or the client; from stow_runtime_open */
    /** @cond INTERNAL_HIDDEN */
    struct stow_runtime* runtime;
    uint8_t state;
    uint8_t signals;
    uint32_t generation; /* Counts the sessions the slot has held, so a queued entry outliving its session is dropped */
    atomic_t refs;       /* One for the open session, and one per stow_session_ref */
    /** @endcond */
};

/**
 * @brief What an input tells the side
 */
enum stow_runtime_input_kind
{
    STOW_RUNTIME_OPENED,    /**< The session opened; its first input */
    STOW_RUNTIME_CLOSED,    /**< The session closed; only for a session that was OPENED */
    STOW_RUNTIME_MESSAGE,   /**< A message arrived, in @ref stow_runtime_input.buf */
    STOW_RUNTIME_WORK,      /**< Work from @ref stow_runtime_post, in @ref stow_runtime_input.arg and .buf */
    STOW_RUNTIME_BROADCAST, /**< An event from @ref stow_runtime_broadcast, one input per open session */
};

/**
 * @brief One thing for the side to handle, from @ref stow_runtime_next
 */
struct stow_runtime_input
{
    enum stow_runtime_input_kind kind; /**< What happened */
    struct stow_session* session;      /**< The session it happened to */
    uint32_t arg;                      /**< Argument of WORK */
    struct net_buf* buf;               /**< Message, or WORK's buffer or NULL; borrowed until stow_runtime_done */
    event_t* event;                    /**< BROADCAST's event; borrowed until stow_runtime_done */
};

/** @cond INTERNAL_HIDDEN */

/* An entry in an instance's queue, which owns its buffer or event */
struct stow_runtime_entry
{
    enum stow_runtime_input_kind kind;
    struct stow_session* session;
    uint32_t generation;
    uint32_t arg;
    union
    {
        struct net_buf* buf; /* NULL for work posted without one */
        event_t* event;
    };
};

/** @endcond */

/**
 * @brief An instance of the runtime, defined with @ref STOW_RUNTIME_DEFINE
 */
struct stow_runtime
{
    /** @cond INTERNAL_HIDDEN */
    struct stow_session* sessions;
    size_t session_size;
    size_t session_count;
    struct k_spinlock lock; /* Guards membership, signals and generations */
    struct k_msgq queue;
    struct k_sem wake;
    size_t broadcast_next; /* Slot the broadcast at the head of the queue reaches next */
    /** @endcond */
};

//**********************************************************
//* Definitions
//**********************************************************

/**
 * @brief Define an instance
 *
 * @param _name Name of the instance
 * @param _sessions The side's array of per-session structs
 * @param _member Name of the @ref stow_session in each struct
 * @param _queue_size Number of entries the queue holds
 */
#define STOW_RUNTIME_DEFINE(_name, _sessions, _member, _queue_size)                                                  \
    static char __aligned(sizeof(void*)) _name##_queue_buffer[(_queue_size) * sizeof(struct stow_runtime_entry)];    \
    struct stow_runtime _name = {                                                                                    \
        .sessions = &(_sessions)[0]._member,                                                                         \
        .session_size = sizeof((_sessions)[0]),                                                                      \
        .session_count = ARRAY_SIZE(_sessions),                                                                      \
        .queue =                                                                                                     \
            Z_MSGQ_INITIALIZER(_name.queue, _name##_queue_buffer, sizeof(struct stow_runtime_entry), (_queue_size)), \
        .wake = Z_SEM_INITIALIZER(_name.wake, 0, 1),                                                                 \
    }

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief Open a connection's session on an instance
 *
 * @param runtime The instance
 * @param connection The connection
 * @param context What the session is opened with, for the side to read from @ref stow_session.context
 *
 * @return SUCCESS when the session is open
 * @return -EALREADY when the connection has a session open on the instance
 * @return -ENOMEM when every session of the instance is open or still referenced
 */
int stow_runtime_open(struct stow_runtime* runtime, struct stow_connection* connection, const void* context);

/**
 * @brief Close a connection's session on an instance, if one is open
 *
 * @param runtime The instance
 * @param connection The connection
 */
void stow_runtime_close(struct stow_runtime* runtime, struct stow_connection* connection);

/**
 * @brief Close a session, if it is still open
 *
 * @details Call it while the session is borrowed or referenced, so its slot cannot hold a later session.
 *
 * @param session The session
 */
void stow_session_close(struct stow_session* session);

/**
 * @brief Take a reference to a connection's open session on an instance
 *
 * @param runtime The instance
 * @param connection The connection
 *
 * @return The session, or NULL when none is open
 * @acquires stow_session return on-non-null
 */
struct stow_session* stow_runtime_find(struct stow_runtime* runtime, struct stow_connection* connection);

/**
 * @brief Queue a message for a connection's session, or drop it when none is open
 *
 * @param runtime The instance
 * @param connection The connection
 * @param buf The message; the caller keeps its reference
 */
void stow_runtime_receive(struct stow_runtime* runtime, struct stow_connection* connection, struct net_buf* buf);

/**
 * @brief Take the next input, waiting for one until @p timeout
 *
 * @details One thread per instance calls it. Signals come before queued entries, every close before any open, and a
 * session's OPENED before anything else for it. An entry for a session that closed since it was queued is released
 * here and never handed out.
 *
 * @param runtime The instance
 * @param timeout Longest to wait
 * @param[out] input The input, for @ref stow_runtime_done
 *
 * @return SUCCESS when @p input holds an input
 * @return -EAGAIN when none came before @p timeout
 * @acquires stow_runtime_input input on-success
 */
int stow_runtime_next(struct stow_runtime* runtime, k_timeout_t timeout, struct stow_runtime_input* input);

/**
 * @brief Hand back an input, releasing what it borrowed
 *
 * @details After CLOSED this also drops the open session's reference.
 *
 * @param input The input
 * @releases stow_runtime_input input
 */
void stow_runtime_done(struct stow_runtime_input* input);

/**
 * @brief Queue work for a connection's open session, handed out as WORK
 *
 * @details Work for a session that closes first is released without being handed out.
 *
 * @param runtime The instance
 * @param connection Connection whose session the work is for
 * @param arg Handed out in @ref stow_runtime_input.arg
 * @param buf Handed out in @ref stow_runtime_input.buf, or NULL; ownership is always taken
 *
 * @return SUCCESS when the work is queued
 * @return -ENOTCONN when @p connection has no session open on the instance
 * @return -ENOBUFS when the queue is full
 * @releases net_buf buf
 */
int stow_runtime_post(
    struct stow_runtime* runtime, struct stow_connection* connection, uint32_t arg, struct net_buf* buf);

/**
 * @brief Queue an event, handed out as one BROADCAST for each open session
 *
 * @param runtime The instance
 * @param event The event; ownership is always taken
 *
 * @return SUCCESS when the event is queued
 * @return -ENOBUFS when the queue is full
 * @releases memory event
 */
int stow_runtime_broadcast(struct stow_runtime* runtime, event_t* event);

/**
 * @brief Take a reference to a session, keeping its slot from reuse after it closes
 *
 * @details Take it while the session is borrowed or already referenced.
 *
 * @param session The session
 * @acquires stow_session session
 */
void stow_session_ref(struct stow_session* session);

/**
 * @brief Release a reference to a session
 *
 * @param session The reference to release, NULL does nothing
 * @releases stow_session session
 */
void stow_session_unref(struct stow_session* session);

/**
 * @}
 */
