// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

/**
 * @file
 * @brief Platform hooks of SimpleTimer: the critical section and queue
 * ordering barriers.
 *
 * This file belongs to the application: adapt it to the target and keep it
 * across library updates. To keep it outside the library tree, define
 * STIM_PORT_HEADER to its name.
 */

#ifndef SIMPLETIMER_PORT_H
#define SIMPLETIMER_PORT_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Enter the critical section.
 *
 * The library calls this around the state shared between contexts: the group
 * timebase, a timer's event count and the producer side of both queues (write
 * index and entry write). It serializes the command queue's producers. Each
 * queue's single consumer updates its read index without the lock, using its
 * single-consumer rule and the STIM_ACQUIRE() / STIM_RELEASE() barriers.
 * Called by stim_timebase_inc(), stim_start_timer(), stim_stop_timer(),
 * stim_set_event_count(), stim_get_event_count() and stim_poll(); poll also
 * re-enters through stim_queue_send() for expired events in deferred mode.
 *
 * @return Opaque pre-entry state, passed back to stim_unlock(), which must
 *         restore it exactly.
 *
 * @note The default no-op is correct only while one execution context uses the
 *       group.
 * @note Keep the hooks stateless: a static inline definition is private per
 *       translation unit, so a function-local static would be one per TU, not
 *       one per program.
 * @note If a hook may run in an ISR, disable interrupts or use the ISR-safe
 *       RTOS critical section; a mutex is not ISR-safe, and a spinlock that
 *       does not mask local interrupts deadlocks when an ISR preempts its
 *       holder. For task-only use, an RTOS critical section or mutex works.
 */
static inline int stim_lock(void) {
    return 0;
}

/**
 * @brief Leave the critical section entered by stim_lock().
 *
 * @param stim_lock_state Value returned by the matching stim_lock() call.
 *
 * @note If nesting is supported, restore the outermost state; save and restore
 *       the interrupt mask instead of unconditionally enabling interrupts.
 */
static inline void stim_unlock(int stim_lock_state) {
    (void)stim_lock_state;
}

/**
 * @brief Ordering barrier between a queue entry and its index.
 *
 * Called after a queue index load and before touching the data it protects.
 *
 * @note The default no-op is enough on a single core. A multi-core target needs
 *       a real acquire barrier (e.g. CMSIS __DMB()): volatile alone provides no
 *       ordering, so a core could observe an index before the entry.
 */
#define STIM_ACQUIRE() ((void)0)

/**
 * @brief Ordering barrier before a queue index is stored.
 *
 * Called before the index that publishes a queue entry is written, so the
 * entry is visible first.
 *
 * @note The default no-op is enough on a single core; a multi-core target needs
 *       a real release barrier. Keep it consistent with STIM_ACQUIRE().
 */
#define STIM_RELEASE() ((void)0)

#ifdef __cplusplus
}
#endif

#endif
