/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief The sensor: drains its battery, and reads the controller's name when the controller connects
 *
 * @author Demizo (demizodemazo@gmail.com)
 */

#include <gantry/error.h>
#include <gantry/module.h>
#include <gantry/ownership.h>
#include <gantry/stow/stow.h>
#include <generated_controller_stow_client.h>
#include <generated_stow_items.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "peer.h"

LOG_MODULE_REGISTER(sensor_app, LOG_LEVEL_INF);

//**********************************************************
//* Local Definitions
//**********************************************************

#define DRAIN_PERIOD K_SECONDS(1)
#define STACK_SIZE 2048U
#define PRIORITY 9

//**********************************************************
//* Static Function Declarations
//**********************************************************

static void on_connected(struct stow_client_peer* peer, int err);
static void on_disconnected(struct stow_client_peer* peer);
static struct stow_client_peer* ref_controller(void);
static void read_name(struct stow_client_peer* controller);
static void drain_battery(void);
static void sensor_app_init(void);
static void sensor_app_thread(void* arg1, void* arg2, void* arg3);

//**********************************************************
//* Static Variable Definitions
//**********************************************************

K_SEM_DEFINE(sensor_wake, 0, 1);
K_MUTEX_DEFINE(controller_lock);

/**
 * @brief A reference to the connected controller, taken in the connected hook; guarded by controller_lock
 */
static struct stow_client_peer* held_controller;

/**
 * @brief Set by the connected hook, and cleared by the thread when it reads @ref held_controller
 */
static atomic_t controller_changed;

STOW_CLIENT_DEFINE(peer_client, &controller_stow_client_schema, 0);

STOW_CLIENT_CB_DEFINE(sensor_hooks) = {
    .client = &peer_client,
    .connected = on_connected,
    .disconnected = on_disconnected,
};

GANTRY_MODULE_DEFINE(sensor_app, sensor_app_init, sensor_app_thread, STACK_SIZE, PRIORITY);

//**********************************************************
//* Static Function Definitions
//**********************************************************

static void on_connected(struct stow_client_peer* peer, int err)
{
    if (err != SUCCESS)
    {
        return;
    }
    k_mutex_lock(&controller_lock, K_FOREVER);
    stow_client_peer_unref(held_controller);
    stow_client_peer_ref(peer);
    held_controller = peer;
    PASS_OWNERSHIP(peer);
    k_mutex_unlock(&controller_lock);

    atomic_set(&controller_changed, 1);
    k_sem_give(&sensor_wake);
}

static void on_disconnected(struct stow_client_peer* peer)
{
    k_mutex_lock(&controller_lock, K_FOREVER);
    if (held_controller == peer)
    {
        stow_client_peer_unref(held_controller);
        held_controller = NULL;
    }
    k_mutex_unlock(&controller_lock);
}

/**
 * @brief Take a reference to the connected controller
 *
 * @return The controller, or NULL when none is connected
 * @acquires stow_client_peer return on-non-null
 */
static struct stow_client_peer* ref_controller(void)
{
    k_mutex_lock(&controller_lock, K_FOREVER);
    struct stow_client_peer* controller = held_controller;
    if (controller != NULL)
    {
        stow_client_peer_ref(controller);
    }
    k_mutex_unlock(&controller_lock);
    return controller;
}

static void read_name(struct stow_client_peer* controller)
{
    struct stow_client_value name;
    int ret = stow_client_get_one(controller, CONTROLLER_ID_NAME, &name);
    if (ret != SUCCESS)
    {
        LOG_WRN("Could not read the controller's name: %d", ret);
        return;
    }
    LOG_INF("Paired with controller %s", name.value.data.string_value);
    stow_client_release(&peer_client, &name);
}

static void drain_battery(void)
{
    data_value_t level;
    if (stow_get(STOW_ID_BATTERY, &level) != SUCCESS)
    {
        return;
    }
    level.data.int_value = (level.data.int_value > 0) ? level.data.int_value - 1 : 100;
    (void)stow_set(STOW_ID_BATTERY, level);
    stow_release(STOW_ID_BATTERY, &level);
}

static void sensor_app_init(void) {}

static void sensor_app_thread(void* arg1, void* arg2, void* arg3)
{
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);

    while (true)
    {
        if (k_sem_take(&sensor_wake, DRAIN_PERIOD) != 0)
        {
            drain_battery();
        }

        if (atomic_clear(&controller_changed) != 0)
        {
            struct stow_client_peer* controller = ref_controller();
            if (controller != NULL)
            {
                read_name(controller);
                stow_client_peer_unref(controller);
            }
        }
    }
}
