/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gantry/error.h>
#include <gantry/stow/stow.h>
#include <gantry/stow/stow_storage.h>
#include <generated_stow_items.h>
#include <string.h>
#include <zcbor_encode.h>
#include <zephyr/settings/settings.h>
#include <zephyr/ztest.h>

#include "generated_struct_Level.h"
#include "generated_struct_Setting.h"

#define BACKEND_LEVEL_SETTING "stow/TestBackendLevel"

struct ram_value
{
    uint8_t bytes[16];
    size_t len;
};

static struct ram_value g_ram_values[STOW_ID_COUNT];
static int g_ram_load_result;

static ssize_t ram_load(const struct stow_item_const_metadata* item, uint8_t* buf, size_t capacity)
{
    if (g_ram_load_result != SUCCESS)
    {
        return g_ram_load_result;
    }

    const struct ram_value* stored = &g_ram_values[item->id];
    if (stored->len > capacity)
    {
        return -ENOSPC;
    }
    memcpy(buf, stored->bytes, stored->len);
    return stored->len;
}

static int ram_save(const struct stow_item_const_metadata* item, const uint8_t* bytes, size_t len)
{
    struct ram_value* stored = &g_ram_values[item->id];
    if (len > sizeof(stored->bytes))
    {
        return -ENOSPC;
    }
    memcpy(stored->bytes, bytes, len);
    stored->len = len;
    return SUCCESS;
}

static int ram_remove(const struct stow_item_const_metadata* item)
{
    g_ram_values[item->id].len = 0;
    return SUCCESS;
}

STOW_STORAGE_BACKEND_DEFINE(ram, ram_load, ram_save, ram_remove);

static void restart(void* fixture)
{
    ARG_UNUSED(fixture);
    memset(g_ram_values, 0, sizeof(g_ram_values));
    g_ram_load_result = SUCCESS;

    /* At boot the Stow loads before native_sim's flash is ready */
    stow_init();
}

ZTEST_SUITE(stow_storage, NULL, NULL, restart, NULL, NULL);

static void set_level(int level)
{
    data_value_t value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = level };
    zassert_ok(stow_set(STOW_ID_TEST_BACKEND_LEVEL, value));
}

static int get_level(void)
{
    data_value_t value = { 0 };
    zassert_ok(stow_get(STOW_ID_TEST_BACKEND_LEVEL, &value));
    int level = value.data.int_value;
    stow_release(STOW_ID_TEST_BACKEND_LEVEL, &value);
    return level;
}

static size_t encode_level(int level, uint8_t* bytes, size_t capacity)
{
    ZCBOR_STATE_E(encoder, 1, bytes, capacity, 1);
    data_value_t value = { .type = STOW_ITEM_TYPE_INT, .data.int_value = level };
    zassert_ok(g_stow_const_metadata[STOW_ID_TEST_BACKEND_LEVEL].interface->encode(encoder, value));
    return encoder->payload - bytes;
}

ZTEST(stow_storage, test_a_value_with_a_backend_reloads_from_it_and_not_from_settings)
{
    set_level(42);
    zassert_ok(stow_flush());
    zassert_true(g_ram_values[STOW_ID_TEST_BACKEND_LEVEL].len > 0);
    zassert_equal(settings_get_val_len(BACKEND_LEVEL_SETTING), 0);

    stow_init();

    zassert_equal(get_level(), 42);
}

ZTEST(stow_storage, test_a_default_value_removes_the_bytes_its_backend_stored)
{
    set_level(42);
    zassert_ok(stow_flush());
    set_level(0);
    zassert_ok(stow_flush());

    stow_init();

    zassert_equal(g_ram_values[STOW_ID_TEST_BACKEND_LEVEL].len, 0);
    zassert_equal(get_level(), 0);
}

ZTEST(stow_storage, test_backend_bytes_that_fail_validation_are_removed_and_not_loaded)
{
    struct ram_value* stored = &g_ram_values[STOW_ID_TEST_BACKEND_LEVEL];
    stored->len = encode_level(TEST_BACKEND_LEVEL_MAX + 1, stored->bytes, sizeof(stored->bytes));

    stow_init();

    zassert_equal(get_level(), 0);
    zassert_equal(stored->len, 0);
}

ZTEST(stow_storage, test_a_settings_value_for_an_item_with_a_backend_is_deleted)
{
    uint8_t bytes[8];
    size_t len = encode_level(42, bytes, sizeof(bytes));
    zassert_ok(settings_save_one(BACKEND_LEVEL_SETTING, bytes, len));

    stow_init();

    zassert_equal(get_level(), 0);
    zassert_equal(settings_get_val_len(BACKEND_LEVEL_SETTING), 0);
}

ZTEST(stow_storage, test_a_backend_load_error_leaves_the_default_and_is_reported)
{
    set_level(42);
    zassert_ok(stow_flush());
    g_ram_load_result = -EIO;

    stow_init();

    zassert_equal(get_level(), 0);
    zassert_equal(stow_storage_load(), -EIO);
}

ZTEST(stow_storage, test_a_backend_that_loads_more_than_its_buffer_leaves_the_default_and_is_reported)
{
    set_level(42);
    zassert_ok(stow_flush());
    g_ram_load_result = CONFIG_STOW_ITEM_STORAGE_SIZE_MAX + 1;

    stow_init();

    zassert_equal(get_level(), 0);
    zassert_equal(stow_storage_load(), -EOVERFLOW);
}

ZTEST(stow_storage, test_an_item_without_a_backend_is_kept_in_settings)
{
    Level_t level = { .value = 7 };
    Setting_t setting = { .level = &level, .flag = 0 };
    data_value_t value = { .type = STOW_ITEM_TYPE_STRUCT, .data.raw_value = &setting };
    zassert_ok(stow_set(STOW_ID_TEST_NESTED_SETTING, value));
    zassert_ok(stow_flush());

    zassert_true(settings_get_val_len("stow/TestNestedSetting") > 0);
    zassert_equal(g_ram_values[STOW_ID_TEST_NESTED_SETTING].len, 0);
}

ZTEST(stow_storage, test_a_persisted_nested_struct_loads_again)
{
    Level_t level = { .value = 42 };
    Setting_t setting = { .level = &level, .flag = 1 };
    data_value_t value = { .type = STOW_ITEM_TYPE_STRUCT, .data.raw_value = &setting };
    zassert_ok(stow_set(STOW_ID_TEST_NESTED_SETTING, value));
    zassert_ok(stow_flush());

    stow_init();

    data_value_t loaded = { 0 };
    zassert_ok(stow_get(STOW_ID_TEST_NESTED_SETTING, &loaded));
    const Setting_t* got = loaded.data.raw_value;
    zassert_equal(got->level->value, 42, "the stored value did not load");
    zassert_equal(got->flag, 1);
    stow_release(STOW_ID_TEST_NESTED_SETTING, &loaded);
}

static ssize_t read_nothing(void* cb_arg, void* data, size_t len)
{
    ARG_UNUSED(cb_arg);
    ARG_UNUSED(data);
    ARG_UNUSED(len);
    return 0;
}

ZTEST(stow_storage, test_a_stored_value_that_reads_short_fails_its_load)
{
    struct settings_handler_static* handler = settings_parse_and_lookup("stow", NULL);
    zassert_not_null(handler);

    const char* name = g_stow_const_metadata[STOW_ID_TEST_NESTED_SETTING].name;
    size_t stored_len = 1;
    zassert_equal(handler->h_set(name, stored_len, read_nothing, NULL), -EIO);
}
