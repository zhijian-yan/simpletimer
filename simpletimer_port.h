// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

/**
 * @file
 * @brief Critical sections and queue ordering for SimpleTimer.
 *
 * The defaults suffice when all calls run serially. If queue producers and
 * consumers can overlap, the platform must guarantee atomic index accesses
 * and order the slot and index accesses at both compiler and hardware levels.
 * Volatile indices alone do not provide portable thread synchronization.
 * Serialize access externally if the platform cannot provide these guarantees.
 *
 * Define STIM_PORT_HEADER to use an application-provided header instead.
 */

#ifndef SIMPLETIMER_PORT_H
#define SIMPLETIMER_PORT_H

#ifdef __cplusplus
extern "C" {
#endif

/** State saved by stim_lock() and restored by stim_unlock(). */
typedef int stim_lock_state_t;

/**
 * @brief Enter the critical section.
 *
 * Use the same lock for timebase updates, queue writes, poll snapshots and
 * event count accesses. Dequeue operations, list updates and callbacks run
 * outside the critical section.
 *
 * @note Share the lock across translation units. If an ISR uses the lock,
 *       use an ISR-safe implementation. Mask local interrupts that can take
 *       the same spinlock before acquiring it. On multicore systems, local
 *       interrupt masking alone cannot exclude other cores.
 *
 * @return Previous state to pass to stim_unlock().
 */
static inline stim_lock_state_t stim_lock(void) {
    return 0;
}

/**
 * @brief Restore the previous state, even if interrupts were already masked.
 *
 * @param state Value returned by the matching stim_lock() call.
 */
static inline void stim_unlock(stim_lock_state_t state) {
    (void)state;
}

/**
 * @brief Order a successful index check before accessing the slot.
 *
 * The producer checks for space before reusing a slot. The consumer checks
 * for a published message before reading it.
 */
#define STIM_ACQUIRE() ((void)0)

/**
 * @brief Order the slot access before advancing the local index.
 *
 * The producer publishes the message via write_index. The consumer releases
 * the slot for reuse via read_index after copying the message.
 */
#define STIM_RELEASE() ((void)0)

#ifdef __cplusplus
}
#endif

#endif
