/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief The controller: watches the sensor's battery, and puts the sensor in ECO mode when it drops low
 *
 * @author Demizo (demizodemazo@gmail.com)
 */

#include <gantry/error.h>
#include <gantry/event.h>
#include <gantry/module.h>
#include <gantry/ownership.h>
#include <generated_sensor_stow_client.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "peer.h"

LOG_MODULE_REGISTER(controller_app, LOG_LEVEL_INF);

//**********************************************************
//* Local Definitions
//**********************************************************

#define LOW_BATTERY 20
#define QUEUE_DEPTH 4U
#define STACK_SIZE 2048U
#define PRIORITY 9

//**********************************************************
//* Static Function Declarations
//**********************************************************

static void on_connected(struct stow_client_peer* peer, int err);
static void on_disconnected(struct stow_client_peer* peer);
static void on_update(event_t* event);
static struct stow_client_peer* ref_sensor(void);
static void check_battery(struct stow_client_peer* sensor, int level);
static void watch_battery(struct stow_client_peer* sensor);
static void controller_app_init(void);
static void controller_app_thread(void* arg1, void* arg2, void* arg3);

//**********************************************************
//* Static Variable Definitions
//**********************************************************

/**
 * @brief Updates for the controller thread, each owned by the queue, or NULL to wake the thread
 */
K_MSGQ_DEFINE(controller_queue, sizeof(event_t*), QUEUE_DEPTH, sizeof(void*));

/**
 * @brief The sensor's last battery level, used only by the controller thread
 */
static int last_battery = LOW_BATTERY;

K_MUTEX_DEFINE(sensor_lock);

/**
 * @brief A reference to the connected sensor, taken in the connected hook; guarded by sensor_lock
 */
static struct stow_client_peer* held_sensor;

/**
 * @brief Set by the connected hook, and cleared by the thread when it starts watching @ref held_sensor
 */
static atomic_t sensor_changed;

STOW_CLIENT_DEFINE(peer_client, &sensor_stow_client_schema, 0);

STOW_CLIENT_CB_DEFINE(controller_hooks) = {
    .client = &peer_client,
    .connected = on_connected,
    .disconnected = on_disconnected,
    .update = on_update,
};

GANTRY_MODULE_DEFINE(controller_app, controller_app_init, controller_app_thread, STACK_SIZE, PRIORITY);

//**********************************************************
//* Static Function Definitions
//**********************************************************

static void on_connected(struct stow_client_peer* peer, int err)
{
    if (err != SUCCESS)
    {
        return;
    }
    k_mutex_lock(&sensor_lock, K_FOREVER);
    stow_client_peer_unref(held_sensor);
    stow_client_peer_ref(peer);
    held_sensor = peer;
    PASS_OWNERSHIP(peer);
    k_mutex_unlock(&sensor_lock);

    atomic_set(&sensor_changed, 1);
    /* A full queue already wakes the thread, which then sees the flag */
    const event_t* wake = NULL;
    (void)k_msgq_put(&controller_queue, &wake, K_NO_WAIT);
}

static void on_disconnected(struct stow_client_peer* peer)
{
    k_mutex_lock(&sensor_lock, K_FOREVER);
    if (held_sensor == peer)
    {
        stow_client_peer_unref(held_sensor);
        held_sensor = NULL;
    }
    k_mutex_unlock(&sensor_lock);
}

static void on_update(event_t* event)
{
    EVENT_REF(event);
    if (MSGQ_PUT_OWNED(&controller_queue, &event, event) != 0)
    {
        EVENT_UNREF(event);
    }
}

/**
 * @brief Take a reference to the connected sensor
 *
 * @return The sensor, or NULL when none is connected
 * @acquires stow_client_peer return on-non-null
 */
static struct stow_client_peer* ref_sensor(void)
{
    k_mutex_lock(&sensor_lock, K_FOREVER);
    struct stow_client_peer* sensor = held_sensor;
    if (sensor != NULL)
    {
        stow_client_peer_ref(sensor);
    }
    k_mutex_unlock(&sensor_lock);
    return sensor;
}

static void check_battery(struct stow_client_peer* sensor, int level)
{
    bool dropped_low = (level < LOW_BATTERY) && (last_battery >= LOW_BATTERY);
    last_battery = level;
    if (!dropped_low)
    {
        return;
    }
    const data_value_t eco = { .type = STOW_ITEM_TYPE_ENUM, .data.int_value = sensor_Mode_ECO };
    int ret = stow_client_set_one(sensor, SENSOR_ID_MODE, eco);
    if (ret != SUCCESS)
    {
        LOG_WRN("Could not put the sensor in ECO mode: %d", ret);
    }
}

static void watch_battery(struct stow_client_peer* sensor)
{
    last_battery = LOW_BATTERY;
    int ret = stow_client_subscribe_one(sensor, SENSOR_ID_BATTERY);
    if (ret != SUCCESS)
    {
        LOG_WRN("Could not subscribe to the sensor's battery: %d", ret);
        return;
    }
    struct stow_client_value level;
    ret = stow_client_get_one(sensor, SENSOR_ID_BATTERY, &level);
    if (ret != SUCCESS)
    {
        LOG_WRN("Could not read the sensor's battery: %d", ret);
        return;
    }
    LOG_INF("Watching the sensor's battery, at %d%%", level.value.data.int_value);
    check_battery(sensor, level.value.data.int_value);
    stow_client_release(&peer_client, &level);
}

static void controller_app_init(void) {}

static void controller_app_thread(void* arg1, void* arg2, void* arg3)
{
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);

    while (true)
    {
        event_t* event = NULL;
        k_msgq_get(&controller_queue, &event, K_FOREVER);
        if (event != NULL)
        {
            const struct stow_client_update_payload* update = (const void*)event->data.buf;
            if (update->value.id == SENSOR_ID_BATTERY)
            {
                check_battery(update->peer, update->value.value.data.int_value);
            }
            EVENT_UNREF(event);
        }

        if (atomic_clear(&sensor_changed) != 0)
        {
            struct stow_client_peer* sensor = ref_sensor();
            if (sensor != NULL)
            {
                watch_battery(sensor);
                stow_client_peer_unref(sensor);
            }
        }
    }
}
