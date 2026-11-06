/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/irq_offload.h>
#include <zephyr/ztest.h>

#include "event.c"

struct test_payload
{
    int value;
};

static int free_call_count;

static void on_free_counter(event_t* event)
{
    ARG_UNUSED(event);
    free_call_count++;
}

DECLARE_EVENT_TYPE(test_event_no_free);
DEFINE_EVENT_TYPE(1, test_event_no_free, NULL);

DECLARE_EVENT_TYPE(test_event_with_free);
DEFINE_EVENT_TYPE(2, test_event_with_free, on_free_counter);

static void reset_free_call_count(void* fixture)
{
    ARG_UNUSED(fixture);
    free_call_count = 0;
}

static uint32_t blocks_in_use(void)
{
    uint32_t total_used = 0;
    for (uint8_t pool = 0; pool < CONFIG_MEM_POOL_COUNT; pool++)
    {
        uint32_t used = 0;
        uint32_t total = 0;
        (void)mem_get_pool_usage(pool, &used, &total);
        total_used += used;
    }
    return total_used;
}

// ---------------------------------------------------------------------------
// Suite: event_alloc
// ---------------------------------------------------------------------------

ZTEST_SUITE(event_alloc, NULL, NULL, NULL, NULL, NULL);

ZTEST(event_alloc, test_alloc_basic)
{
    event_t* event = EVENT_ALLOC(&test_event_no_free, sizeof(struct test_payload));

    zassert_not_null(event);
    zassert_equal(event->type, &test_event_no_free);
    zassert_equal(event->data.len, sizeof(struct test_payload));
    zassert_is_null(event->next_event);

    EVENT_UNREF(event);
}

ZTEST(event_alloc, test_alloc_zero_payload)
{
    event_t* event = EVENT_ALLOC(&test_event_no_free, 0);

    zassert_not_null(event);
    zassert_equal(event->data.len, 0);

    EVENT_UNREF(event);
}

ZTEST(event_alloc, test_alloc_payload_is_writable)
{
    event_t* event = EVENT_ALLOC(&test_event_no_free, sizeof(struct test_payload));

    struct test_payload* payload = (struct test_payload*)event->data.buf;
    payload->value = 42;

    zassert_equal(((struct test_payload*)event->data.buf)->value, 42);

    EVENT_UNREF(event);
}

ZTEST(event_alloc, test_alloc_returns_null_when_exhausted)
{
    event_t* events[32] = { 0 };
    int count = 0;
    while (count < (int)ARRAY_SIZE(events) &&
           (events[count] = EVENT_ALLOC(&test_event_no_free, sizeof(struct test_payload))) != NULL)
    {
        count++;
    }

    zassert_true(count < (int)ARRAY_SIZE(events), "memory pools were not exhausted");

    for (int i = 0; i < count; i++)
    {
        EVENT_UNREF(events[i]);
    }
}

// ---------------------------------------------------------------------------
// Suite: event_ref_unref
// ---------------------------------------------------------------------------

ZTEST_SUITE(event_ref_unref, NULL, NULL, NULL, NULL, NULL);

ZTEST(event_ref_unref, test_unref_frees_at_zero)
{
    event_t* event = EVENT_ALLOC(&test_event_no_free, 0);

    uint32_t used_before, total, used_after;
    mem_get_pool_usage(0, &used_before, &total);

    EVENT_UNREF(event);

    mem_get_pool_usage(0, &used_after, &total);
    zassert_equal(used_after, used_before - 1);
}

ZTEST(event_ref_unref, test_unref_null_is_a_no_op)
{
    uint32_t blocks = blocks_in_use();

    EVENT_UNREF(NULL);

    zassert_equal(blocks_in_use(), blocks);
}

// ---------------------------------------------------------------------------
// Suite: event_on_free
// ---------------------------------------------------------------------------

ZTEST_SUITE(event_on_free, NULL, NULL, reset_free_call_count, NULL, NULL);

ZTEST(event_on_free, test_on_free_called_when_last_ref_released)
{
    event_t* event = EVENT_ALLOC(&test_event_with_free, 0);

    EVENT_UNREF(event);

    zassert_equal(free_call_count, 1);
}

ZTEST(event_on_free, test_on_free_not_called_while_still_referenced)
{
    event_t* event = EVENT_ALLOC(&test_event_with_free, 0);
    EVENT_REF(event);

    EVENT_UNREF(event);
    zassert_equal(free_call_count, 0);

    EVENT_UNREF(event);
    zassert_equal(free_call_count, 1);
}

ZTEST(event_on_free, test_on_free_not_called_when_type_has_none)
{
    event_t* event = EVENT_ALLOC(&test_event_no_free, 0);

    // Must not crash despite a NULL on_free
    EVENT_UNREF(event);
    zassert_equal(free_call_count, 0);
}

#define HOLDER_STACK_SIZE 1024
#define HOLDER_PRIORITY 5

K_THREAD_STACK_DEFINE(holder_stack, HOLDER_STACK_SIZE);
static struct k_thread holder_thread;

static void release_from_thread(void* arg1, void* arg2, void* arg3)
{
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);
    event_t* held = arg1;
    EVENT_UNREF(held);
}

static void release_from_isr(const void* arg)
{
    event_t* held = (event_t*)arg;
    EVENT_UNREF(held);
}

static void release_on_second_thread(event_t* held)
{
    k_tid_t tid = k_thread_create(
        &holder_thread, holder_stack, HOLDER_STACK_SIZE, release_from_thread, held, NULL, NULL, HOLDER_PRIORITY, 0,
        K_NO_WAIT);
    k_thread_join(tid, K_FOREVER);
}

ZTEST(event_on_free, test_two_holders_releasing_from_thread_then_isr_free_once)
{
    uint32_t blocks = blocks_in_use();
    event_t* first = EVENT_ALLOC(&test_event_with_free, 0);
    event_t* second = first;
    EVENT_REF(second);

    release_on_second_thread(first);
    irq_offload(release_from_isr, second);

    zassert_equal(free_call_count, 1);
    zassert_equal(blocks_in_use(), blocks);
}

ZTEST(event_on_free, test_two_holders_releasing_from_isr_then_thread_free_once)
{
    uint32_t blocks = blocks_in_use();
    event_t* first = EVENT_ALLOC(&test_event_with_free, 0);
    event_t* second = first;
    EVENT_REF(second);

    irq_offload(release_from_isr, first);
    release_on_second_thread(second);

    zassert_equal(free_call_count, 1);
    zassert_equal(blocks_in_use(), blocks);
}

// ---------------------------------------------------------------------------
// Suite: event chains
// ---------------------------------------------------------------------------

ZTEST_SUITE(event_link, NULL, NULL, reset_free_call_count, NULL, NULL);

ZTEST(event_link, test_freeing_an_event_releases_the_next)
{
    uint32_t blocks = blocks_in_use();
    event_t* head = EVENT_ALLOC(&test_event_no_free, 0);
    event_t* tail = EVENT_ALLOC(&test_event_no_free, 0);
    head->next_event = tail;

    EVENT_UNREF(head);

    zassert_equal(blocks_in_use(), blocks);
}

ZTEST(event_link, test_releasing_an_event_that_survives_leaves_the_chain_alone)
{
    uint32_t blocks = blocks_in_use();
    event_t* head = EVENT_ALLOC(&test_event_no_free, 0);
    event_t* tail = EVENT_ALLOC(&test_event_no_free, 0);
    EVENT_REF(head);
    head->next_event = tail;

    EVENT_UNREF(head);
    zassert_equal(blocks_in_use(), blocks + 2);

    EVENT_UNREF(head);
    zassert_equal(blocks_in_use(), blocks);
}

ZTEST(event_link, test_referencing_an_event_leaves_the_next_alone)
{
    uint32_t blocks = blocks_in_use();
    event_t* head = EVENT_ALLOC(&test_event_no_free, 0);
    event_t* tail = EVENT_ALLOC(&test_event_no_free, 0);
    head->next_event = tail;
    EVENT_REF(head);

    head->next_event = NULL;
    EVENT_UNREF(tail);
    zassert_equal(blocks_in_use(), blocks + 1);

    EVENT_UNREF(head);
    EVENT_UNREF(head);
    zassert_equal(blocks_in_use(), blocks);
}

ZTEST(event_link, test_a_next_event_held_elsewhere_outlives_the_event)
{
    uint32_t blocks = blocks_in_use();
    event_t* head = EVENT_ALLOC(&test_event_with_free, 0);
    event_t* held = EVENT_ALLOC(&test_event_with_free, 0);
    event_t* last = EVENT_ALLOC(&test_event_with_free, 0);
    EVENT_REF(held);
    head->next_event = held;
    held->next_event = last;

    EVENT_UNREF(head);
    zassert_equal(blocks_in_use(), blocks + 2);
    zassert_equal(free_call_count, 1);

    EVENT_UNREF(held);
    zassert_equal(blocks_in_use(), blocks);
    zassert_equal(free_call_count, 3);
}

ZTEST(event_link, test_a_chain_is_freed_whole)
{
    uint32_t blocks = blocks_in_use();
    event_t* first = EVENT_ALLOC(&test_event_with_free, 0);
    event_t* second = EVENT_ALLOC(&test_event_with_free, 0);
    event_t* third = EVENT_ALLOC(&test_event_with_free, 0);
    first->next_event = second;
    second->next_event = third;

    EVENT_UNREF(first);

    zassert_equal(blocks_in_use(), blocks);
    zassert_equal(free_call_count, 3);
}

// ---------------------------------------------------------------------------
// Suite: event_init
// ---------------------------------------------------------------------------

ZTEST_SUITE(event_init, NULL, NULL, NULL, NULL, NULL);

ZTEST(event_init, test_init_sets_fields)
{
    uint8_t backing[sizeof(event_t) + sizeof(struct test_payload)];
    event_t* event = (event_t*)backing;
    event->next_event = (event_t*)0xDEAD;

    event_init(event, &test_event_no_free, sizeof(struct test_payload));

    zassert_is_null(event->next_event);
    zassert_equal(event->type, &test_event_no_free);
    zassert_equal(event->data.len, sizeof(struct test_payload));
}
