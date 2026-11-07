/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Timing of the application code the Stow calls, against CONFIG_STOW_CALLBACK_TIME_BUDGET_US
 *
 * @author Demizo (demizodemazo@gmail.com)
 *
 */

#pragma once

#include <gantry/error.h>
#include <zephyr/kernel.h>

/** @cond INTERNAL_HIDDEN */
#ifdef CONFIG_STOW_CALLBACK_TIME_ASSERT
#define CALL_WITHIN_TIME_BUDGET(_what, _call)                                                                 \
    do                                                                                                        \
    {                                                                                                         \
        uint32_t _start_cycles = k_cycle_get_32();                                                            \
        _call;                                                                                                \
        uint32_t _elapsed_us = k_cyc_to_us_ceil32(k_cycle_get_32() - _start_cycles);                          \
        ASSERT(                                                                                               \
            _elapsed_us <= CONFIG_STOW_CALLBACK_TIME_BUDGET_US, "%s ran for %u us, budget is %u us", (_what), \
            _elapsed_us, (unsigned int)CONFIG_STOW_CALLBACK_TIME_BUDGET_US);                                  \
    } while (0)
#else
#define CALL_WITHIN_TIME_BUDGET(_what, _call) \
    do                                        \
    {                                         \
        _call;                                \
    } while (0)
#endif
/** @endcond */
