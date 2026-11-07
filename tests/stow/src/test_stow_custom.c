/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gantry/error.h>

#include "test_common.h"

static int g_validate_calls;
static bool g_validator_rejects;
static const struct stow_item_const_metadata* g_last_validated_item;

/*
 * Custom validator: rejects odd values, or unconditionally rejects when g_validator_rejects is set.
 */
bool test_custom_validator(const struct stow_item_const_metadata* item, data_value_t value)
{
    g_validate_calls++;
    g_last_validated_item = item;
    if (g_validator_rejects)
    {
        return false;
    }
    return (value.data.int_value % 2) == 0;
}

static void reset_custom(void* fixture)
{
    (void)fixture;
    g_validate_calls = 0;
    g_validator_rejects = false;
    g_last_validated_item = NULL;
    stow_init();
}

ZTEST_SUITE(stow_custom, NULL, NULL, reset_custom, NULL, NULL);

ZTEST(stow_custom, test_custom_validate_accepts_valid)
{
    /* 10 is in range and even -> passes both regular and custom validation. */
    data_value_t value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 10 };
    int ret = stow_set(STOW_ID_TEST_CUSTOM_VALIDATED, value);
    zassert_equal(ret, SUCCESS);
    zassert_equal(g_validate_calls, 1);
    zassert_equal(g_last_validated_item->id, STOW_ID_TEST_CUSTOM_VALIDATED);

    data_value_t got;
    ret = stow_get(STOW_ID_TEST_CUSTOM_VALIDATED, &got);
    zassert_equal(ret, SUCCESS);
    zassert_equal(got.data.int_value, 10);
    stow_release(STOW_ID_TEST_CUSTOM_VALIDATED, &got);
}

ZTEST(stow_custom, test_custom_validate_rejects)
{
    /* 9 is in range but odd -> regular validation passes, custom rejects. */
    data_value_t value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 9 };
    int ret = stow_set(STOW_ID_TEST_CUSTOM_VALIDATED, value);
    zassert_equal(ret, -EINVAL);
    zassert_equal(g_validate_calls, 1);

    /* Value should be unchanged from default (0). */
    data_value_t got;
    ret = stow_get(STOW_ID_TEST_CUSTOM_VALIDATED, &got);
    zassert_equal(ret, SUCCESS);
    zassert_equal(got.data.int_value, 0);
    stow_release(STOW_ID_TEST_CUSTOM_VALIDATED, &got);
}

ZTEST(stow_custom, test_custom_validate_skipped_when_regular_validation_fails)
{
    /* 999 fails the regular range check -> custom validator must not run. */
    data_value_t value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 999 };
    int ret = stow_set(STOW_ID_TEST_CUSTOM_VALIDATED, value);
    zassert_equal(ret, -EINVAL);
    zassert_equal(g_validate_calls, 0);
}

ZTEST(stow_custom, test_custom_validate_forced_reject)
{
    /* Force the custom validator to reject a value that would otherwise pass. */
    g_validator_rejects = true;
    data_value_t value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = 2 };
    int ret = stow_set(STOW_ID_TEST_CUSTOM_VALIDATED, value);
    zassert_equal(ret, -EINVAL);
    zassert_equal(g_validate_calls, 1);
}
