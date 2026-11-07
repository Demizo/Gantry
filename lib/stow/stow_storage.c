/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @author Demizo (demizodemazo@gmail.com)
 * @brief Non-volatile storage backend for the stow
 *
 *
 */

#include <gantry/error.h>
#include <gantry/memory.h>
#include <gantry/stow/stow_storage.h>
#include <gantry/stow/types/stow_types.h>
#include <generated_stow_items.h>
#include <stdio.h>
#include <string.h>
#include <sys/errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include "stow_time_budget.h"

/**
 * @brief Logger for module
 */
LOG_MODULE_REGISTER(stow_storage, CONFIG_STOW_STORAGE_LOG_LEVEL);

//**********************************************************
//* Local Definitions
//**********************************************************

/**
 * @brief Subtree prefix for stow items
 */
#define STOW_SETTINGS_SUBTREE "stow"

//**********************************************************
//* Static Function Declarations
//**********************************************************

static enum stow_item_id get_id_from_name(const char* name);
static char* alloc_settings_key(const char* name);
static int delete_setting(const char* name);
static int save_encoded(const struct stow_item_const_metadata* item, const uint8_t* bytes, size_t len);
static int remove_stored_value(const struct stow_item_const_metadata* item);
static int restore_encoded(const struct stow_item_const_metadata* item, const uint8_t* bytes, size_t len);
static int stow_set_handler(const char* name, size_t len, settings_read_cb read_cb, void* cb_arg);
static int load_settings(void);
static int load_from_backend(const struct stow_item_const_metadata* item);

//**********************************************************
//* Static Variable Definitions
//**********************************************************

/**
 * @brief Handler for the stow settings subtree
 */
SETTINGS_STATIC_HANDLER_DEFINE(stow_settings_handler, STOW_SETTINGS_SUBTREE, NULL, stow_set_handler, NULL, NULL);

//**********************************************************
//* Static Function Definitions
//**********************************************************

/**
 * @brief Get the item id from an item name
 *
 * @param name Name of the data item
 *
 * @return item ID when the name matches a stow item
 * @return STOW_ITEM_TYPE_COUNT when the name does not match an item
 */
static enum stow_item_id get_id_from_name(const char* name)
{
    enum stow_item_id item_id = STOW_ID_COUNT;

    for (int i = 0; i < STOW_ID_COUNT; i++)
    {
        const struct stow_item_const_metadata* item = &g_stow_const_metadata[i];

        // SAFETY: Item names are guaranteed to be terminated
        if (strcmp(item->name, name) == 0)
        {
            item_id = (enum stow_item_id)i;
            break;
        }
    }

    return item_id;
}

/**
 * @brief Allocate the Settings key that stores an item's value
 *
 * @param name Name of the item
 *
 * @return The terminated key, or NULL when no memory is available
 * @acquires memory return on-non-null
 */
static char* alloc_settings_key(const char* name)
{
    // The length of the setting with the stow prefix (+ 1 for '/', + 1 for null terminator)
    // SAFETY: Subtree and name strings are guaranteed to be terminated.
    uint16_t key_len = strlen(STOW_SETTINGS_SUBTREE) + 1 + strlen(name) + 1;
    char* key = MEM_ALLOC(key_len);
    if (key == NULL)
    {
        LOG_ERR("Failed to allocate the settings key of %s", name);
        return NULL;
    }

    int len = snprintf(key, key_len, "%s/%s", STOW_SETTINGS_SUBTREE, name);
    ASSERT(len == (key_len - 1), "Failed to construct settings key");

    return key;
}

/**
 * @brief Delete a value from the Settings subtree
 *
 * @param name The name the value is stored under
 *
 * @return SUCCESS when the value is deleted, otherwise the error code
 */
static int delete_setting(const char* name)
{
    char* key = alloc_settings_key(name);
    if (key == NULL)
    {
        return -ENOMEM;
    }

    int ret = settings_delete(key);
    MEM_UNREF(key);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to delete %s", name);
    }
    return ret;
}

/**
 * @brief Save an item's encoded value
 *
 * @param item The item the value belongs to
 * @param bytes The encoded value
 * @param len Length of the encoded value
 *
 * @return SUCCESS when the value is stored, otherwise the error code
 */
static int save_encoded(const struct stow_item_const_metadata* item, const uint8_t* bytes, size_t len)
{
    if (item->backend != NULL)
    {
        return item->backend->save(item, bytes, len);
    }

    char* key = alloc_settings_key(item->name);
    if (key == NULL)
    {
        return -ENOMEM;
    }

    int ret = settings_save_one(key, bytes, len);
    MEM_UNREF(key);
    return ret;
}

/**
 * @brief Remove an item's stored value
 *
 * @param item The item whose value is removed
 *
 * @return SUCCESS when the value is deleted, otherwise the error code
 */
static int remove_stored_value(const struct stow_item_const_metadata* item)
{
    if (item->backend == NULL)
    {
        return delete_setting(item->name);
    }

    int ret = item->backend->remove(item);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to delete %s from its backend (%d)", item->name, ret);
    }
    return ret;
}

/**
 * @brief Restore an item from its stored, encoded value
 *
 * @details A stored value that fails to decode or validate, or that equals the default, is deleted, and the item keeps
 * its default.
 *
 * @param item The item to restore
 * @param bytes The stored value
 * @param len Length of the stored value
 *
 * @return SUCCESS when the item holds the stored value or its default, otherwise the error code
 */
static int restore_encoded(const struct stow_item_const_metadata* item, const uint8_t* bytes, size_t len)
{
    /* A struct value takes a backup per level of nesting */
    ZCBOR_STATE_D(decoder, STOW_DEPTH_MAX, bytes, len, 1, 0);
    data_value_t decoded_value = { 0 };
    int ret = item->interface->decode(decoder, &decoded_value);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to decode %s", item->name);
        (void)remove_stored_value(item);
        return ret;
    }

    if (!item->interface->validate(&item->constraints, decoded_value))
    {
        LOG_ERR("Stored value for %s was not valid", item->name);
        item->interface->release(&decoded_value);
        (void)remove_stored_value(item);
        return -EINVAL;
    }

    if (item->custom_validate != NULL)
    {
        bool accepted = false;
        CALL_WITHIN_TIME_BUDGET("custom_validate", accepted = item->custom_validate(item, decoded_value));
        if (!accepted)
        {
            LOG_ERR("Stored value for %s failed custom validation", item->name);
            item->interface->release(&decoded_value);
            (void)remove_stored_value(item);
            return -EINVAL;
        }
    }

    data_value_t default_value = { .type = item->type, .data = item->default_value };
    if (item->interface->is_equal(decoded_value, default_value))
    {
        item->interface->release(&decoded_value);
        LOG_DBG("The stored value of %s matches the default value, deleting", item->name);
        (void)remove_stored_value(item);
        return ret;
    }

    ret = item->interface->set(item->value_ptr, decoded_value);
    item->interface->release(&decoded_value);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to load %s (%d)", item->name, ret);
        return ret;
    }

    LOG_DBG("Loaded %s from storage", item->name);

    return ret;
}

/**
 * @brief Restore an item from the value Settings holds for it
 *
 * @param name Name of the data item
 * @param len Stored length of the data item's value
 * @param read_cb Callback to read the stored value
 * @param cb_arg Arguments to pass to the read_cb
 *
 * @return SUCCESS when the item was loaded, otherwise the error code
 */
static int stow_set_handler(const char* name, size_t len, settings_read_cb read_cb, void* cb_arg)
{
    enum stow_item_id item_id = get_id_from_name(name);
    if (item_id == STOW_ID_COUNT)
    {
        LOG_WRN("%s is not a valid stow item, removing", name);
        (void)delete_setting(name);
        return -EINVAL;
    }

    const struct stow_item_const_metadata* item = &g_stow_const_metadata[item_id];
    if (item->backend != NULL)
    {
        LOG_WRN("%s is kept in its backend, removing it from settings", name);
        (void)delete_setting(name);
        return -EINVAL;
    }

    void* read_block = MEM_ALLOC(len);
    if (read_block == NULL)
    {
        LOG_ERR("Failed to allocate block of size %d to load %s", len, name);
        return -ENOMEM;
    }

    size_t read_len = read_cb(cb_arg, read_block, len);
    if (read_len != len)
    {
        LOG_ERR("Failed to read %s", name);
        MEM_UNREF(read_block);
        (void)remove_stored_value(item);
        return -EIO;
    }

    int ret = restore_encoded(item, read_block, len);
    MEM_UNREF(read_block);
    return ret;
}

/**
 * @brief Restore the items whose values Zephyr Settings holds
 *
 * @return SUCCESS when the Settings subtree loaded, otherwise the error code
 */
static int load_settings(void)
{
    int ret = settings_subsys_init();
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to initialize settings subsystem (%d)", ret);
        return ret;
    }

    ret = settings_load_subtree(STOW_SETTINGS_SUBTREE);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to load stow subtree (%d)", ret);
    }

    return ret;
}

/**
 * @brief Restore an item from the value its backend holds
 *
 * @param item The item to restore, which has a backend
 *
 * @return SUCCESS when the backend loaded, otherwise the error code
 */
static int load_from_backend(const struct stow_item_const_metadata* item)
{
    void* stored_block = MEM_ALLOC(CONFIG_STOW_ITEM_STORAGE_SIZE_MAX);
    if (stored_block == NULL)
    {
        LOG_ERR("Failed to allocate a block to load %s", item->name);
        return -ENOMEM;
    }

    ssize_t stored_len = item->backend->load(item, stored_block, CONFIG_STOW_ITEM_STORAGE_SIZE_MAX);
    if (stored_len < 0)
    {
        LOG_ERR("Failed to load %s from its backend (%d)", item->name, (int)stored_len);
        MEM_UNREF(stored_block);
        return (int)stored_len;
    }

    if (stored_len > CONFIG_STOW_ITEM_STORAGE_SIZE_MAX)
    {
        LOG_ERR(
            "The backend of %s loaded %d bytes into %d", item->name, (int)stored_len,
            CONFIG_STOW_ITEM_STORAGE_SIZE_MAX);
        MEM_UNREF(stored_block);
        return -EOVERFLOW;
    }

    if (stored_len > 0)
    {
        (void)restore_encoded(item, stored_block, stored_len);
    }
    MEM_UNREF(stored_block);
    return SUCCESS;
}

//**********************************************************
//* Public Function Definitions
//**********************************************************

int stow_storage_load(void)
{
    int first_error = load_settings();

    for (int i = 0; i < STOW_ID_COUNT; i++)
    {
        const struct stow_item_const_metadata* item = &g_stow_const_metadata[i];
        if (item->backend == NULL)
        {
            continue;
        }

        int ret = load_from_backend(item);
        if (first_error == SUCCESS)
        {
            first_error = ret;
        }
    }

    return first_error;
}

int stow_storage_save_item(const struct stow_item_const_metadata* item)
{
    void* encoded_value_block = MEM_ALLOC(CONFIG_STOW_ITEM_STORAGE_SIZE_MAX);
    if (encoded_value_block == NULL)
    {
        LOG_ERR("Failed to allocate encoded value block when saving %s", item->name);
        return -ENOMEM;
    }

    ZCBOR_STATE_E(encoder, 1, encoded_value_block, CONFIG_STOW_ITEM_STORAGE_SIZE_MAX, 1);

    data_value_t current_value = { 0 };
    uint32_t key = irq_lock();
    int ret = item->interface->get(item->value_ptr, &current_value);
    irq_unlock(key);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to get current value when saving %s (%d)", item->name, ret);
        MEM_UNREF(encoded_value_block);
        return ret;
    }

    ret = item->interface->encode(encoder, current_value);
    item->interface->release(&current_value);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to encode value when saving %s (%d)", item->name, ret);
        MEM_UNREF(encoded_value_block);
        return ret;
    }

    ret = save_encoded(item, encoded_value_block, (encoder->payload - (uint8_t*)encoded_value_block));
    MEM_UNREF(encoded_value_block);
    if (ret != SUCCESS)
    {
        LOG_ERR("Failed to save %s (%d)", item->name, ret);
    }
    return ret;
}
