// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

/**
 * @file
 * @brief Critical sections and queue ordering for SimpleTimer.
 *
 * The defaults suffice when all operations on a group and its timers run
 * serially. Define STIM_PORT_HEADER to use an application-provided header.
 *
 * If queue producers and consumers can overlap, the platform must guarantee
 * atomic index accesses and order the slot and index accesses at both compiler
 * and hardware levels. Volatile indices alone do not provide portable thread
 * synchronization. Serialize access externally if the platform cannot provide
 * these guarantees.
 */

#ifndef SIMPLETIMER_PORT_H
#define SIMPLETIMER_PORT_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief State saved on entry to a critical section.
 *
 * Select a type that can hold the platform's saved state without loss.
 * The library passes it unchanged from stim_lock() to stim_unlock().
 */
typedef int stim_lock_state_t;

/**
 * @brief Enter the critical section.
 *
 * Protect timebase and event count accesses and serialize producers of each
 * queue. Use the same lock for timebase updates, command enqueue operations
 * and the poll snapshot. Consumers dequeue messages outside the lock.
 * The lock does not protect the timer list or cover callback execution.
 *
 * stim_timebase_inc(), stim_start_timer(), stim_stop_timer(), the event
 * count accessors and stim_poll() use this hook. stim_take_event_count()
 * reads and clears the count in one critical section. stim_poll() captures
 * the timebase and command queue write index together, then takes separate
 * critical sections for each count update and each deferred enqueue attempt.
 * With a NULL callback, stim_poll() updates the count once per due timer.
 * Otherwise it updates the count per expiration.
 *
 * @return Opaque pre-entry state, passed back to stim_unlock(), which must
 *         restore it exactly.
 *
 * @note Share the same lock across all contexts that access the same state.
 *       A static variable in a static inline hook is local to its translation
 *       unit.
 * @note If a hook can run in an ISR, use an ISR-safe critical section. Prevent
 *       local interrupts that may take a spinlock from preempting its holder.
 *       Masking local interrupts alone cannot exclude other cores.
 */
static inline stim_lock_state_t stim_lock(void) {
    return 0;
}

/**
 * @brief Leave the critical section entered by stim_lock().
 *
 * @param state Value returned by the matching stim_lock() call.
 *
 * @note Restore the state saved by this specific call to stim_lock(), even
 *       if interrupts were already masked on entry.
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
