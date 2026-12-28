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

* Periodic timers with a shared timebase and callback per group
* Asynchronous start and stop through a command queue
* Catch-up after late polls and support for tick wraparound
* Immediate callbacks, deferred delivery or counting only
* C99 with no OS dependency or dynamic allocation

## Usage

### Quick start

Compile [simpletimer.c](simpletimer.c), include [simpletimer.h](simpletimer.h) and implement the two `extern` functions below. The example uses a 1 ms tick and toggles an LED every 500 ms.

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

### Commands and timing

Call `stim_timebase_inc()` once per tick. `stim_start_timer()` and `stim_stop_timer()` queue commands. **Each `stim_poll()` captures the tick and the command queue write index in one critical section.** It applies commands already in the queue in FIFO order before checking deadlines. Later commands wait for the next poll.

Using the LED example's 500-tick period, suppose 1600 ticks elapse between the first two polls.

| Tick | Call | Result |
| ---: | --- | --- |
| 0 | `stim_start_timer()` | The start command is queued |
| 0 | `stim_poll()` | The timer starts. Its first deadline is tick 500 |
| 1600 | `stim_poll()` | Expirations at 500, 1000 and 1500 are queued. The next deadline is 2000 |
| 1600 | `stim_dispatch(8, &group)` | Three callbacks toggle the LED in quick succession |

Starting a running timer keeps its deadline. A stop skips unprocessed expirations and leaves queued notifications intact. A stop from an immediate callback takes effect on the next poll.

Set the period to 1 through `STIM_MAX_PERIOD_TICKS` ticks. While timers run, keep successive polls within that limit for correct timing across tick wraparound.

### Callbacks and queues

* `STIM_CALLBACK_MODE_IMMEDIATE` runs `expired_cb` in `stim_poll()` for each expiration.
* `STIM_CALLBACK_MODE_DEFERRED` queues timer pointers. `stim_dispatch(n, &group)` delivers up to `n` callbacks in FIFO order. Each callback sees the timer's current state.
* With `expired_cb` set to `NULL`, a poll counts all elapsed periods in one update per due timer.

Both modes require a command queue. Deferred mode also requires a separate expiration queue, even when `expired_cb` is `NULL`. Set each buffer length to a power of two from 2 to 256 elements. One slot stays free.

If the command queue is full, start and stop requests return 1. A full expiration queue drops new notifications. `stim_poll()` returns the number dropped or -1 for a null group.

The count includes dropped notifications and saturates at `STIM_MAX_EVENT_COUNT` (65535). Starting or stopping preserves it. Use `stim_get_event_count()` to read it, `stim_set_event_count()` to set it or `stim_take_event_count()` to read and clear it in one critical section.

Use each timer with one group at a time. Keep timer and group addresses fixed and the buffers and user data valid. Before reusing a timer, block new requests, poll to apply the stop, drain pending notifications and wait for callbacks to finish.

## Porting

The default hooks in [simpletimer_port.h](simpletimer_port.h) suffice for serial calls. Use one non-reentrant poller and one non-reentrant dispatcher per group. Never call `stim_poll()` from a callback.

For concurrent calls, including ticks from an interrupt, provide suitable critical sections. You can select a custom port with `-DSTIM_PORT_HEADER='"my_port.h"'` when compiling both the library and the application.

Use the same lock for timebase updates, queue writes, poll snapshots and event count accesses. Consumers dequeue without the lock. Ensure atomic index access, compiler and hardware ordering, and shared memory visibility.

On a single-core Cortex-M, use the following if PRIMASK masks all participating interrupts, index accesses are atomic and CMSIS `__DMB()` provides the required ordering.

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
