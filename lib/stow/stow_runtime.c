/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Stow session runtime
 *
 * @details Connections open, close and deliver to sessions from their transport's context. Opens and closes are
 * signals on the session, so a full queue cannot lose them; messages, work and broadcasts are queued. The side's thread
 * takes them one input at a time.
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#include <gantry/error.h>
#include <gantry/event.h>
#include <gantry/ownership.h>
#include <gantry/stow/stow_runtime.h>
#include <stdbool.h>
#include <sys/errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

/**
 * @brief Logger for module
 */
LOG_MODULE_REGISTER(stow_runtime, CONFIG_STOW_RUNTIME_LOG_LEVEL);

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

/**
 * @brief Where a session slot is in its life
 */
enum session_state
{
    SESSION_FREE,   /**< The slot can be taken */
    SESSION_OPEN,   /**< Open until its close is taken */
    SESSION_CLOSED, /**< Closed, and still referenced */
};

/**
 * @brief Signals raised from the transport's context, as bits so a full queue cannot lose them
 */
enum session_signal
{
    SIGNAL_OPEN = BIT(0),  /**< The session opened */
    SIGNAL_CLOSE = BIT(1), /**< The session closed */
};

//**********************************************************
//* Static Function Declarations
//**********************************************************

static struct stow_session* session_at(const struct stow_runtime* runtime, size_t index);
static bool is_findable(const struct stow_session* session);
static bool is_deliverable(const struct stow_session* session);
static struct stow_session* find_session(const struct stow_runtime* runtime, const struct stow_connection* connection);
static bool signal_close(struct stow_session* session);
static bool bind_to_session(
    struct stow_runtime* runtime, const struct stow_connection* connection, struct stow_runtime_entry* entry);
static int enqueue(struct stow_runtime* runtime, const struct stow_runtime_entry* entry, const void* held);
static struct net_buf* take_buf(struct stow_runtime_entry* entry);
static void release_buf(struct net_buf* buf);
static event_t* take_event(struct stow_runtime_entry* entry);

static bool take_close(struct stow_runtime* runtime, struct stow_runtime_input* input);
static bool take_open(struct stow_runtime* runtime, struct stow_runtime_input* input);
static bool take_broadcast(
    struct stow_runtime* runtime, const struct stow_runtime_entry* entry, struct stow_runtime_input* input);
static bool take_entry(struct stow_runtime* runtime, struct stow_runtime_input* input);

//**********************************************************
//* Static Function Definitions
//**********************************************************

static struct stow_session* session_at(const struct stow_runtime* runtime, size_t index)
{
    return (struct stow_session*)((uint8_t*)runtime->sessions + index * runtime->session_size);
}

/**
 * @brief Check that lookups by connection find a session
 *
 * @note Call with the instance locked.
 */
static bool is_findable(const struct stow_session* session)
{
    return session->state == SESSION_OPEN && (session->signals & SIGNAL_CLOSE) == 0U;
}

/**
 * @brief Check that a session was handed out OPENED and has no close pending, so it may take queued inputs
 *
 * @note Call with the instance locked.
 */
static bool is_deliverable(const struct stow_session* session)
{
    return session->state == SESSION_OPEN && session->signals == 0U;
}

/**
 * @note Call with the instance locked.
 */
static struct stow_session* find_session(const struct stow_runtime* runtime, const struct stow_connection* connection)
{
    for (size_t i = 0; i < runtime->session_count; i++)
    {
        struct stow_session* session = session_at(runtime, i);
        if (is_findable(session) && session->connection == connection)
        {
            return session;
        }
    }
    return NULL;
}

/**
 * @brief Signal a session to close, if lookups still find it
 *
 * @note Call with the instance locked.
 *
 * @return true when the close was signalled, so the caller wakes the instance
 */
static bool signal_close(struct stow_session* session)
{
    if (session == NULL || !is_findable(session))
    {
        return false;
    }
    session->signals |= SIGNAL_CLOSE;
    return true;
}

/**
 * @brief Address an entry to a connection's open session and its current generation
 *
 * @return false when the connection has no open session
 */
static bool bind_to_session(
    struct stow_runtime* runtime, const struct stow_connection* connection, struct stow_runtime_entry* entry)
{
    k_spinlock_key_t key = k_spin_lock(&runtime->lock);
    struct stow_session* session = find_session(runtime, connection);
    if (session != NULL)
    {
        entry->session = session;
        entry->generation = session->generation;
    }
    k_spin_unlock(&runtime->lock, key);
    return session != NULL;
}

/**
 * @brief Queue an entry, which then owns its buffer or event, and wake the side's thread
 *
 * @param runtime The runtime whose side takes the entry
 * @param entry The entry
 * @param held The buffer or event the entry carries
 *
 * @return SUCCESS, or -ENOBUFS when the queue is full
 * @releases * held on-success
 */
static int enqueue(struct stow_runtime* runtime, const struct stow_runtime_entry* entry, const void* held)
{
    if (MSGQ_PUT_OWNED(&runtime->queue, entry, held) != 0)
    {
        return -ENOBUFS;
    }
    k_sem_give(&runtime->wake);
    return SUCCESS;
}

/** @acquires net_buf return */
static struct net_buf* take_buf(struct stow_runtime_entry* entry)
{
    struct net_buf* buf = entry->buf;
    entry->buf = NULL;
    return buf;
}

/** @releases net_buf buf */
static void release_buf(struct net_buf* buf)
{
    if (buf != NULL)
    {
        net_buf_unref(buf);
    }
}

/** @acquires memory return */
static event_t* take_event(struct stow_runtime_entry* entry)
{
    event_t* event = entry->event;
    entry->event = NULL;
    return event;
}

/**
 * @brief Take a session's close; one closed before its OPENED was handed out drops its open reference unseen
 */
static bool take_close(struct stow_runtime* runtime, struct stow_runtime_input* input)
{
    for (size_t i = 0; i < runtime->session_count; i++)
    {
        struct stow_session* session = session_at(runtime, i);
        k_spinlock_key_t key = k_spin_lock(&runtime->lock);
        uint8_t signals = session->signals;
        if ((signals & SIGNAL_CLOSE) != 0U)
        {
            session->signals = 0U;
            session->state = SESSION_CLOSED;
        }
        k_spin_unlock(&runtime->lock, key);

        if ((signals & SIGNAL_CLOSE) == 0U)
        {
            continue;
        }
        if ((signals & SIGNAL_OPEN) != 0U)
        {
            stow_session_unref(session);
            continue;
        }
        *input = (struct stow_runtime_input){ .kind = STOW_RUNTIME_CLOSED, .session = session };
        return true;
    }
    return false;
}

/**
 * @brief Take a session's open, unless a close is already pending
 */
static bool take_open(struct stow_runtime* runtime, struct stow_runtime_input* input)
{
    for (size_t i = 0; i < runtime->session_count; i++)
    {
        struct stow_session* session = session_at(runtime, i);
        k_spinlock_key_t key = k_spin_lock(&runtime->lock);
        bool opening = (session->signals == SIGNAL_OPEN);
        if (opening)
        {
            session->signals = 0U;
        }
        k_spin_unlock(&runtime->lock, key);

        if (opening)
        {
            *input = (struct stow_runtime_input){ .kind = STOW_RUNTIME_OPENED, .session = session };
            return true;
        }
    }
    return false;
}

/**
 * @brief Hand the broadcast at the head of the queue to the next session that may take it
 *
 * @return false once every slot was walked
 */
static bool take_broadcast(
    struct stow_runtime* runtime, const struct stow_runtime_entry* entry, struct stow_runtime_input* input)
{
    while (runtime->broadcast_next < runtime->session_count)
    {
        struct stow_session* session = session_at(runtime, runtime->broadcast_next++);
        k_spinlock_key_t key = k_spin_lock(&runtime->lock);
        bool deliverable = is_deliverable(session);
        k_spin_unlock(&runtime->lock, key);
        if (deliverable)
        {
            *input = (struct stow_runtime_input){
                .kind = STOW_RUNTIME_BROADCAST,
                .session = session,
                .event = entry->event,
            };
            return true;
        }
    }
    runtime->broadcast_next = 0U;
    return false;
}

/**
 * @brief Take the entry at the head of the queue
 *
 * @details A broadcast stays at the head until every session that may take it has. A message or work for a session
 * that closed since it was queued is released.
 *
 * @return false when the entry gave no input
 */
static bool take_entry(struct stow_runtime* runtime, struct stow_runtime_input* input)
{
    struct stow_runtime_entry entry;
    (void)k_msgq_peek(&runtime->queue, &entry);
    if (entry.kind == STOW_RUNTIME_BROADCAST && take_broadcast(runtime, &entry, input))
    {
        return true;
    }

    (void)k_msgq_get(&runtime->queue, &entry, K_NO_WAIT);
    if (entry.kind == STOW_RUNTIME_BROADCAST)
    {
        event_t* event = take_event(&entry);
        EVENT_UNREF(event);
        return false;
    }

    struct net_buf* buf = take_buf(&entry);
    struct stow_session* session = entry.session;
    k_spinlock_key_t key = k_spin_lock(&runtime->lock);
    bool current = is_deliverable(session) && session->generation == entry.generation;
    k_spin_unlock(&runtime->lock, key);
    if (!current)
    {
        LOG_WRN("Dropped an entry queued for a session that closed");
        release_buf(buf);
        return false;
    }
    *input = (struct stow_runtime_input){
        .kind = entry.kind,
        .session = session,
        .arg = entry.arg,
        .buf = buf,
    };
    PASS_OWNERSHIP(buf);
    return true;
}

//**********************************************************
//* Public Function Definitions
//**********************************************************

int stow_runtime_open(struct stow_runtime* runtime, struct stow_connection* connection, const void* context)
{
    struct stow_session* free_session = NULL;
    int ret = SUCCESS;
    k_spinlock_key_t key = k_spin_lock(&runtime->lock);
    for (size_t i = 0; ret == SUCCESS && i < runtime->session_count; i++)
    {
        struct stow_session* session = session_at(runtime, i);
        if (session->state == SESSION_FREE)
        {
            free_session = (free_session == NULL) ? session : free_session;
        }
        else if (is_findable(session) && session->connection == connection)
        {
            ret = -EALREADY;
        }
    }
    if (ret == SUCCESS && free_session == NULL)
    {
        ret = -ENOMEM;
    }
    if (ret == SUCCESS)
    {
        free_session->runtime = runtime;
        free_session->connection = connection;
        free_session->context = context;
        free_session->generation++;
        atomic_set(&free_session->refs, 1);
        free_session->signals = SIGNAL_OPEN;
        free_session->state = SESSION_OPEN;
    }
    k_spin_unlock(&runtime->lock, key);

    if (ret == SUCCESS)
    {
        k_sem_give(&runtime->wake);
    }
    return ret;
}

void stow_runtime_close(struct stow_runtime* runtime, struct stow_connection* connection)
{
    k_spinlock_key_t key = k_spin_lock(&runtime->lock);
    bool closing = signal_close(find_session(runtime, connection));
    k_spin_unlock(&runtime->lock, key);

    if (closing)
    {
        k_sem_give(&runtime->wake);
    }
}

void stow_session_close(struct stow_session* session)
{
    struct stow_runtime* runtime = session->runtime;
    k_spinlock_key_t key = k_spin_lock(&runtime->lock);
    bool closing = signal_close(session);
    k_spin_unlock(&runtime->lock, key);

    if (closing)
    {
        k_sem_give(&runtime->wake);
    }
}

struct stow_session* stow_runtime_find(struct stow_runtime* runtime, struct stow_connection* connection)
{
    k_spinlock_key_t key = k_spin_lock(&runtime->lock);
    struct stow_session* session = find_session(runtime, connection);
    if (session != NULL)
    {
        stow_session_ref(session);
    }
    k_spin_unlock(&runtime->lock, key);
    return session;
}

void stow_runtime_receive(struct stow_runtime* runtime, struct stow_connection* connection, struct net_buf* buf)
{
    struct stow_runtime_entry entry = { .kind = STOW_RUNTIME_MESSAGE };
    if (buf == NULL || !bind_to_session(runtime, connection, &entry))
    {
        LOG_WRN("Dropping a message for a connection with no session open");
        return;
    }

    struct net_buf* held = net_buf_ref(buf);
    entry.buf = held;
    if (enqueue(runtime, &entry, held) != SUCCESS)
    {
        LOG_WRN("Dropping a message, queue full");
        net_buf_unref(held);
    }
}

int stow_runtime_next(struct stow_runtime* runtime, k_timeout_t timeout, struct stow_runtime_input* input)
{
    k_timepoint_t end = sys_timepoint_calc(timeout);
    while (true)
    {
        /* A queued entry's session opened before the entry was queued, so signals taken after this count cover it */
        bool queued = (k_msgq_num_used_get(&runtime->queue) > 0U);
        if (take_close(runtime, input) || take_open(runtime, input))
        {
            return SUCCESS;
        }
        if (queued && take_entry(runtime, input))
        {
            return SUCCESS;
        }
        if (!queued && k_sem_take(&runtime->wake, sys_timepoint_timeout(end)) != 0)
        {
            return -EAGAIN;
        }
    }
}

void stow_runtime_done(struct stow_runtime_input* input)
{
    struct net_buf* buf = input->buf;
    release_buf(buf);
    if (input->kind == STOW_RUNTIME_CLOSED)
    {
        struct stow_session* session = input->session;
        stow_session_unref(session);
    }
    PASS_OWNERSHIP(input);
}

int stow_runtime_post(
    struct stow_runtime* runtime, struct stow_connection* connection, uint32_t arg, struct net_buf* buf)
{
    struct stow_runtime_entry entry = { .kind = STOW_RUNTIME_WORK, .arg = arg, .buf = buf };
    if (!bind_to_session(runtime, connection, &entry))
    {
        release_buf(buf);
        return -ENOTCONN;
    }
    int ret = enqueue(runtime, &entry, buf);
    if (ret != SUCCESS)
    {
        release_buf(buf);
    }
    return ret;
}

int stow_runtime_broadcast(struct stow_runtime* runtime, event_t* event)
{
    const struct stow_runtime_entry entry = { .kind = STOW_RUNTIME_BROADCAST, .event = event };
    if (enqueue(runtime, &entry, event) != SUCCESS)
    {
        EVENT_UNREF(event);
        return -ENOBUFS;
    }
    return SUCCESS;
}

void stow_session_ref(struct stow_session* session)
{
    atomic_val_t previous = atomic_inc(&session->refs);
    ASSERT(previous > 0, "Session referenced after its last reference was released");
    ARG_UNUSED(previous);
}

void stow_session_unref(struct stow_session* session)
{
    if (session == NULL)
    {
        return;
    }
    if (atomic_dec(&session->refs) == 1)
    {
        struct stow_runtime* runtime = session->runtime;
        k_spinlock_key_t key = k_spin_lock(&runtime->lock);
        session->state = SESSION_FREE;
        k_spin_unlock(&runtime->lock, key);
    }
    PASS_OWNERSHIP(session);
}
