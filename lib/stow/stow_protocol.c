/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Stow protocol server
 *
 * @details Answers each session's requests through the internal Stow API, and sends a subscribed session an Update
 * when its item changes. The server's thread drains a session runtime instance that carries the sessions.
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#include <gantry/error.h>
#include <gantry/event.h>
#include <gantry/memory.h>
#include <gantry/stow/stow.h>
#include <gantry/stow/stow_event.h>
#include <gantry/stow/stow_msg.h>
#include <gantry/stow/stow_protocol.h>
#include <gantry/stow/stow_runtime.h>
#include <generated_stow_items.h>
#include <stddef.h>
#include <string.h>
#include <sys/errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/atomic.h>

#include "gantry/stow/types/stow_types.h"
#include "stow_connection_internal.h"
#include "zephyr/toolchain.h"

/**
 * @brief Logger for module
 */
LOG_MODULE_REGISTER(stow_protocol, CONFIG_STOW_PROTOCOL_LOG_LEVEL);

//**********************************************************
//* Local Definitions
//**********************************************************

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

/**
 * @brief Per-session state
 */
struct protocol_session
{
    struct stow_session base;                    /**< The runtime's session */
    stow_role_t roles;                           /**< Roles the peer holds, granted when the connection opened */
    ATOMIC_DEFINE(subscriptions, STOW_ID_COUNT); /**< Bitfield of item subscriptions */
};

/**
 * @brief Applies one entry of a Set, Subscribe or Unsubscribe
 */
typedef int (*apply_fn)(struct protocol_session* session, const struct stow_msg_entry* entry);

//**********************************************************
//* Static Function Declarations
//**********************************************************

static void run_server(void* p1, void* p2, void* p3);
static void handle_message(struct protocol_session* session, const struct net_buf* rx);
static void answer(struct protocol_session* session, const struct net_buf* rx, struct stow_msg_writer* writer);
static void dispatch_request(
    struct protocol_session* session, struct stow_msg_reader* reader, const struct stow_msg* req,
    struct stow_msg_writer* writer);
static void handle_hello(struct protocol_session* session, const struct stow_msg* req, struct stow_msg_writer* writer);
static int write_hello(struct protocol_session* session, struct stow_msg_writer* writer, uint8_t tag);
static void handle_describe(struct stow_msg_reader* reader, const struct stow_msg* req, struct stow_msg_writer* writer);
static uint32_t next_described(const atomic_t* filter, uint32_t id);
static void handle_get(
    struct protocol_session* session, struct stow_msg_reader* reader, const struct stow_msg* req,
    struct stow_msg_writer* writer);
static int put_value(struct protocol_session* session, struct stow_msg_writer* writer, uint16_t id);
static void apply_entries(
    struct protocol_session* session, struct stow_msg_reader* reader, const struct stow_msg* req,
    struct stow_msg_writer* writer, apply_fn apply);
static int apply_set(struct protocol_session* session, const struct stow_msg_entry* entry);
static int apply_subscribe(struct protocol_session* session, const struct stow_msg_entry* entry);
static int apply_unsubscribe(struct protocol_session* session, const struct stow_msg_entry* entry);
static void reply_error(struct stow_msg_writer* writer, uint8_t tag, int err, uint32_t item, uint32_t index);
static int resolve_item(const struct stow_msg_items* items, struct stow_msg_entry* entry);

static void open_session(struct protocol_session* session);
#ifdef CONFIG_STOW_PROTOCOL_RESPONSE_CHECK
static void check_responses_fit(struct protocol_session* session);
#endif
static void close_session(struct protocol_session* session);
static void change_roles(struct protocol_session* session, stow_role_t roles);
static void handle_update(struct protocol_session* session, event_t* event);
static void emit_update(struct protocol_session* session, enum stow_item_id id, data_value_t value);
static void remove_subscription(struct protocol_session* session, enum stow_item_id id);
static void on_stow_update(event_t* event);

//**********************************************************
//* Static Variable Definitions
//**********************************************************

/**
 * @brief Internal stow subscription used by the protocol thread on behalf of
 * external sessions.
 */
static struct stow_subscription stow_protocol_subscription = {
    .mode = STOW_SUBSCRIPTION_COPY,
    .cb = on_stow_update,
};

/**
 * @brief Stow session slots
 */
static struct protocol_session sessions[CONFIG_STOW_PROTOCOL_MAX_SESSIONS];

/**
 * @brief Number of sessions currently subscribed to each item
 */
static uint16_t item_subscription_counts[STOW_ID_COUNT];

/**
 * @brief Resolver for every request: a wire item ID is the server's item of that ID
 */
static const struct stow_msg_items server_items = { .resolve = resolve_item };

/**
 * @brief The server's sessions, one per open connection
 */
STOW_RUNTIME_DEFINE(stow_protocol_runtime, sessions, base, CONFIG_STOW_PROTOCOL_QUEUE_SIZE);

/**
 * @brief The server's thread
 */
K_THREAD_DEFINE(
    stow_protocol_thread, CONFIG_STOW_PROTOCOL_THREAD_STACK_SIZE, run_server, NULL, NULL, NULL,
    CONFIG_STOW_PROTOCOL_THREAD_PRIORITY, 0, 0);

//**********************************************************
//* Static Function Definitions
//**********************************************************

static void run_server(void* p1, void* p2, void* p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);
    struct stow_runtime_input input;
    while (true)
    {
        if (stow_runtime_next(&stow_protocol_runtime, K_FOREVER, &input) != SUCCESS)
        {
            continue;
        }
        struct protocol_session* session = CONTAINER_OF(input.session, struct protocol_session, base);
        switch (input.kind)
        {
            case STOW_RUNTIME_OPENED:
                open_session(session);
                break;
            case STOW_RUNTIME_CLOSED:
                close_session(session);
                break;
            case STOW_RUNTIME_MESSAGE:
                handle_message(session, input.buf);
                break;
            case STOW_RUNTIME_WORK:
                change_roles(session, (stow_role_t)input.arg);
                break;
            case STOW_RUNTIME_BROADCAST:
                handle_update(session, input.event);
                break;
        }
        stow_runtime_done(&input);
    }
}

/**
 * @brief Answer a received message
 *
 * @param session Session the message arrived on
 * @param rx The message
 */
static void handle_message(struct protocol_session* session, const struct net_buf* rx)
{
    struct stow_outgoing out;
    int ret = stow_outgoing_begin(&out, session->base.connection, 0U);
    if (ret != SUCCESS)
    {
        LOG_ERR("No response buffer (%d)", ret);
        return;
    }
    answer(session, rx, &out.writer);
    ret = stow_outgoing_send(&out);
    if (ret != SUCCESS)
    {
        LOG_WRN("Dropped a response (%d)", ret);
    }
}

/**
 * @brief Write the response or Error that a request earns
 *
 * @param session Session the request arrived on
 * @param rx The request
 * @param writer Writer of the answer
 */
static void answer(struct protocol_session* session, const struct net_buf* rx, struct stow_msg_writer* writer)
{
    struct stow_msg_reader reader;
    struct stow_msg req;
    int ret = stow_msg_read(&reader, rx->data, rx->len, &server_items, &req);
    if (ret == SUCCESS)
    {
        dispatch_request(session, &reader, &req, writer);
    }
    else
    {
        LOG_WRN("Request decode failed (%d)", ret);
        reply_error(writer, req.tag, ret, req.error.item, STOW_MSG_ABSENT);
    }
}

static void dispatch_request(
    struct protocol_session* session, struct stow_msg_reader* reader, const struct stow_msg* req,
    struct stow_msg_writer* writer)
{
    switch (req->code)
    {
        case STOW_MSG_HELLO:
            handle_hello(session, req, writer);
            break;
        case STOW_MSG_DESCRIBE:
            handle_describe(reader, req, writer);
            break;
        case STOW_MSG_GET:
            handle_get(session, reader, req, writer);
            break;
        case STOW_MSG_SET:
            apply_entries(session, reader, req, writer, apply_set);
            break;
        case STOW_MSG_SUBSCRIBE:
            apply_entries(session, reader, req, writer, apply_subscribe);
            break;
        case STOW_MSG_UNSUBSCRIBE:
            apply_entries(session, reader, req, writer, apply_unsubscribe);
            break;
        default:
            ASSERT(false, "Unexpected message code %u", req->code);
            break;
    }
}

static void handle_hello(struct protocol_session* session, const struct stow_msg* req, struct stow_msg_writer* writer)
{
    int ret = write_hello(session, writer, req->tag);
    if (ret != SUCCESS)
    {
        reply_error(writer, req->tag, ret, STOW_MSG_ABSENT, STOW_MSG_ABSENT);
    }
}

/**
 * @brief Write a Hello Response for a session
 *
 * @param session Session the response is for
 * @param writer Writer of the response
 * @param tag Tag of the request being answered
 *
 * @return SUCCESS when the response was written
 * @return -E2BIG when it does not fit
 * @return the error from @ref STOW_GET when the StowHash cannot be read
 */
static int write_hello(struct protocol_session* session, struct stow_msg_writer* writer, uint8_t tag)
{
    data_value_t hash = { 0 };
    int ret = STOW_GET(STOW_ID_STOW_HASH, &hash);
    if (ret != SUCCESS)
    {
        return ret;
    }

    const char* text = hash.data.string_value;
    const struct stow_msg hello = {
        .code = STOW_MSG_HELLO_RESPONSE,
        .tag = tag,
        .hello = {
            .stow_hash = { .value = (const uint8_t*)text, .len = strlen(text) },
            .roles = session->roles,
            .role_names = g_stow_role_names,
            .role_count = STOW_ROLE_COUNT,
        },
    };
    ret = stow_msg_write(writer, &hello);
    STOW_RELEASE(STOW_ID_STOW_HASH, &hash);
    return ret;
}

static void handle_describe(struct stow_msg_reader* reader, const struct stow_msg* req, struct stow_msg_writer* writer)
{
    if (req->describe.start >= STOW_ID_COUNT)
    {
        reply_error(writer, req->tag, -ENOENT, req->describe.start, STOW_MSG_ABSENT);
        return;
    }

    ATOMIC_DEFINE(named, STOW_ID_COUNT) = { 0 };
    for (uint16_t i = 0; i < req->count; i++)
    {
        struct zcbor_string name;
        (void)stow_msg_next_name(reader, &name);
        const struct stow_item_const_metadata* item = stow_item_find((const char*)name.value, name.len);
        if (item != NULL)
        {
            atomic_set_bit(named, (int)item->id);
        }
    }

    (void)stow_msg_write(writer, &(struct stow_msg){ .code = STOW_MSG_DESCRIBE_RESPONSE, .tag = req->tag });
    const atomic_t* filter = req->describe.named ? named : NULL;
    uint32_t first = next_described(filter, req->describe.start);
    for (uint32_t id = first; id < STOW_ID_COUNT; id = next_described(filter, id + 1))
    {
        if (stow_msg_put_description(writer, &g_stow_const_metadata[id]) != SUCCESS)
        {
            if (id == first)
            {
                reply_error(writer, req->tag, -E2BIG, id, STOW_MSG_ABSENT);
            }
            return;
        }
    }
}

/**
 * @brief Find the next item to describe
 *
 * @param filter Bitmap of item IDs to describe, or NULL for every item
 * @param id First item ID to consider
 *
 * @return The first described item ID at or after @p id, or STOW_ID_COUNT when there is none
 */
static uint32_t next_described(const atomic_t* filter, uint32_t id)
{
    while (id < STOW_ID_COUNT && filter != NULL && !atomic_test_bit(filter, (int)id))
    {
        id++;
    }
    return id;
}

static void handle_get(
    struct protocol_session* session, struct stow_msg_reader* reader, const struct stow_msg* req,
    struct stow_msg_writer* writer)
{
    (void)stow_msg_write(
        writer, &(struct stow_msg){ .code = STOW_MSG_GET_RESPONSE, .tag = req->tag, .count = req->count });
    for (uint16_t i = 0; i < req->count; i++)
    {
        struct stow_msg_entry entry;
        int ret = stow_msg_next_entry(reader, &entry);
        if (ret == SUCCESS)
        {
            ret = put_value(session, writer, entry.local);
            stow_msg_entry_release(&entry);
        }
        if (ret != SUCCESS)
        {
            reply_error(writer, req->tag, ret, entry.id, (ret == -E2BIG) ? STOW_MSG_ABSENT : i);
            return;
        }
    }
}

/**
 * @brief Read an item with the session's roles and put it as the next entry of a Get Response
 *
 * @param session Session whose roles the read is checked against
 * @param writer Writer of the Get Response
 * @param id Item to read
 *
 * @return SUCCESS, the error from @ref STOW_GET_EXTERNAL, or the writer's error
 */
static int put_value(struct protocol_session* session, struct stow_msg_writer* writer, uint16_t id)
{
    data_value_t value = { 0 };
    int ret = STOW_GET_EXTERNAL(session->roles, (enum stow_item_id)id, &value);
    if (ret != SUCCESS)
    {
        return ret;
    }
    const struct stow_msg_entry entry = { .id = id, .codec = g_stow_const_metadata[id].interface, .value = value };
    ret = stow_msg_put_entry(writer, &entry);
    STOW_RELEASE((enum stow_item_id)id, &value);
    return ret;
}

/**
 * @brief Apply each entry in order, answering OK or an Error naming the first entry that fails
 *
 * @details Entries before the failing one stay applied; the Error carries the failing entry's index.
 *
 * @param session Session the request arrived on
 * @param reader Reader of the request
 * @param req The request
 * @param writer Writer of the answer
 * @param apply Applies one entry
 */
static void apply_entries(
    struct protocol_session* session, struct stow_msg_reader* reader, const struct stow_msg* req,
    struct stow_msg_writer* writer, apply_fn apply)
{
    for (uint16_t i = 0; i < req->count; i++)
    {
        struct stow_msg_entry entry;
        int ret = stow_msg_next_entry(reader, &entry);
        if (ret == SUCCESS)
        {
            ret = apply(session, &entry);
            stow_msg_entry_release(&entry);
        }
        if (ret != SUCCESS)
        {
            reply_error(writer, req->tag, ret, entry.id, i);
            return;
        }
    }
    (void)stow_msg_write(writer, &(struct stow_msg){ .code = STOW_MSG_OK, .tag = req->tag });
}

static int apply_set(struct protocol_session* session, const struct stow_msg_entry* entry)
{
    return STOW_SET_EXTERNAL(session->roles, (enum stow_item_id)entry->local, entry->value);
}

/**
 * @brief Subscribe a session to one item
 *
 * @param session Session to subscribe
 * @param entry Entry naming the item
 *
 * @return SUCCESS when the session is subscribed, including when it already was
 * @return -EACCES when the session's roles cannot read the item
 * @return the error from @ref stow_subscribe_external
 */
static int apply_subscribe(struct protocol_session* session, const struct stow_msg_entry* entry)
{
    enum stow_item_id id = (enum stow_item_id)entry->local;
    if (atomic_test_bit(session->subscriptions, (int)id))
    {
        return SUCCESS;
    }

    if (!stow_can_read(session->roles, id))
    {
        return -EACCES;
    }

    if (item_subscription_counts[id] == 0)
    {
        int ret = stow_subscribe_external(session->roles, id, &stow_protocol_subscription);
        if (ret != SUCCESS)
        {
            return ret;
        }
    }
    item_subscription_counts[id]++;
    atomic_set_bit(session->subscriptions, (int)id);
    return SUCCESS;
}

static int apply_unsubscribe(struct protocol_session* session, const struct stow_msg_entry* entry)
{
    remove_subscription(session, (enum stow_item_id)entry->local);
    return SUCCESS;
}

/**
 * @brief Replace whatever was written with an Error
 *
 * @param writer Writer of the response
 * @param tag Tag of the request being answered, or @ref STOW_TAG_NONE
 * @param err Negative errno describing the failure
 * @param item Item that failed, or @ref STOW_MSG_ABSENT
 * @param index Entry that failed as it was applied, or @ref STOW_MSG_ABSENT
 */
static void reply_error(struct stow_msg_writer* writer, uint8_t tag, int err, uint32_t item, uint32_t index)
{
    (void)stow_msg_write(
        writer, &(struct stow_msg){ .code = STOW_MSG_ERROR, .tag = tag, .error = { err, item, index } });
}

static int resolve_item(const struct stow_msg_items* items, struct stow_msg_entry* entry)
{
    ARG_UNUSED(items);
    if (!stow_is_id_valid(entry->id))
    {
        return -ENOENT;
    }
    entry->local = (uint16_t)entry->id;
    entry->codec = g_stow_const_metadata[entry->id].interface;
    return SUCCESS;
}

/**
 * @brief Take the roles the connection granted, before anything else for the session is handled
 *
 * @param session The session
 */
static void open_session(struct protocol_session* session)
{
    session->roles = (stow_role_t)POINTER_TO_UINT(session->base.context);
#ifdef CONFIG_STOW_PROTOCOL_RESPONSE_CHECK
    check_responses_fit(session);
#endif
}

#ifdef CONFIG_STOW_PROTOCOL_RESPONSE_CHECK
/**
 * @brief Assert that the Hello Response and every item's description fit a session's transport
 *
 * @details Writes into an outgoing message that is dropped, and skips the check when no buffer is free.
 *
 * @param session Session whose transport is checked
 */
static void check_responses_fit(struct protocol_session* session)
{
    struct stow_outgoing out;
    if (stow_outgoing_begin(&out, session->base.connection, 0U) != SUCCESS)
    {
        LOG_WRN("Skipped the response check, no buffer free");
        return;
    }

    int ret = write_hello(session, &out.writer, STOW_TAG_MAX);
    ASSERT(ret == SUCCESS, "The Hello Response does not fit this transport (%d)", ret);
    for (uint32_t id = 0; id < STOW_ID_COUNT; id++)
    {
        (void)stow_msg_write(
            &out.writer, &(struct stow_msg){ .code = STOW_MSG_DESCRIBE_RESPONSE, .tag = STOW_TAG_MAX });
        ret = stow_msg_put_description(&out.writer, &g_stow_const_metadata[id]);
        ASSERT(
            ret == SUCCESS, "Item %u's description does not fit a Describe Response on this transport (%d)", id, ret);
    }
    stow_outgoing_drop(&out);
}
#endif

static void close_session(struct protocol_session* session)
{
    for (size_t id = 0; id < STOW_ID_COUNT; id++)
    {
        remove_subscription(session, (enum stow_item_id)id);
    }
}

/**
 * @brief Give a session new roles, revoking the subscriptions they cannot read
 *
 * @param session The session
 * @param roles The new role bitmask
 */
static void change_roles(struct protocol_session* session, stow_role_t roles)
{
    session->roles = roles;

    for (size_t id = 0; id < STOW_ID_COUNT; id++)
    {
        if (!atomic_test_bit(session->subscriptions, (int)id))
        {
            continue;
        }
        if (!stow_can_read(session->roles, (enum stow_item_id)id))
        {
            remove_subscription(session, (enum stow_item_id)id);
        }
    }
}

/**
 * @brief Send a session the Update in a Stow update event, if it is subscribed
 *
 * @param session The session
 * @param event The Stow update event
 */
static void handle_update(struct protocol_session* session, event_t* event)
{
    const struct stow_update_event_payload* payload = stow_update_payload(event);
    const enum stow_item_id id = (enum stow_item_id)payload->metadata->id;

    if (!atomic_test_bit(session->subscriptions, (int)id))
    {
        return;
    }

    if (!stow_can_read(session->roles, id))
    {
        // Auto-revoke defensively in case a role change missed it.
        remove_subscription(session, id);
        return;
    }

    emit_update(session, id, payload->value_copy);
}

static void emit_update(struct protocol_session* session, enum stow_item_id id, data_value_t value)
{
    struct stow_outgoing out;
    int ret = stow_outgoing_begin(&out, session->base.connection, 0U);
    if (ret == SUCCESS)
    {
        (void)stow_msg_write(
            &out.writer, &(struct stow_msg){ .code = STOW_MSG_UPDATE, .tag = STOW_TAG_NONE, .count = 1 });
        const struct stow_msg_entry entry = { .id = id, .codec = g_stow_const_metadata[id].interface, .value = value };
        (void)stow_msg_put_entry(&out.writer, &entry);
        ret = stow_outgoing_send(&out);
    }
    if (ret != SUCCESS)
    {
        LOG_WRN("Dropped Update for item %u (%d)", (uint32_t)id, ret);
    }
}

static void remove_subscription(struct protocol_session* session, enum stow_item_id id)
{
    if (!atomic_test_bit(session->subscriptions, (int)id))
    {
        // Already not subscribed
        return;
    }

    atomic_clear_bit(session->subscriptions, (int)id);
    item_subscription_counts[id]--;

    if (item_subscription_counts[id] == 0)
    {
        (void)stow_unsubscribe(id, &stow_protocol_subscription);
    }
}

static void on_stow_update(event_t* event)
{
    EVENT_REF(event);
    if (stow_runtime_broadcast(&stow_protocol_runtime, event) != SUCCESS)
    {
        LOG_WRN("Event dropped, queue full");
    }
}

//**********************************************************
//* Public Function Definitions
//**********************************************************

int stow_protocol_set_roles(struct stow_connection* connection, stow_role_t roles)
{
    /* The resource checker takes only an identifier for a released argument */
    struct net_buf* no_buffer = NULL;
    int ret = stow_runtime_post(&stow_protocol_runtime, connection, roles, no_buffer);
    if (ret == -ENOTCONN)
    {
        LOG_WRN("Roles set for a connection with no server session");
        return SUCCESS;
    }
    return ret;
}
