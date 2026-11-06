/*
 * Copyright (c) 2026 Demizo
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Hand a resource to another owner: the PASS_OWNERSHIP marker, and the queue put whose queue takes ownership
 */

#pragma once

#include <zephyr/kernel.h>

/**
 * @brief Marks a point where the function's obligation for a resource ends without a tagged release
 *
 * @details Tells the resource checker that the value is not leaked on this path: another owner, such as the caller or
 * the struct it was stored in, is now responsible for releasing it, or the function implements the resource's class and
 * has released it itself. It releases the identifier whatever resource class it was acquired as.
 *
 * @releases * data
 */
#define PASS_OWNERSHIP(data)

/**
 * @brief Put a message that carries a resource on a queue that takes ownership of it, without waiting
 *
 * @details For a queue whose receiver releases what it takes. A queue of borrowed pointers uses `k_msgq_put`. The
 * message must carry @p held, the identifier the resource checker sees released. When the put fails, the caller still
 * owns @p held.
 *
 * @param msgq The queue
 * @param data The message, which the queue copies
 * @param held The resource the message carries
 *
 * @return 0 when the message is queued, otherwise the error of `k_msgq_put`
 * @releases * held on-success
 */
#define MSGQ_PUT_OWNED(msgq, data, held) ((void)sizeof((held) == NULL), k_msgq_put(msgq, data, K_NO_WAIT))
