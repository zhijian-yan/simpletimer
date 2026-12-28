<h1 align="center">SimpleTimer</h1>

<p align="center"><a href="README.md">English</a> | <a href="README_zh.md">简体中文</a></p>

<p align="center"><em>Lightweight software timers for embedded systems</em></p>

<p align="center">
<a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/license-MIT-blue.svg?style=flat-square"></a>
<img alt="Language" src="https://img.shields.io/badge/language-C99-blue.svg?style=flat-square">
<img alt="Dependencies" src="https://img.shields.io/badge/dependencies-none-brightgreen.svg?style=flat-square">
<img alt="Dynamic memory" src="https://img.shields.io/badge/dynamic_memory-none-brightgreen.svg?style=flat-square">
<img alt="Platform" src="https://img.shields.io/badge/platform-bare--metal_%7C_RTOS-lightgrey.svg?style=flat-square">
</p>

## Features

* Periodic timers sharing a timebase, expiration callback and queues within each group
* An ordered doubly linked list with an O(1) check for the earliest deadline
* Timebase wraparound support within the documented period and polling limits
* Asynchronous start and stop through a command queue
* Batch catch-up when counting only, and one notification attempt per expiration when callbacks are enabled
* Immediate or deferred callbacks and a separate saturating count per timer
* Application-provided queue buffers, with each poll reporting notifications dropped due to a full queue
* C99 with no OS dependency or dynamic allocation

## Usage

### Quick start

Compile [simpletimer.c](simpletimer.c) and include [simpletimer.h](simpletimer.h). This loop uses a 1 ms timebase and a period of 500 ticks. The application supplies `wait_for_1ms_tick()` to wait for the next fixed tick and `led_toggle()` to toggle the LED. All calls run serially, so the default port hooks suffice.

```c
#include "simpletimer.h"

static stim_t led_timer;
static stim_group_t group;
static stim_message_t commands[16];
static stim_message_t expirations[16];

extern void wait_for_1ms_tick(void);
extern void led_toggle(void);

static void led_expired_cb(stim_t *timer) {
    (void)timer;
    led_toggle();
}

int main(void) {
    const stim_group_config_t config = {
        .expired_cb = led_expired_cb,
        .callback_mode = STIM_CALLBACK_MODE_DEFERRED,
        .command_queue_buffer = commands,
        .expired_queue_buffer = expirations,
        .command_queue_size = sizeof commands / sizeof commands[0],
        .expired_queue_size = sizeof expirations / sizeof expirations[0],
    };

    if (stim_init_group(&group, &config) != 0)
        return -1;
    if (stim_init_timer(&led_timer, 500, 0) != 0)
        return -1;
    if (stim_start_timer(&led_timer, &group) != 0)
        return -1;
    if (stim_poll(&group) != 0)
        return -1;

    for (;;) {
        wait_for_1ms_tick();
        stim_timebase_inc(&group);
        if (stim_poll(&group) != 0)
            return -1;
        stim_dispatch(8, &group);
    }
}
```

The first `stim_poll()` applies the start command at tick 0. Each tick thereafter advances the timebase, polls for expirations and dispatches up to eight notifications. The LED toggles at dispatch time, so a backlog can cause several toggles in quick succession. The example treats any dropped command or notification as an error.

### When start and stop take effect

`stim_timebase_inc()` only advances the specified group's timebase by one tick. `stim_start_timer()` and `stim_stop_timer()` only enqueue commands. **Each `stim_poll()` reads the timebase and the command queue write index in one critical section.** It applies the commands queued at that snapshot in FIFO order, then checks deadlines against the captured tick.

Commands queued after the snapshot wait for the next poll, even if the current poll is still processing commands. This limits each poll to at most `command_queue_size - 1` commands and prevents a new timer from starting at an earlier poll's tick.

Consider a timer with a period of three ticks, a deferred callback and enough queue space. Assume no calls to `stim_dispatch()` during this interval.

| Tick | Action | Result |
| ---: | --- | --- |
| 4 | Call `stim_start_timer()` | The command is queued. The timer is still stopped |
| 10 | Call `stim_poll()` | The timer starts with its first deadline at tick 13 |
| 20 | Call `stim_poll()` again | The poll processes expirations at 13, 16 and 19. The next deadline is 22 |
| 21 | Queue a stop and call `stim_poll()` | The timer stops. All three queued notifications can still be dispatched |

* **Repeated commands** depend on timer state when processed. Starting a running timer preserves its deadline. Stopping a stopped timer has no effect. To restart, queue a stop followed by a start and check both return values. If a poll takes its snapshot between the two commands, the restart waits for the next poll.
* **Stopping during catch-up** depends on when the stop is queued. A stop queued before the snapshot at tick 20 skips all three unprocessed expirations. A stop queued after the snapshot leaves all three expirations due, even if the poll has yet to check deadlines. A stop from an immediate callback also waits for the next poll.
* **Catch-up** follows the original schedule. With `expired_cb == NULL`, `stim_poll()` updates each due timer once. In the example above, a single update at tick 20 would account for all three expirations and advance the deadline to tick 22. With a callback, `stim_poll()` processes each expiration separately. Keep callbacks short and poll often enough to keep the total notifications dropped per call within `INT_MAX`.
* **List operations** take O(1) to check the earliest deadline and up to O(n) to insert or reschedule a timer.

Set `period_ticks` between 1 and `STIM_MAX_PERIOD_TICKS` inclusive. Keep successive polls at most that many ticks apart while timers run so deadlines compare correctly across timebase wrap. With the default `uint32_t` type for `stim_tick_t`, the limit is 2,147,483,647. If you change the tick width, keep `stim_tick_diff_t` as the signed type of the same width and verify that converting a wrapped difference gives the expected signed value on the target.

### Callbacks, counts and queues

| Mode | Expiration handling | Required queues |
| --- | --- | --- |
| `STIM_CALLBACK_MODE_IMMEDIATE` | Call `expired_cb` inside `stim_poll()` | Command |
| `STIM_CALLBACK_MODE_DEFERRED` | Queue the timer pointer for `stim_dispatch()` to call `expired_cb` in FIFO order | Command and expiration |

Set `expired_cb` to `NULL` to count expirations without sending notifications. Choose immediate mode to omit the expiration queue in this case. **Deferred mode always requires a valid expiration queue**, even with a null callback.

* `stim_init_group()` accepts a `const stim_group_config_t`. A zero `callback_mode` selects deferred delivery. Immediate mode ignores `expired_queue_buffer` and `expired_queue_size`, so you can omit both from a designated initializer.
* Provide `command_queue_buffer` in both modes. In deferred mode, provide a separate, non-overlapping `expired_queue_buffer`. Each queue size is the number of `stim_message_t` elements in its array and must be a power of two from 2 through 256. One slot stays free, so 16 elements hold 15 messages. A full command queue rejects new commands. A full expiration queue drops new notifications.
* `stim_poll()` counts expirations even when there is no callback or a notification is dropped. It checks how much room remains before adding to `event_count`, so the count saturates at `STIM_MAX_EVENT_COUNT` (65535) without wrapping. Starts and stops preserve the count. At the limit, deadlines still advance and notification attempts continue. Excess expirations are not saved for the next read.
* `stim_get_event_count()` reads the count without clearing it. `stim_set_event_count()` sets it to a specified value. To read and clear the count, use `stim_take_event_count()`. It performs both steps in one critical section so a concurrent increment cannot fall between them when the port lock is configured correctly. Setting or clearing the count leaves the deadline and queued notifications unchanged.

### Return values

| Function | Return value |
| --- | --- |
| `stim_init_group` | 0 on success, -1 for a null group or configuration, an unknown callback mode, a missing required buffer, an invalid required queue size or identical buffer pointers in deferred mode |
| `stim_init_timer` | 0 on success, -1 for a null timer or a period outside the allowed range. `user_data` may be null |
| `stim_start_timer`, `stim_stop_timer` | 0 if queued, 1 if the queue is full and the command was rejected, -1 for a null timer or group |
| `stim_poll` | Notifications dropped by this call, 0 in immediate mode or without a callback. -1 for a null group |
| `stim_dispatch` | Delivers up to `max_event_count` notifications. Zero requests none. Returns -1 for a null group and 0 otherwise |
| `stim_timebase_inc`, `stim_set_event_count` | 0 on success, -1 for a null group or timer respectively |
| `stim_get_event_count` | Current count (0 to 65535) as an `int32_t`, or -1 for a null timer |
| `stim_take_event_count` | Count before clearing (0 to 65535) as an `int32_t`, or -1 for a null timer |

### Object lifetime and reuse

Failed initialization leaves the target timer or group unchanged. Keep initialized `stim_t` and `stim_group_t` objects at stable addresses. Their list links can point back to themselves even when a timer is stopped or a group is empty. The configuration may go out of scope after initialization. The queue buffers must remain valid for the group's lifetime. Use a timer with one group at a time. The library does not check ownership.

A deferred notification stores only a timer pointer. The callback sees the live object, which may have stopped or expired again. Identify timers by pointer or by `timer->user_data`.

Before freeing, reinitializing or moving a timer to another group, prevent new requests, ensure any necessary stop was queued and applied by `stim_poll()`, dispatch remaining notifications for that timer and wait for outstanding callbacks. Keep the object referenced by `user_data` alive through its last use. Stop all timers before reinitializing a group. Resetting its list head leaves the individual timer links untouched.

## Porting

### Concurrency

Use one poller and one dispatcher per group. Neither may reenter itself. Do not call `stim_poll()` from a callback.

If an interrupt advances the timebase, it shares that counter with the poller even when all queue operations run in the main loop. Implement interrupt-safe critical sections or serialize these accesses externally. Enable the interrupt only after initialization. Remove the corresponding `stim_timebase_inc()` from the main loop and keep polling and dispatching.

### Platform hooks

The hooks in [simpletimer_port.h](simpletimer_port.h) default to no-ops. To use your own header, compile the library and application with `-DSTIM_PORT_HEADER='"my_port.h"'`.

The port header must define `stim_lock_state_t`, which defaults to `int`. The library passes the value returned by `stim_lock()` unchanged to the matching `stim_unlock()`. Custom ports can use the platform's native type for saved interrupt state. To update an existing port whose hooks use `int`, add `typedef int stim_lock_state_t;` to its header.

| Hook | Role |
| --- | --- |
| `stim_lock()`, `stim_unlock(state)` | Protect timebase and count accesses and both queue producers. Serialize command producers and restore the state saved by each matching lock call |
| `STIM_ACQUIRE()` | On either side, check the other side's index before accessing the slot |
| `STIM_RELEASE()` | Publish the write index after writing a message. Advance the read index after copying it to release the slot |

Use the same lock for timebase updates, command enqueue operations and the poll snapshot. The poll releases the lock immediately after taking the snapshot. Consumers dequeue messages without the lock. If producers and consumers can overlap, even on one core, verify atomic index access, compiler and hardware ordering, and visibility of shared data. `volatile` alone cannot synchronize threads. Serialize access externally if these guarantees are unavailable.

### Bare-metal Cortex-M example

This example assumes a single core, interrupts masked by PRIMASK for every participating handler, atomic index access and a CMSIS `__DMB()` that provides the required ordering.

```c
#include <stdint.h>
#include "cmsis_compiler.h"

typedef uint32_t stim_lock_state_t;

static inline stim_lock_state_t stim_lock(void) {
    stim_lock_state_t state = __get_PRIMASK();
    __disable_irq();
    return state;
}

static inline void stim_unlock(stim_lock_state_t state) {
    __set_PRIMASK(state);
}

#define STIM_ACQUIRE() __DMB()
#define STIM_RELEASE() __DMB()
```

### FreeRTOS example

If the port provides these APIs and all participating interrupts may use the corresponding FreeRTOS calls, replace the lock state type and functions above with the following. Keep the queue barriers appropriate for the target.

```c
#include "FreeRTOS.h"
#include "task.h"

typedef UBaseType_t stim_lock_state_t;

static inline stim_lock_state_t stim_lock(void) {
    if (xPortIsInsideInterrupt())
        return taskENTER_CRITICAL_FROM_ISR();
    taskENTER_CRITICAL();
    return 0;
}

static inline void stim_unlock(stim_lock_state_t state) {
    if (xPortIsInsideInterrupt()) {
        taskEXIT_CRITICAL_FROM_ISR(state);
    } else {
        taskEXIT_CRITICAL();
    }
}
```

Check the port's interrupt priority limits and critical section behavior before scheduler startup. Task-only callers can use task critical sections. Avoid task mutexes in interrupt handlers.

### Multiple cores

All cores accessing the same state must share the lock. If an interrupt can take a spinlock, mask participating local interrupts before acquiring it and restore the mask after releasing it. Otherwise an interrupt may preempt the lock holder and wait forever. Define the shared lock once. A static variable in a `static inline` header function creates a separate copy per translation unit. Non-coherent caches require non-cacheable shared memory or explicit cache maintenance.
