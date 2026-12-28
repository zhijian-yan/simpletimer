<h1 align="center">SimpleTimer</h1>

<p align="center"><a href="README.md">English</a> | <a href="README_zh.md">简体中文</a></p>

<p align="center"><em>轻量级嵌入式软件定时器</em></p>

<p align="center">
<a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/license-MIT-blue.svg?style=flat-square"></a>
<img alt="Language" src="https://img.shields.io/badge/language-C99-blue.svg?style=flat-square">
<img alt="Dependencies" src="https://img.shields.io/badge/dependencies-none-brightgreen.svg?style=flat-square">
<img alt="Dynamic memory" src="https://img.shields.io/badge/dynamic_memory-none-brightgreen.svg?style=flat-square">
<img alt="Platform" src="https://img.shields.io/badge/platform-bare--metal_%7C_RTOS-lightgrey.svg?style=flat-square">
</p>

## 特性

* 同组周期定时器共享时基和回调
* 通过命令队列异步启动和停止定时器
* 支持时基回绕，轮询延迟时自动补算到期次数
* 支持立即回调、延迟分发或仅计数
* 使用 C99，无需操作系统或动态内存分配

## 使用方法

### 快速上手

将 [simpletimer.c](simpletimer.c) 加入构建，包含 [simpletimer.h](simpletimer.h)，并实现下方两个 `extern` 函数。示例每 1 ms 推进一次时基，每 500 ms 翻转一次 LED。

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

### 启停与时序

每个 tick 调用一次 `stim_timebase_inc()`。`stim_start_timer()` 和 `stim_stop_timer()` 只投递命令。**每次 `stim_poll()` 在同一临界区内读取时基和命令队列的写索引。** 本轮先按入队顺序处理快照中的命令，再检查到期时间。快照后入队的命令留到下一轮。

沿用示例中的 500 tick 周期，假设第一次轮询后连续推进 1600 个 tick 才再次轮询。

| 时基 | 调用 | 结果 |
| ---: | --- | --- |
| 0 | `stim_start_timer()` | 启动命令入队 |
| 0 | `stim_poll()` | 定时器启动，首次到期时间为 500 |
| 1600 | `stim_poll()` | 补算 500、1000、1500 三次到期并投递通知，下次到期时间为 2000 |
| 1600 | `stim_dispatch(8, &group)` | 连续执行三次回调，LED 翻转三次 |

重复启动不会重置到期时间。停止生效后，尚未处理的到期事件会被跳过，已入队的通知仍可分发。立即回调中提交的停止命令到下一轮才生效。

定时器周期为 1 到 `STIM_MAX_PERIOD_TICKS` 个 tick。运行期间相邻两次轮询的间隔也不能超过该上限，以便在时基回绕时正确判断到期时间。

### 回调与队列

* `STIM_CALLBACK_MODE_IMMEDIATE` 在 `stim_poll()` 中每到期一次就调用一次 `expired_cb`。
* `STIM_CALLBACK_MODE_DEFERRED` 将定时器指针入队。`stim_dispatch(n, &group)` 按入队顺序最多分发 `n` 条通知，回调读取的是定时器的当前状态。
* `expired_cb` 设为 `NULL` 时仅计数。每轮对同一定时器的多次到期只更新一次计数。

两种模式都需要命令队列。延迟模式下，即使 `expired_cb` 为 `NULL`，也须提供独立的到期队列。每个缓冲区的元素个数须为 2 到 256 之间的 2 的幂，队列保留一个空位。

命令队列满时，启停接口返回 1。到期队列满时丢弃新通知。`stim_poll()` 返回本轮丢弃的通知数，组指针为空时返回 -1。

通知丢失也会计数。计数达到 `STIM_MAX_EVENT_COUNT`（65535）后保持饱和，启停不会清零。`stim_get_event_count()` 读取计数，`stim_set_event_count()` 设置计数，`stim_take_event_count()` 在同一临界区内读取并清零。

同一定时器一次只能用于一个组。定时器和组的地址须保持不变，队列缓冲区和用户数据须保持有效。复用定时器前，先阻止新请求，轮询使停止命令生效，再分发剩余通知并等待回调结束。

## 移植

串行调用时，可直接使用 [simpletimer_port.h](simpletimer_port.h) 的默认钩子。每组只允许一个轮询者和一个分发者，各自不可重入。不要在回调中调用 `stim_poll()`。

由中断推进时基或并发调用接口时，须实现适用于相应环境的临界区。编译库和应用时均可通过 `-DSTIM_PORT_HEADER='"my_port.h"'` 指定自定义钩子。

时基更新、队列写入、轮询快照和计数读写须共用同一把锁。出队不加锁，须保证索引访问的原子性、编译器和处理器的访问顺序以及共享数据的可见性。

单核 Cortex-M 上，若 PRIMASK 能屏蔽所有参与的中断、索引访问具有原子性，且 CMSIS 的 `__DMB()` 满足访问顺序要求，可使用以下定义。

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
