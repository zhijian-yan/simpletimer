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

* Group-based management: the timers of a group share the timebase, the callback and the queues
* Ordered intrusive doubly-linked list scheduler; the timer that expires first is at the head
* O(1) expiration check and overflow-safe tick comparison
* Catch-up: a timer that is behind reports one expiration per elapsed period
* Start and stop carried out asynchronously through a command queue, callable from an interrupt handler, a task or the main loop
* Immediate and deferred callbacks
* A per-timer expiration count, readable and writable atomically
* Expiration event queue buffer provided by the application; dropped events are counted and reported
* The expiration callback may be omitted, in which case expirations are only counted
* No dynamic memory allocation, no OS dependency, C99
* The platform-specific critical section and ordering barriers are isolated behind porting hooks

## Porting

Porting SimpleTimer means implementing the four hooks in `simpletimer_port.h`; that file belongs to the application, so keep your own version across updates.

### Hooks

| Hook | Role |
| ---- | ---- |
| `int stim_lock(void)` | Enters the critical section around the shared state (timebase, event count, queue producer side); returns the previous state |
| `void stim_unlock(int state)` | Leaves the critical section and restores the state from `stim_lock()` |
| `STIM_ACQUIRE()` | Ordering barrier after a queue index load, before the entry it publishes is accessed |
| `STIM_RELEASE()` | Ordering barrier before the queue index that publishes an entry is stored |

### Default implementation

The shipped hooks are no-ops. They are sufficient on a 32-bit single-core target or while a group is used by one execution context: with the default tick type, the timebase, queue indices and event count are naturally aligned and at most 32 bits, so a single-context access cannot tear and needs no ordering barrier.

### Example: bare metal

The timebase is normally incremented from a SysTick or timer ISR while the main loop polls, so the lock must save and restore the interrupt mask; a single core needs no ordering barrier.

```c
/* simpletimer_port.h */
#include "cmsis_compiler.h" /* CMSIS 5; include core_cm*.h on older versions */

static inline int stim_lock(void) {
    int state = __get_PRIMASK();
    __disable_irq();
    return state;
}

static inline void stim_unlock(int stim_lock_state) {
    __set_PRIMASK(stim_lock_state);
}
```

### Example: RTOS

The hooks run in both contexts: `stim_timebase_inc()` normally runs in SysTick, `stim_poll()` / `stim_dispatch()` in tasks, and `stim_start_timer()` / `stim_stop_timer()` in either. Select the FreeRTOS critical section with `xPortIsInsideInterrupt()` (Cortex-M ports):

```c
/* simpletimer_port.h */
#include "FreeRTOS.h"
#include "task.h"

static inline int stim_lock(void) {
    if (xPortIsInsideInterrupt()) {
        return (int)taskENTER_CRITICAL_FROM_ISR();
    }
    taskENTER_CRITICAL();
    return 0;
}

static inline void stim_unlock(int stim_lock_state) {
    if (xPortIsInsideInterrupt()) {
        taskEXIT_CRITICAL_FROM_ISR((UBaseType_t)stim_lock_state);
    } else {
        taskEXIT_CRITICAL();
    }
}
```

`taskENTER_CRITICAL_FROM_ISR()` requires an ISR priority at or below `configMAX_SYSCALL_INTERRUPT_PRIORITY` (numerically greater than or equal to it on Cortex-M); SysTick normally qualifies. If the timebase runs in a task and every hook call is in a task, use `taskENTER_CRITICAL()` / `taskEXIT_CRITICAL()`. A mutex is not ISR-safe.

Start timers after `vTaskStartScheduler()`: a task-context critical section entered before the scheduler starts leaves interrupts masked on Cortex-M until it starts.

A single core needs no ordering barrier, so keep the shipped `STIM_ACQUIRE()` / `STIM_RELEASE()`.

### Example: multi-core

One lock must be shared by every core, and the queue needs real ordering barriers: `volatile` alone gives no ordering, so a core could see the index before the entry. Mask local interrupts before taking the spinlock; otherwise an ISR that preempts the holder deadlocks.

```c
/* simpletimer_port.h */
#include "cmsis_compiler.h"

/* stim_spinlock is defined once by the SoC support code;
   spin_lock() / spin_unlock() come from the SoC */
static inline int stim_lock(void) {
    int state = __get_PRIMASK();
    __disable_irq();
    spin_lock(&stim_spinlock);
    return state;
}

static inline void stim_unlock(int stim_lock_state) {
    spin_unlock(&stim_spinlock);
    __set_PRIMASK(stim_lock_state);
}

#define STIM_ACQUIRE() __DMB()
#define STIM_RELEASE() __DMB()
```

The port header is expanded once per translation unit, so define `stim_spinlock` exactly once for the whole program (SoC code or one `.c` file) and only declare it `extern` here; per-TU copies do not exclude each other.

The hooks never nest, so a non-recursive spinlock is enough. It must provide acquire/release semantics, and the critical section must stay short. `STIM_ACQUIRE()` / `STIM_RELEASE()` order the queue handoff only; they do not replace the lock. With non-coherent caches, barriers are not enough: use non-cacheable memory or explicit cache maintenance.

### Notes

* Keep the hooks stateless: a `static inline` definition is private per translation unit, so a function-local static would exist once per TU, not once per program; if nesting is supported, unlock must restore the outermost state
* The lock is taken by `stim_timebase_inc()`, `stim_start_timer()`, `stim_stop_timer()`, `stim_set_event_count()`, `stim_get_event_count()` and `stim_poll()`; it also serializes command producers. Each queue's single consumer updates its read index lock-free, using `STIM_ACQUIRE()` / `STIM_RELEASE()`

## Usage

### 1. Define the objects and the callback

```c
#include "simpletimer.h"

#define TIMER_NUM       2
#define HEARTBEAT_TICKS 1000 /* 1 s with a 1 ms timebase */
#define SAMPLE_TICKS    100  /* 100 ms */

static stim_t timers[TIMER_NUM];
static stim_group_t group;
static stim_message_t command_buffer[16]; /* start/stop commands */
static stim_message_t expired_buffer[16]; /* expiration events, deferred mode */

/* Set by the callback, handled by the main loop */
static volatile uint8_t heartbeat_flag;
static volatile uint8_t sample_flag;

static void timer_expired_cb(stim_t *timer) {
    if (timer == &timers[0])
        heartbeat_flag = 1;
    else
        sample_flag = 1;
}
```

The callback receives the timer, so the timers are told apart by comparing that pointer, or through `timer->user_data`, which is stored by `stim_init_timer()`.

### 2. Initialize the group and the timers

```c
stim_group_config_t config = {
    .expired_cb = timer_expired_cb,
    .callback_mode = STIM_CALLBACK_MODE_DEFERRED,
    .command_buffer = command_buffer,
    .command_queue_size = 16,
    .expired_buffer = expired_buffer,
    .expired_queue_size = 16,
};
stim_init_group(&group, &config);

stim_init_timer(&timers[0], HEARTBEAT_TICKS, 0);
stim_init_timer(&timers[1], SAMPLE_TICKS, 0);

(void)stim_start_timer(&timers[0], &group); /* non-zero: queue full or invalid argument */
(void)stim_start_timer(&timers[1], &group);
```

* `command_buffer` / `command_queue_size` are mandatory; `expired_buffer` / `expired_queue_size` are required in `STIM_CALLBACK_MODE_DEFERRED` only
* Both sizes must be a power of two in `[STIM_MIN_QUEUE_SIZE, STIM_MAX_QUEUE_SIZE]`. One slot of each ring stays free, so 16 elements hold at most 15 pending commands or events
* `expired_cb` may be a null pointer (`0`), in which case expirations are only counted
* Both buffers are referenced rather than copied and must stay valid for the lifetime of the group
* `stim_tick_t` is the unsigned tick type (`uint32_t` by default) of the timebase, the periods and the expiration times; `STIM_MAX_PERIOD_TICKS` is derived from it, and `stim_tick_diff_t` must be its signed counterpart of the same width
* The period must be in `[1, STIM_MAX_PERIOD_TICKS]`; `stim_init_timer()` clears the timer state, so the period and the user data are passed there
* Start and stop are asynchronous: they only post a command, and the timer really starts or stops when `stim_poll()` processes it
* A running timer must not be copied or moved, because the group keeps a pointer to the node embedded in it, and `stim_init_timer()` must not be called on a timer that is still linked in a group
* `stim_init_group()` and `stim_init_timer()` return 0 on success and -1 when a required argument is NULL, the configuration is invalid or the period is out of range
* `stim_start_timer()` / `stim_stop_timer()` return 0 on success, non-zero when the command queue is full and -1 for a NULL argument; `stim_timebase_inc()`, `stim_dispatch()` and `stim_set_event_count()` return 0 on success and -1 for a NULL argument, while `stim_get_event_count()` returns the current count or -1 for a NULL timer

`stim_tick_t` and `stim_tick_diff_t` are the only width-dependent types: change both together, keeping the same width, to adjust the timebase range.

### 3. Update the timebase, poll and dispatch

```c
/* Called by the 1 ms SysTick interrupt */
void systick_handler(void) {
    (void)stim_timebase_inc(&group);
}

for (;;) {
    (void)stim_poll(&group);        /* applies the commands, checks the expirations */
    (void)stim_dispatch(8, &group); /* deferred mode only */
    /* handle heartbeat_flag and sample_flag here */
}
```

Call `stim_timebase_inc()` at a fixed rate for every group: one tick of the timebase is the resolution of every period. `stim_poll()` either calls the expiration callback (`STIM_CALLBACK_MODE_IMMEDIATE`) or queues the events (`STIM_CALLBACK_MODE_DEFERRED`), and returns the number of events dropped because the expired-event queue was full, or -1 when `group` is NULL. Keep an immediate callback short, because it runs inside `stim_poll()`. Within a group, `stim_poll()` and `stim_dispatch()` each accept a single execution context, `stim_poll()` must not be called from a callback, and the interval between two `stim_poll()` calls must not exceed `STIM_MAX_PERIOD_TICKS` ticks.

### 4. Complete example

```c
#include "simpletimer.h"

#define TIMER_NUM       2
#define HEARTBEAT_TICKS 1000 /* 1 s with a 1 ms timebase */
#define SAMPLE_TICKS    100  /* 100 ms */

static stim_t timers[TIMER_NUM];
static stim_group_t group;
static stim_message_t command_buffer[16];
static stim_message_t expired_buffer[16];

/* Set by the callback, handled by the main loop */
static volatile uint8_t heartbeat_flag;
static volatile uint8_t sample_flag;

static void timer_expired_cb(stim_t *timer) {
    if (timer == &timers[0])
        heartbeat_flag = 1;
    else
        sample_flag = 1;
}

/* Called by the 1 ms SysTick interrupt */
void systick_handler(void) {
    (void)stim_timebase_inc(&group);
}

int main(void) {
    stim_group_config_t config = {
        .expired_cb = timer_expired_cb,
        .callback_mode = STIM_CALLBACK_MODE_DEFERRED,
        .command_buffer = command_buffer,
        .command_queue_size = 16,
        .expired_buffer = expired_buffer,
        .expired_queue_size = 16,
    };
    if (stim_init_group(&group, &config) != 0)
        return -1;

    if (stim_init_timer(&timers[0], HEARTBEAT_TICKS, 0) != 0)
        return -1;
    if (stim_init_timer(&timers[1], SAMPLE_TICKS, 0) != 0)
        return -1;

    (void)stim_start_timer(&timers[0], &group);
    (void)stim_start_timer(&timers[1], &group);

    for (;;) {
        (void)stim_poll(&group);
        (void)stim_dispatch(8, &group);
        /* handle heartbeat_flag and sample_flag here */
    }
}
```
