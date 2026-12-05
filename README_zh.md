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

* 分组式管理，组内定时器共享时基、回调与队列
* 有序双向链表调度，最早到期的定时器位于表头
* 到期检查为 O(1)，tick 比较溢出安全
* 定时器落后时按已过周期补齐到期事件
* 启动与停止通过命令队列异步完成，可在中断、任务或主循环中调用
* 支持立即回调与延迟回调
* 每个定时器带到期计数，可原子读写
* 到期事件队列缓冲区由用户提供，队列满时丢弃的事件会被计数并返回
* 到期回调可以省略，此时仅统计到期次数
* 无动态内存分配，不依赖操作系统，C99
* 平台相关的临界区与顺序屏障由钩子层隔离

## 移植

移植 SimpleTimer 时，在 `simpletimer_port.h` 中实现下列四个钩子即可；该文件属于应用，升级库时保留自己的版本

### 平台钩子

| 钩子 | 作用 |
| ---- | ---- |
| `int stim_lock(void)` | 进入临界区，保护共享状态（时基、到期计数、队列生产者侧），返回进入前的状态 |
| `void stim_unlock(int state)` | 退出临界区，恢复 `stim_lock()` 返回的状态 |
| `STIM_ACQUIRE()` | 读取队列索引后、访问该索引发布的表项前的顺序屏障 |
| `STIM_RELEASE()` | 写入发布表项的队列索引前的顺序屏障 |

### 默认实现

库内钩子默认全为空操作：顺序屏障在单核上足够，锁仅在每组只由一个执行上下文使用时足够。时基、队列索引与到期计数都不超过 32 位且自然对齐，访问不会被撕裂。

### 示例：裸机

时基通常由 SysTick 或定时器中断递增，主循环负责轮询，因此锁需要保存并恢复中断屏蔽状态；单核无需顺序屏障。

```c
/* simpletimer_port.h */
#include "cmsis_compiler.h"

static inline int stim_lock(void) {
    int state = __get_PRIMASK();
    __disable_irq();
    return state;
}

static inline void stim_unlock(int stim_lock_state) {
    __set_PRIMASK(stim_lock_state);
}
```

### 示例：RTOS

钩子既在任务中执行，也在中断中执行：`stim_timebase_inc()` 通常在 SysTick 中执行，`stim_poll()` / `stim_dispatch()` 在任务中执行，`stim_start_timer()` / `stim_stop_timer()` 两者皆可。用 `xPortIsInsideInterrupt()`（Cortex-M 端口提供）选择对应的 FreeRTOS 临界区：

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

`taskENTER_CRITICAL_FROM_ISR()` 要求中断优先级数值不小于 `configMAX_SYSCALL_INTERRUPT_PRIORITY`，SysTick 通常满足。若时基也由任务递增且所有钩子都在任务中执行，可改用 `taskENTER_CRITICAL()` / `taskEXIT_CRITICAL()`。互斥锁不能在中断中使用。

定时器应在 `vTaskStartScheduler()` 之后启动；提前启动时，Cortex-M 上的任务级临界区会让中断一直保持屏蔽，直到调度器启动。

单核无需顺序屏障，保持库内默认的 `STIM_ACQUIRE()` / `STIM_RELEASE()` 即可。

### 示例：多核

锁必须由所有核共享，队列需要真正的顺序屏障：`volatile` 不保证顺序，一个核可能先看到索引、后看到表项。取自旋锁前先屏蔽本地中断，否则中断抢占持锁者会死锁。

```c
/* simpletimer_port.h */
#include "cmsis_compiler.h"

/* stim_spinlock 由 SoC 支持代码只定义一次；spin_lock() / spin_unlock() 由 SoC 提供 */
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

`simpletimer_port.h` 每个编译单元展开一次，因此 `stim_spinlock` 必须在全程序只定义一次（SoC 代码或某个 `.c` 文件），头文件里只做 `extern` 声明；每个编译单元一把锁不会互斥。

钩子不会嵌套，非递归自旋锁即可；自旋锁本身需具备 acquire/release 语义，临界区要短。`STIM_ACQUIRE()` / `STIM_RELEASE()` 只保证队列交接的顺序，不能替代锁。缓存不一致时屏障不够：共享数据要放在非缓存内存，或显式维护缓存。

### 注意事项

* 钩子实现需保持无状态：`static inline` 定义对每个编译单元私有，函数内静态变量会变成每个编译单元一份，而不是整个程序一份；若实现允许嵌套，解锁需恢复最外层状态
* `stim_timebase_inc()`、`stim_start_timer()`、`stim_stop_timer()`、`stim_set_event_count()`、`stim_get_event_count()` 与 `stim_poll()` 都会取锁，锁同时串行化命令队列的多个生产者；每个队列的单消费者侧不加锁更新读索引，依赖 `STIM_ACQUIRE()` / `STIM_RELEASE()` 屏障

## 使用方法

### 1. 定义对象与回调

```c
#include "simpletimer.h"

#define LED_TICKS 500 /* 时基为 1ms 时即 500ms */

static stim_t led_timer;
static stim_group_t group;
static stim_message_t command_buffer[16]; /* 启动/停止命令 */
static stim_message_t expired_buffer[16]; /* 到期事件，延迟模式使用 */

extern void led_toggle(void); /* 应用自己的 GPIO 翻转 */

/* 每隔 LED_TICKS 翻转一次 LED */
static void led_expired_cb(stim_t *timer) {
    (void)timer;
    led_toggle();
}
```

回调参数即为到期的定时器；有多个定时器时，可通过指针比较或 `stim_init_timer()` 存入的 `timer->user_data` 区分

### 2. 初始化分组与定时器

```c
stim_group_config_t config = {
    .expired_cb = led_expired_cb,
    .callback_mode = STIM_CALLBACK_MODE_DEFERRED,
    .command_buffer = command_buffer,
    .command_queue_size = 16,
    .expired_buffer = expired_buffer,
    .expired_queue_size = 16,
};
stim_init_group(&group, &config);

stim_init_timer(&led_timer, LED_TICKS, 0);

(void)stim_start_timer(&led_timer, &group); /* 非 0 表示命令队列已满或参数非法 */
```

* `command_buffer` / `command_queue_size` 为必需项；`expired_buffer` / `expired_queue_size` 仅在 `STIM_CALLBACK_MODE_DEFERRED` 模式下需要
* 队列长度必须为 2 的幂且位于 `[STIM_MIN_QUEUE_SIZE, STIM_MAX_QUEUE_SIZE]` 之间，到期事件队列仅在延迟模式下校验；每个环形队列会空出一个槽位，因此 16 个元素最多缓存 15 条命令或事件
* `expired_cb` 可以传空指针（`0`），此时仅统计到期次数
* 两个缓冲区均为引用而非拷贝，其生命周期必须覆盖整个分组
* `stim_tick_t` 是时基、周期与到期时间的无符号 tick 类型（默认 `uint32_t`），`STIM_MAX_PERIOD_TICKS` 由它派生，`stim_tick_diff_t` 必须是同宽度的有符号类型
* 周期必须位于 `[1, STIM_MAX_PERIOD_TICKS]` 之间；`stim_init_timer()` 会清零定时器状态，周期与用户数据在此传入
* 启动与停止均为异步操作：仅向命令队列投递命令，真正的启动或停止发生在 `stim_poll()` 处理该命令时
* 运行中的定时器不可拷贝或移动，因为分组持有其内嵌节点的指针；也不可对仍挂载在分组链表中的定时器调用 `stim_init_timer()`
* 各函数都会校验参数，非法参数返回 -1；成功时返回 0，但 `stim_poll()` 返回丢弃的事件数、`stim_get_event_count()` 返回当前计数。`stim_start_timer()` / `stim_stop_timer()` 在命令队列已满时还会返回非 0

`stim_tick_t` 与 `stim_tick_diff_t` 是仅有的宽度相关类型：需要调整时基范围时，将两者一起修改并保持宽度一致

### 3. 更新时基、轮询与分发

```c
/* 由 1ms 的 SysTick 中断调用 */
void systick_handler(void) {
    (void)stim_timebase_inc(&group);
}

for (;;) {
    (void)stim_poll(&group);        /* 处理命令并检查到期 */
    (void)stim_dispatch(8, &group); /* 执行 led_expired_cb（延迟模式） */
}
```

每个分组都必须以固定频率调用 `stim_timebase_inc()`，时基的一个 tick 即所有周期的分辨率。`stim_poll()` 在立即模式（`STIM_CALLBACK_MODE_IMMEDIATE`）下直接执行到期回调，在延迟模式（`STIM_CALLBACK_MODE_DEFERRED`）下将到期事件入队，其返回值为因到期事件队列已满而丢弃的事件数，`group` 为 NULL 时返回 -1。回调应保持简短：立即模式在 `stim_poll()` 中执行，延迟模式在 `stim_dispatch()` 中执行。同一分组中，`stim_poll()` 与 `stim_dispatch()` 各自只接受一个执行上下文，且不可在回调中调用 `stim_poll()`，两次调用的间隔不得超过 `STIM_MAX_PERIOD_TICKS` 个 tick

### 4. 完整示例

```c
#include "simpletimer.h"

#define LED_TICKS 500 /* 时基为 1ms 时即 500ms */

static stim_t led_timer;
static stim_group_t group;
static stim_message_t command_buffer[16];
static stim_message_t expired_buffer[16];

extern void led_toggle(void); /* 应用自己的 GPIO 翻转 */

/* 每隔 LED_TICKS 翻转一次 LED */
static void led_expired_cb(stim_t *timer) {
    (void)timer;
    led_toggle();
}

/* 由 1ms 的 SysTick 中断调用 */
void systick_handler(void) {
    (void)stim_timebase_inc(&group);
}

int main(void) {
    stim_group_config_t config = {
        .expired_cb = led_expired_cb,
        .callback_mode = STIM_CALLBACK_MODE_DEFERRED,
        .command_buffer = command_buffer,
        .command_queue_size = 16,
        .expired_buffer = expired_buffer,
        .expired_queue_size = 16,
    };
    if (stim_init_group(&group, &config) != 0)
        return -1;

    if (stim_init_timer(&led_timer, LED_TICKS, 0) != 0)
        return -1;

    (void)stim_start_timer(&led_timer, &group);

    for (;;) {
        (void)stim_poll(&group);
        (void)stim_dispatch(8, &group);
    }
}
```
