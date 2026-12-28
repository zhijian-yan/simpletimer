// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

/**
 * @file
 * @brief Public interface of SimpleTimer.
 *
 * Initialize a group and its timers, then call stim_start_timer() for each
 * timer. Advance the timebase with stim_timebase_inc() at a fixed interval.
 * Call stim_poll() to apply commands and process expirations. Deferred
 * callbacks run when you call stim_dispatch().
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
 * Keep this type unsigned and the same width as stim_tick_diff_t.
 */
typedef uint32_t stim_tick_t;

/**
 * @brief Signed tick difference type.
 *
 * Casting a wrapped tick difference to this type must preserve the signed
 * offset within half the counter range.
 */
typedef int32_t stim_tick_diff_t;

/**
 * @brief Maximum timer period in ticks.
 *
 * While timers run, keep successive polls within this limit so deadline
 * comparisons remain valid across tick wraparound.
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
 * The count saturates here. Deadlines and notifications continue as usual.
 */
#define STIM_MAX_EVENT_COUNT  ((uint16_t)-1)

/**
 * @brief Select when the expiration callback runs.
 */
typedef enum {
    /** Queue timer pointers for callbacks in stim_dispatch(). */
    STIM_CALLBACK_MODE_DEFERRED = 0,
    /** Run the callback in stim_poll() for each expiration. */
    STIM_CALLBACK_MODE_IMMEDIATE,
} stim_callback_mode_t;

/**
 * @brief Internal node in the list of timers ordered by deadline.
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
 * Initialize in place with stim_init_timer(). Keep the address fixed even
 * when stopped and use one group at a time. Treat all fields except
 * user_data as read-only. If polling can overlap, use the count accessors
 * and avoid reading internal state directly.
 */
typedef struct {
    /** Internal list node. */
    struct stim_node node;
    /** User data available to the expiration callback. */
    void *user_data;
    /** Absolute tick of the next expiration while running. */
    stim_tick_t expire_ticks;
    /** Timer period in ticks, set by stim_init_timer(). */
    stim_tick_t period_ticks;
    /**
     * Expirations counted by stim_poll(), including dropped notifications.
     * The count saturates at STIM_MAX_EVENT_COUNT and survives start and stop.
     */
    volatile uint16_t event_count;
    /** Internal state (0 for stopped, 1 for running). */
    uint8_t state;
} stim_t;

/**
 * @brief Command or expiration queue message.
 */
typedef struct {
    /** Pointer to the live timer. */
    stim_t *timer;
    /** Start or stop command. Unused in the expiration queue. */
    uint8_t command;
} stim_message_t;

/**
 * @brief Ring buffer with a single consumer.
 *
 * Serialize command producers. Only stim_poll() consumes commands and
 * queues expirations. Only stim_dispatch() consumes expiration messages.
 */
typedef struct {
    /** Application-provided array of messages. */
    stim_message_t *buffer;
    /** Buffer length minus one. Also the mask for wrapping the indices. */
    uint8_t capacity;
    /** Next slot for the producers to fill. */
    volatile uint8_t write_index;
    /** Next slot for the consumer to read. */
    volatile uint8_t read_index;
} stim_queue_t;

/**
 * @brief Timer group.
 *
 * Initialize in place with stim_init_group(). Keep the address fixed even
 * when the list of running timers is empty.
 */
typedef struct {
    /** Free-running tick counter, incremented by stim_timebase_inc(). */
    volatile stim_tick_t timebase_ticks;
    /** Optional callback shared by the group's timers. */
    void (*expired_cb)(stim_t *timer);
    /** Callback execution mode. */
    stim_callback_mode_t callback_mode;
    /** Start and stop command queue. */
    stim_queue_t command_queue;
    /** Expiration queue for deferred callbacks. */
    stim_queue_t expired_queue;
    /** Internal head of the ordered list of running timers. */
    struct stim_node head;
} stim_group_t;

/**
 * @brief Group initialization configuration.
 *
 * Both modes require a command queue. Deferred mode (callback_mode = 0)
 * also requires a separate expiration queue even if expired_cb is NULL.
 * Immediate mode ignores both expiration queue fields.
 *
 * Each required buffer length must be a power of two in
 * [STIM_MIN_QUEUE_SIZE, STIM_MAX_QUEUE_SIZE]. One slot stays free.
 */
typedef struct {
    /** Callback for each delivered expiration. Use NULL to count only. */
    void (*expired_cb)(stim_t *timer);
    /** Must be STIM_CALLBACK_MODE_DEFERRED or STIM_CALLBACK_MODE_IMMEDIATE. */
    stim_callback_mode_t callback_mode;
    /** Required storage for the command queue. */
    stim_message_t *command_queue_buffer;
    /** Storage for the deferred expiration queue. */
    stim_message_t *expired_queue_buffer;
    /** Length of command_queue_buffer in elements. */
    uint16_t command_queue_size;
    /** Length of expired_queue_buffer in elements. */
    uint16_t expired_queue_size;
} stim_group_config_t;

/**
 * @brief Increment the group timebase by one tick.
 *
 * Call once per tick for each group. If called from an interrupt, provide
 * interrupt-safe critical sections in the port header.
 *
 * @param group Initialized timer group.
 *
 * @return 0 on success, -1 if group is NULL.
 */
int stim_timebase_inc(stim_group_t *group);
/**
 * @brief Initialize a stopped timer with an event count of zero.
 *
 * @param timer Timer to initialize in place.
 * @param period_ticks Period in [1, STIM_MAX_PERIOD_TICKS].
 * @param user_data Optional pointer. Keep its target valid until all
 *                  callbacks using it finish.
 *
 * @return 0 on success, -1 if timer is NULL or period_ticks is out of range.
 *         An invalid period leaves the timer unchanged.
 *
 * @note Before reusing or freeing a timer, block new requests, let stim_poll()
 *       apply the stop, drain queued notifications and wait for callbacks
 *       to finish.
 */
int stim_init_timer(stim_t *timer, stim_tick_t period_ticks, void *user_data);
/**
 * @brief Initialize a group from a configuration.
 *
 * Success resets the timebase, queues and list head. Failure leaves the
 * group unchanged. Stop all timers and finish pending work before reuse.
 *
 * @param group Timer group to initialize in place.
 * @param config Settings to copy into the group.
 *
 * @note Keep the queue buffers separate and valid while the group uses them.
 *       The config object itself may go out of scope after this call.
 *
 * @return 0 on success, -1 if group or config is NULL, callback_mode is
 *         invalid, a required buffer is missing or incorrectly sized, or
 *         both buffer pointers are identical in deferred mode.
 */
int stim_init_group(stim_group_t *group, const stim_group_config_t *config);
/**
 * @brief Queue a request to start a periodic timer.
 *
 * The first deadline is one period after the tick captured by the poll
 * that applies the command. Starting a running timer keeps its deadline.
 *
 * @param timer Timer initialized with stim_init_timer().
 * @param group Initialized group that will schedule this timer.
 * @return 0 if queued, 1 if the command queue is full, -1 if either pointer
 *         is NULL.
 *
 * @note Group ownership is not checked. Stop the timer and drain pending
 *       references before switching groups.
 */
int stim_start_timer(stim_t *timer, stim_group_t *group);
/**
 * @brief Queue a request to stop a timer.
 *
 * When stim_poll() applies the stop, it skips unprocessed expirations.
 * Queued notifications remain available to stim_dispatch(). Stopping a
 * stopped timer has no effect.
 *
 * @param timer Initialized timer to stop.
 * @param group Same group used to start the timer.
 * @return 0 if queued, 1 if the command queue is full, -1 if either pointer
 *         is NULL.
 */
int stim_stop_timer(stim_t *timer, stim_group_t *group);
/**
 * @brief Apply pending commands and process timer expirations.
 *
 * Capture the timebase and command queue write index in one critical section.
 * Apply commands queued at that point in FIFO order before checking deadlines
 * at the captured tick. Later commands, including those from immediate
 * callbacks, wait for the next poll.
 *
 * For each elapsed period, advance the deadline and update the count before
 * calling expired_cb or queuing the timer pointer. A full queue drops the
 * new notification. If expired_cb is NULL, process all elapsed periods in
 * one update per due timer.
 *
 * @param group Initialized timer group.
 * @return -1 if group is NULL. Otherwise the number of notifications dropped
 *         by this call, always 0 in immediate mode or without a callback.
 *
 * @note Use one non-reentrant poller per group. Never poll from a callback.
 * @note Poll at least once every STIM_MAX_PERIOD_TICKS ticks while timers
 *       run. Keep the number of drops per call within the int range.
 */
int stim_poll(stim_group_t *group);
/**
 * @brief Deliver queued expiration callbacks.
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
 * The deadline and queued notifications stay unchanged.
 *
 * @param timer Initialized timer.
 * @param event_count New event count. Pass 0 to reset the counter.
 *
 * @return 0 on success, -1 if timer is NULL.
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
 * @brief Read and clear the timer event count in one critical section.
 *
 * @param timer Initialized timer.
 * @return The previous count (0 to STIM_MAX_EVENT_COUNT), or -1 if timer
 *         is NULL.
 */
int32_t stim_take_event_count(stim_t *timer);

#ifdef __cplusplus
}
#endif

#endif
