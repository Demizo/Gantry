/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gantry/error.h>
#include <gantry/static_unit.h>
#include <zephyr/irq_offload.h>
#include <zephyr/ztest.h>

#include "memory.c"

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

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

static void free_all_blocks(void** blocks, int count)
{
    for (int i = 0; i < count; i++)
    {
        MEM_UNREF(blocks[i]);
    }
}

// ---------------------------------------------------------------------------
// Suite: mem_alloc
// ---------------------------------------------------------------------------

ZTEST_SUITE(mem_alloc, NULL, NULL, NULL, NULL, NULL);

ZTEST(mem_alloc, test_alloc_returns_a_block_from_the_smallest_fitting_pool)
{
    uint32_t used_before, total, used_after;
    mem_get_pool_usage(0, &used_before, &total);

    void* block = MEM_ALLOC(8);
    zassert_not_null(block);

    mem_get_pool_usage(0, &used_after, &total);
    zassert_equal(used_after, used_before + 1);

    MEM_UNREF(block);
}

ZTEST(mem_alloc, test_alloc_returns_null_when_exhausted)
{
    void* blocks[CONFIG_MEM_POOL1_BLOCK_COUNT + CONFIG_MEM_POOL2_BLOCK_COUNT + CONFIG_MEM_POOL3_BLOCK_COUNT] = { 0 };
    for (int i = 0; i < (int)ARRAY_SIZE(blocks); i++)
    {
        blocks[i] = MEM_ALLOC(8);
        zassert_not_null(blocks[i]);
    }

    zassert_is_null(MEM_ALLOC(8));
    free_all_blocks(blocks, ARRAY_SIZE(blocks));
}

ZTEST(mem_alloc, test_alloc_returns_null_above_the_largest_block)
{
    zassert_is_null(MEM_ALLOC(CONFIG_MEM_POOL3_BLOCK_SIZE + 1));
}

ZTEST(mem_alloc, test_alloc_returns_null_for_a_zero_size) { zassert_is_null(MEM_ALLOC(0)); }

// ---------------------------------------------------------------------------
// Suite: mem_ref_unref
// ---------------------------------------------------------------------------

ZTEST_SUITE(mem_ref_unref, NULL, NULL, NULL, NULL, NULL);

ZTEST(mem_ref_unref, test_block_is_kept_until_its_last_unref)
{
    uint32_t baseline = blocks_in_use();
    void* block = MEM_ALLOC(8);
    MEM_REF(block);

    MEM_UNREF(block);
    zassert_equal(blocks_in_use(), baseline + 1);

    MEM_UNREF(block);
    zassert_equal(blocks_in_use(), baseline);
}

ZTEST(mem_ref_unref, test_unref_null_is_a_no_op)
{
    uint32_t baseline = blocks_in_use();

    MEM_UNREF(NULL);

    zassert_equal(blocks_in_use(), baseline);
}

// ---------------------------------------------------------------------------
// Suite: mem_unref_with
// ---------------------------------------------------------------------------

static int on_free_call_count;
static uint32_t on_free_saw_value;
static void* on_free_saw_context;

static void record_on_free(void* block, void* context)
{
    on_free_call_count++;
    on_free_saw_value = *(uint32_t*)block;
    on_free_saw_context = context;
}

static void reset_on_free(void* fixture)
{
    ARG_UNUSED(fixture);
    on_free_call_count = 0;
    on_free_saw_value = 0;
    on_free_saw_context = NULL;
}

ZTEST_SUITE(mem_unref_with, NULL, NULL, reset_on_free, NULL, NULL);

ZTEST(mem_unref_with, test_on_free_runs_once_on_the_last_unref_with_contents_readable)
{
    uint32_t baseline = blocks_in_use();
    void* block = MEM_ALLOC(sizeof(uint32_t));
    *(uint32_t*)block = 0xC0FFEE;
    MEM_REF(block);

    mem_unref_with(block, record_on_free, &on_free_call_count);
    zassert_equal(on_free_call_count, 0);

    mem_unref_with(block, record_on_free, &on_free_call_count);
    zassert_equal(on_free_call_count, 1);
    zassert_equal(on_free_saw_value, 0xC0FFEE);
    zassert_equal_ptr(on_free_saw_context, &on_free_call_count);
    zassert_equal(blocks_in_use(), baseline);
}

ZTEST(mem_unref_with, test_null_on_free_frees_the_block)
{
    uint32_t baseline = blocks_in_use();
    void* block = MEM_ALLOC(8);

    mem_unref_with(block, NULL, NULL);

    zassert_equal(blocks_in_use(), baseline);
}

ZTEST(mem_unref_with, test_null_block_is_a_no_op)
{
    mem_unref_with(NULL, record_on_free, NULL);

    zassert_equal(on_free_call_count, 0);
}

// ---------------------------------------------------------------------------
// Suite: mem_pool_info
// ---------------------------------------------------------------------------

ZTEST_SUITE(mem_pool_info, NULL, NULL, NULL, NULL, NULL);

ZTEST(mem_pool_info, test_get_pool_count) { zassert_equal(mem_get_pool_count(), CONFIG_MEM_POOL_COUNT); }

ZTEST(mem_pool_info, test_get_pool_usage_initial)
{
    uint32_t used, total;
    int ret = mem_get_pool_usage(0, &used, &total);
    zassert_equal(ret, 0);
    zassert_equal(used, 0);
    zassert_equal(total, CONFIG_MEM_POOL1_BLOCK_COUNT);
}

ZTEST(mem_pool_info, test_get_pool_usage_after_alloc)
{
    uint32_t used, total;
    void* block = MEM_ALLOC(8);
    mem_get_pool_usage(0, &used, &total);
    zassert_equal(used, 1);

    MEM_UNREF(block);
    mem_get_pool_usage(0, &used, &total);
    zassert_equal(used, 0);
}

ZTEST(mem_pool_info, test_get_pool_usage_invalid_pool)
{
    uint32_t used, total;
    int ret = mem_get_pool_usage(CONFIG_MEM_POOL_COUNT, &used, &total);
    zassert_equal(ret, -EINVAL);
}

ZTEST(mem_pool_info, test_get_pool_usage_null_out)
{
    uint32_t used, total;
    zassert_equal(mem_get_pool_usage(0, NULL, &total), -EINVAL);
    zassert_equal(mem_get_pool_usage(0, &used, NULL), -EINVAL);
}

// ---------------------------------------------------------------------------
// Suite: mem_watermark
// ---------------------------------------------------------------------------

static volatile int watermark_call_count;
static volatile uint8_t watermark_last_pool;
static volatile uint8_t watermark_last_percent;
static volatile bool watermark_saw_isr;
static volatile bool watermark_saw_irq_locked;

static void watermark_cb(uint8_t pool_index, uint8_t percent)
{
    watermark_call_count++;
    watermark_last_pool = pool_index;
    watermark_last_percent = percent;

    watermark_saw_isr = k_is_in_isr();

    // Sample the ambient interrupt-lock state without changing it: irq_lock() returns the prior
    // state, and arch_irq_unlocked() decodes whether that prior state was unlocked.
    unsigned int key = irq_lock();
    watermark_saw_irq_locked = !arch_irq_unlocked(key);
    irq_unlock(key);
}

/**
 * @brief Let the system workqueue run the callbacks queued by any allocations made so far
 */
static void run_watermark_callbacks(void) { k_yield(); }

static void watermark_before(void* fixture)
{
    ARG_UNUSED(fixture);
    watermark_call_count = 0;
    watermark_last_pool = 0xFF;
    watermark_last_percent = 0xFF;
    watermark_saw_isr = true;
    watermark_saw_irq_locked = true;
}

ZTEST_SUITE(mem_watermark, NULL, NULL, watermark_before, NULL, NULL);

ZTEST(mem_watermark, test_watermark_fires_at_threshold)
{
    // Pool 0 has 4 blocks. Set watermark at 50% (2/4 blocks).
    mem_set_watermark(0, 50, watermark_cb);

    void* b1 = MEM_ALLOC(8);
    run_watermark_callbacks();
    zassert_equal(watermark_call_count, 0);

    void* b2 = MEM_ALLOC(8);  // 2/4 = 50%: watermark should fire
    run_watermark_callbacks();
    zassert_equal(watermark_call_count, 1);
    zassert_equal(watermark_last_pool, 0);
    zassert_equal(watermark_last_percent, 50);

    MEM_UNREF(b1);
    MEM_UNREF(b2);
}

ZTEST(mem_watermark, test_watermark_fires_only_once)
{
    mem_set_watermark(0, 25, watermark_cb);  // 25% of 4 = 1 block

    void* blocks[4] = { 0 };
    for (int i = 0; i < 4; i++)
    {
        blocks[i] = MEM_ALLOC(8);
    }

    run_watermark_callbacks();
    zassert_equal(watermark_call_count, 1);
    free_all_blocks(blocks, 4);
}

ZTEST(mem_watermark, test_watermark_invalid_args)
{
    zassert_equal(mem_set_watermark(CONFIG_MEM_POOL_COUNT, 50, watermark_cb), -EINVAL);
    zassert_equal(mem_set_watermark(0, 101, watermark_cb), -EINVAL);
    zassert_equal(mem_set_watermark(0, 50, NULL), -EINVAL);
}

ZTEST(mem_watermark, test_watermark_reset_on_re_register)
{
    // Trigger the watermark once
    mem_set_watermark(0, 25, watermark_cb);
    void* b1 = MEM_ALLOC(8);
    run_watermark_callbacks();
    zassert_equal(watermark_call_count, 1);
    MEM_UNREF(b1);

    // Re-register to reset triggered state
    mem_set_watermark(0, 25, watermark_cb);
    void* b2 = MEM_ALLOC(8);
    run_watermark_callbacks();
    zassert_equal(watermark_call_count, 2);
    MEM_UNREF(b2);
}

ZTEST(mem_watermark, test_watermark_callback_runs_in_thread_context)
{
    mem_set_watermark(0, 25, watermark_cb);

    void* block = MEM_ALLOC(8);
    run_watermark_callbacks();

    zassert_equal(watermark_call_count, 1);
    zassert_false(watermark_saw_isr, "Watermark callback ran in interrupt context");
    zassert_false(watermark_saw_irq_locked, "Watermark callback ran with interrupts locked");

    MEM_UNREF(block);
}

ZTEST(mem_watermark, test_watermark_callback_runs_in_thread_context_when_allocated_under_irq_lock)
{
    mem_set_watermark(0, 25, watermark_cb);

    unsigned int key = irq_lock();
    void* block = MEM_ALLOC(8);
    irq_unlock(key);
    run_watermark_callbacks();

    zassert_equal(watermark_call_count, 1);
    zassert_false(watermark_saw_isr, "Watermark callback ran in interrupt context");
    zassert_false(watermark_saw_irq_locked, "Watermark callback ran with interrupts locked");

    MEM_UNREF(block);
}

static void offload_alloc(const void* arg)
{
    void** block = (void**)arg;
    *block = MEM_ALLOC(8);
}

ZTEST(mem_watermark, test_watermark_triggered_from_isr_runs_in_thread_context)
{
    mem_set_watermark(0, 25, watermark_cb);

    void* block = NULL;
    irq_offload(offload_alloc, &block);
    zassert_not_null(block);
    zassert_equal(watermark_call_count, 0, "Callback must not run inside the ISR");

    run_watermark_callbacks();

    zassert_equal(watermark_call_count, 1);
    zassert_false(watermark_saw_isr, "Watermark callback ran in interrupt context");
    zassert_false(watermark_saw_irq_locked, "Watermark callback ran with interrupts locked");

    MEM_UNREF(block);
}

ZTEST(mem_watermark, test_watermark_does_not_re_fire)
{
    // Trigger the watermark once
    mem_set_watermark(0, 25, watermark_cb);
    void* b1 = MEM_ALLOC(8);
    run_watermark_callbacks();
    zassert_equal(watermark_call_count, 1);

    // Go below watermark
    MEM_UNREF(b1);

    // Attempt to trigger watermark again
    b1 = MEM_ALLOC(8);
    run_watermark_callbacks();
    zassert_equal(watermark_call_count, 1);
    MEM_UNREF(b1);
}

// ---------------------------------------------------------------------------
// Suite: mem_internal (validate_and_get_header)
// ---------------------------------------------------------------------------

ZTEST_SUITE(mem_internal, NULL, NULL, NULL, NULL, NULL);

ZTEST(mem_internal, test_validate_valid_block)
{
    void* block = MEM_ALLOC(8);
    zassert_not_null(validate_and_get_header(block));
    MEM_UNREF(block);
}

ZTEST(mem_internal, test_validate_null_block) { zassert_is_null(validate_and_get_header(NULL)); }

ZTEST(mem_internal, test_a_freed_block_fails_validation)
{
    void* block = MEM_ALLOC(8);
    mem_block_header_t* header = validate_and_get_header(block);
    MEM_UNREF(block);

    zassert_is_null(validate_and_get_header(block));
    // The slab's free list overwrites only the first pointer-sized bytes of a freed block
    BUILD_ASSERT(sizeof(header->magic) > sizeof(void*), "No magic byte is left to check");
    for (size_t i = sizeof(void*); i < sizeof(header->magic); i++)
    {
        zassert_equal(header->magic[i], 0, "magic byte %zu was not cleared", i);
    }
}

ZTEST(mem_internal, test_validate_corrupted_magic)
{
    void* block = MEM_ALLOC(8);

    // Retrieve the header pointer, then corrupt its first magic byte
    mem_block_header_t* header = validate_and_get_header(block);
    zassert_not_null(header);
    uint8_t saved = header->magic[0];
    header->magic[0] = 0x00;

    zassert_is_null(validate_and_get_header(block));

    // Restore magic so the block can be freed cleanly
    header->magic[0] = saved;
    MEM_UNREF(block);
}
