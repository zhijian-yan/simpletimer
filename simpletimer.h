// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

/**
 * @file
 * @brief Public interface of SimpleTimer.
 *
 * Initialize a group and its periodic timers, then queue a start command for
 * each timer. Advance the timebase with stim_timebase_inc(). Call stim_poll()
 * to apply commands and process expirations. In deferred mode, deliver pending
 * callbacks with stim_dispatch().
 */

#ifndef SIMPLETIMER_H
#define SIMPLETIMER_H

#include <stdint.h>

/**
 * @brief Platform port header.
 *
 * Define STIM_PORT_HEADER to select a custom port, for example
 * -DSTIM_PORT_HEADER='"my_port.h"'. The header must provide stim_lock_state_t,
 * stim_lock(), stim_unlock(), STIM_ACQUIRE() and STIM_RELEASE().
 * The default port is "simpletimer_port.h" next to this header.
 */
#ifdef STIM_PORT_HEADER
#include STIM_PORT_HEADER
#else
#include "simpletimer_port.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Tick counter type.
 *
 * Unsigned type for the timebase, periods and deadlines. It determines
 * STIM_MAX_PERIOD_TICKS. Pair it with the signed type stim_tick_diff_t.
 */
typedef uint32_t stim_tick_t;

/**
 * @brief Signed tick difference type.
 *
 * Keep the same width as stim_tick_t. Deadline ordering assumes converting
 * a wrapped tick difference to this type yields the corresponding signed
 * difference within the half-range window.
 */
typedef int32_t stim_tick_diff_t;

/**
 * @brief Maximum timer period in ticks.
 *
 * Use periods in [1, STIM_MAX_PERIOD_TICKS]. Keep successive stim_poll()
 * snapshots at most STIM_MAX_PERIOD_TICKS ticks apart while timers run so
 * signed deadline comparisons remain valid across timebase wrap.
 */
#define STIM_MAX_PERIOD_TICKS (((stim_tick_t)(-1)) >> 1)
/**
 * @brief Maximum number of elements of a queue buffer.
 *
 * @note The ring buffer always leaves one slot free, so a queue created with
 *       this size holds at most 255 messages.
 */
#define STIM_MAX_QUEUE_SIZE   (256)
/**
 * @brief Minimum number of elements of a queue buffer.
 *
 * @note A queue created with this size holds at most one message.
 */
#define STIM_MIN_QUEUE_SIZE   (2)
/**
 * @brief Maximum event count per timer (65535).
 *
 * Only the stored count saturates. Deadlines and notifications continue
 * as scheduled.
 */
#define STIM_MAX_EVENT_COUNT  ((uint16_t)-1)

/**
 * @brief Callback execution mode.
 *
 * If expired_cb is NULL, both modes count all expirations due for each
 * timer in one update without sending notifications.
 */
typedef enum {
    /** Queue timer pointers for callbacks in stim_dispatch(). */
    STIM_CALLBACK_MODE_DEFERRED = 0,
    /** Invoke the callback in stim_poll() for each processed expiration. */
    STIM_CALLBACK_MODE_IMMEDIATE,
} stim_callback_mode_t;

/**
 * @brief Intrusive list node.
 *
 * Links a running timer into its group's ordered list. Only the library
 * should modify these links.
 */
struct stim_node {
    /** Next node, or this node itself when unlinked. */
    struct stim_node *next;
    /** Previous node, or this node itself when unlinked. */
    struct stim_node *prev;
};

/**
 * @brief Timer object.
 *
 * Initialize in place with stim_init_timer(). Even a stopped timer contains
 * links to its own node. Keep its address stable and use it with one group
 * at a time. Queued commands and deferred callbacks retain its address.
 */
typedef struct {
    /** Internal ordered-list node linking the timer into its group. */
    struct stim_node node;
    /** User data, available to the expired callback as timer->user_data. */
    void *user_data;
    /**
     * Absolute tick of the next expiration while running. The library
     * advances this deadline before calling or queuing the callback.
     */
    stim_tick_t expire_ticks;
    /** Timer period in ticks, set by stim_init_timer(). */
    stim_tick_t period_ticks;
    /**
     * Counts expirations processed by stim_poll() up to STIM_MAX_EVENT_COUNT,
     * including those with dropped notifications. Start and stop preserve it.
     * Use stim_get_event_count() to read it, stim_set_event_count() to set
     * it or stim_take_event_count() to read and clear it.
     */
    volatile uint16_t event_count;
    /** Internal state (0 for stopped, 1 for running). */
    uint8_t state;
} stim_t;

/**
 * @brief Queue message.
 *
 * Use this type to allocate command and expiration queue buffers. The library
 * manages message contents.
 */
typedef struct {
    /** Live timer pointer. No event count or deadline is saved here. */
    stim_t *timer;
    /** Start or stop command. Unused in the expiration queue. */
    uint8_t command;
} stim_message_t;

/**
 * @brief Ring buffer with a single consumer.
 *
 * Storage comes from stim_group_config_t by reference and must stay valid for
 * the group's lifetime.
 *
 * Multiple command producers require a working lock or external serialization.
 * Only stim_poll() consumes commands and produces expiration messages.
 * Only stim_dispatch() consumes expiration messages.
 */
typedef struct {
    /** Application-provided array of messages. */
    stim_message_t *buffer;
    /**
     * Buffer length minus one. This is both the maximum number of pending
     * messages and the mask used to wrap the indices.
     */
    uint8_t capacity;
    /** Next slot for the producers to fill. */
    volatile uint8_t write_index;
    /** Next slot for the consumer to read. */
    volatile uint8_t read_index;
} stim_queue_t;

/**
 * @brief Timer group.
 *
 * A group owns a timebase, queues, a shared callback and an ordered list of
 * running timers. Initialize it in place with stim_init_group(). Keep its
 * address stable because the list head contains links even when empty.
 */
typedef struct {
    /** Free-running tick counter, incremented by stim_timebase_inc(). */
    volatile stim_tick_t timebase_ticks;
    /** Optional callback shared by the group's timers. */
    void (*expired_cb)(stim_t *timer);
    /** Callback execution mode, copied from the configuration. */
    stim_callback_mode_t callback_mode;
    /** Start and stop command queue. */
    stim_queue_t command_queue;
    /** Expired-event queue, used in STIM_CALLBACK_MODE_DEFERRED mode. */
    stim_queue_t expired_queue;
    /** Internal head of the ordered list of running timers. */
    struct stim_node head;
} stim_group_t;

/**
 * @brief Group initialization configuration.
 *
 * A C99 designated initializer zeroes omitted fields. Zero selects deferred
 * delivery for callback_mode. The configuration may go out of scope after
 * stim_init_group(). Keep queue buffers separate and valid for the group's
 * lifetime.
 */
typedef struct {
    /** Callback for each delivered expiration. Use NULL to count only. */
    void (*expired_cb)(stim_t *timer);
    /** Must be STIM_CALLBACK_MODE_DEFERRED or STIM_CALLBACK_MODE_IMMEDIATE. */
    stim_callback_mode_t callback_mode;
    /** Required storage for the command queue. */
    stim_message_t *command_queue_buffer;
    /**
     * Required in deferred mode even if expired_cb is NULL.
     * Ignored in immediate mode.
     */
    stim_message_t *expired_queue_buffer;
    /**
     * Length of command_queue_buffer in elements, a power of two in
     * [STIM_MIN_QUEUE_SIZE, STIM_MAX_QUEUE_SIZE].
     */
    uint16_t command_queue_size;
    /**
     * Length of expired_queue_buffer in elements. Deferred mode uses the
     * same size rules as command_queue_size. Ignored in immediate mode.
     */
    uint16_t expired_queue_size;
} stim_group_config_t;

/**
 * @brief Increment the group timebase by one tick.
 *
 * Call once per fixed tick for each group. Only stim_poll() processes
 * commands and expirations. If an interrupt advances the timebase, provide
 * suitable critical sections in the port header before enabling it.
 *
 * @param group Initialized timer group.
 *
 * @return 0 on success, -1 if group is NULL.
 */
int stim_timebase_inc(stim_group_t *group);
/**
 * @brief Initialize a timer.
 *
 * Clears the timer state, stores the period and the user data, and leaves the
 * timer in the stopped state.
 *
 * @param timer Timer to initialize in place.
 * @param period_ticks Period in [1, STIM_MAX_PERIOD_TICKS].
 * @param user_data Optional pointer available as timer->user_data.
 *
 * @return 0 on success, -1 if timer is NULL or period_ticks is out of range.
 *         An invalid period leaves the timer unchanged.
 *
 * @note Before reinitializing or freeing a timer, prevent new commands,
 *       ensure stim_poll() has applied any required stop, and drain pending
 *       references in both queues. Wait for outstanding callbacks to finish.
 *       Keep user_data valid for as long as callbacks use it.
 */
int stim_init_timer(stim_t *timer, stim_tick_t period_ticks, void *user_data);
/**
 * @brief Initialize a group.
 *
 * Reset the timebase, queues and list head. Reinitialization does not unlink
 * running timers. Stop them and finish pending work before reusing a group.
 *
 * @param group Timer group to initialize in place.
 * @param config Read-only settings. The group retains the buffer pointers.
 *
 * @return 0 on success, -1 for a NULL group or config, an unknown callback
 *         mode, a missing or incorrectly sized required buffer, or identical
 *         queue buffer pointers in deferred mode. Failure leaves the group
 *         unchanged.
 *
 * @note Each required queue size must be a power of two between
 *       STIM_MIN_QUEUE_SIZE and STIM_MAX_QUEUE_SIZE, inclusive.
 * @note The command queue is always required. Deferred mode also requires
 *       a separate expiration queue even when expired_cb is NULL. Immediate
 *       mode ignores expired_queue_buffer and expired_queue_size.
 */
int stim_init_group(stim_group_t *group, const stim_group_config_t *config);
/**
 * @brief Queue a request to start a periodic timer.
 *
 * When stim_poll() applies the command to a stopped timer, the first deadline
 * is that poll's time snapshot plus the period. If the timer is already
 * running at that point, its deadline stays unchanged.
 *
 * @param timer Timer initialized with stim_init_timer().
 * @param group Initialized group that will schedule this timer.
 * @return 0 if queued, 1 if the command queue is full, -1 if either pointer
 *         is NULL.
 *
 * @note Group ownership is not checked. Use the same group for all commands
 *       until the timer is stopped and all pending references have cleared.
 */
int stim_start_timer(stim_t *timer, stim_group_t *group);
/**
 * @brief Queue a request to stop a timer.
 *
 * A stop queued before the poll snapshot takes effect before the deadline
 * check and skips unprocessed expirations. A stop queued after the snapshot
 * waits for the next poll. Stopping an already stopped timer has no effect.
 * Previously queued expiration messages remain available to stim_dispatch().
 *
 * @param timer Initialized timer to stop.
 * @param group Same group used to start the timer.
 * @return 0 if queued, 1 if the command queue is full, -1 if either pointer
 *         is NULL.
 */
int stim_stop_timer(stim_t *timer, stim_group_t *group);
/**
 * @brief Process pending commands and check timer expiration.
 *
 * Read the timebase and command queue write index in one critical section.
 * Apply only the commands queued at that snapshot, in FIFO order, then
 * process deadlines due at the captured tick. Commands queued after the
 * snapshot wait for the next poll, including those from immediate callbacks.
 * Deadlines advance even when the event count reaches STIM_MAX_EVENT_COUNT.
 *
 * With a NULL expired_cb, update each due timer once. Count all expirations
 * through the snapshot and advance to the first deadline after it.
 *
 * With a non-NULL expired_cb, process one expiration at a time. Advance the
 * deadline and update the count before invoking the callback or queuing the
 * timer pointer for stim_dispatch(). A full queue drops the new notification.
 *
 * @param group Initialized timer group.
 * @return -1 if group is NULL. Otherwise the number of notifications dropped
 *         by this call, always 0 in immediate mode or without a callback.
 *
 * @note Use one poller per group. Do not call stim_poll() from a callback.
 * @note Poll within STIM_MAX_PERIOD_TICKS while timers run. Poll often
 *       enough to keep the total drops per call within the int range.
 */
int stim_poll(stim_group_t *group);
/**
 * @brief Process expiration events and run the expiration callback.
 *
 * In deferred mode, deliver queued notifications in FIFO order. Each callback
 * sees the live timer, which may have expired again or stopped since enqueue.
 *
 * @param max_event_count Notification limit for this call. Zero does no work.
 * @param group Initialized timer group.
 *
 * @return -1 if group is NULL, otherwise 0 regardless of callbacks delivered.
 *
 * @note Use one non-reentrant dispatcher per group. If polling and dispatch
 *       can overlap, see the requirements in simpletimer_port.h.
 */
int stim_dispatch(uint8_t max_event_count, stim_group_t *group);
/**
 * @brief Set the timer event count.
 *
 * Setting the count leaves the deadline and queued notifications unchanged.
 * Use stim_take_event_count() to read and clear the count in one operation.
 *
 * @param timer Initialized timer.
 * @param event_count New event count. Pass 0 to reset the counter.
 *
 * @return 0 on success, -1 if timer is NULL.
 *
 * @note Once the count reaches STIM_MAX_EVENT_COUNT, use this function to
 *       set a lower value or stim_take_event_count() to clear it.
 */
int stim_set_event_count(stim_t *timer, uint16_t event_count);
/**
 * @brief Read the timer event count without clearing it.
 *
 * @param timer Initialized timer.
 * @return The count (0 to STIM_MAX_EVENT_COUNT), or -1 if timer is NULL.
 */
int32_t stim_get_event_count(const stim_t *timer);
/**
 * @brief Read the timer event count and clear it to zero.
 *
 * The read and reset share one critical section. The timer's deadline and
 * queued notifications remain unchanged.
 *
 * @param timer Initialized timer.
 * @return The count before the reset (0 to STIM_MAX_EVENT_COUNT), or -1 if
 *         timer is NULL.
 *
 * @note For concurrent use, the port lock must protect all accesses to the
 *       count, including updates in stim_poll().
 */
int32_t stim_take_event_count(stim_t *timer);

#ifdef __cplusplus
}
#endif

#endif
