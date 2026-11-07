/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Non-volatile storage backend for the stow
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 *
 */

#pragma once

#include <gantry/stow/types/stow_types.h>
#include <stddef.h>
#include <sys/types.h>
#include <zephyr/kernel.h>

/**
 * @addtogroup stow
 * @{
 */

//**********************************************************
//* Definitions
//**********************************************************

/**
 * @brief Define a storage backend that items name in the schema with `backend: <name>`
 *
 * @param _name Name of the backend, a C identifier
 * @param _load Implementation of @ref stow_storage_backend.load
 * @param _save Implementation of @ref stow_storage_backend.save
 * @param _remove Implementation of @ref stow_storage_backend.remove
 */
#define STOW_STORAGE_BACKEND_DEFINE(_name, _load, _save, _remove) \
    const struct stow_storage_backend stow_storage_backend_##_name = { .load = _load, .save = _save, .remove = _remove }

//**********************************************************
//* Typedefs, Enums, and Structs
//**********************************************************

/**
 * @brief Where a PERSISTENT or TOFU item keeps its stored value in place of Zephyr Settings
 *
 * @details The Stow still holds the value and validates it on load. A backend only keeps the item's encoded bytes.
 *
 * Its functions are called from thread context only, during @ref stow_init and on the flush work queue, and may block.
 * Buffers belong to the caller for the length of the call. A backend keys a stored value by `item->name`, because
 * item IDs are not stable across firmware versions.
 */
struct stow_storage_backend
{
    /**
     * @brief Copy an item's stored value into a buffer
     *
     * @param item The item to load
     * @param buf Buffer for the stored value
     * @param capacity Size of the buffer
     *
     * @return The stored length, at most capacity, 0 when nothing is stored, or a negative errno
     */
    ssize_t (*load)(const struct stow_item_const_metadata* item, uint8_t* buf, size_t capacity);
    /**
     * @brief Store an item's value, replacing any stored before
     *
     * @param item The item to store
     * @param bytes The encoded value
     * @param len Length of the encoded value
     *
     * @return SUCCESS when the value is stored, otherwise a negative errno
     */
    int (*save)(const struct stow_item_const_metadata* item, const uint8_t* bytes, size_t len);
    /**
     * @brief Remove an item's stored value
     *
     * @param item The item whose value is removed
     *
     * @return SUCCESS when nothing is stored for the item, otherwise a negative errno
     */
    int (*remove)(const struct stow_item_const_metadata* item);
};

//**********************************************************
//* Functions
//**********************************************************

/**
 * @brief Load data items from storage
 *
 * @details This should be called during stow initialization. An item whose stored value fails to load keeps its
 * default.
 *
 * @return SUCCESS when the stow has been loaded from storage, otherwise the first error
 */
int stow_storage_load(void);

/**
 * @brief Save an item to persistent storage
 *
 * @details The value is only saved if it has changed.
 *
 * @param item Data item to save
 *
 * @return SUCCESS when the item is saved
 * @return -ENOMEM when memory is not available
 * @return the error from the item's backend or settings_save_one on failure
 */
int stow_storage_save_item(const struct stow_item_const_metadata* item);

/**
 * @}
 */
