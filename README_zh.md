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

* 同组周期定时器共享时基、到期回调和队列
* 用有序双向链表管理运行中的定时器，检查最早到期时间只需 O(1)
* 在规定的周期和轮询间隔内支持时基回绕
* 通过命令队列异步启动和停止定时器
* 轮询延迟时，仅计数模式批量补算，启用回调时逐次处理到期事件
* 支持立即回调和延迟回调，每个定时器独立维护到期计数，达到上限后保持饱和
* 队列缓冲区由应用提供，轮询时返回因队满丢弃的到期通知数
* 使用 C99，无需操作系统或动态分配内存

## 使用方法

### 快速上手

将 [simpletimer.c](simpletimer.c) 加入构建，包含 [simpletimer.h](simpletimer.h)。下面的主循环使用 1 ms 时基，每 500 个 tick 到期一次。应用提供 `wait_for_1ms_tick()` 等待下一个固定节拍，提供 `led_toggle()` 翻转 LED。所有操作串行执行，可使用默认移植钩子。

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

第一次 `stim_poll()` 让启动命令立即在时基 0 生效。之后每个节拍先推进时基，再轮询，最后最多分发 8 条通知。LED 在分发时翻转，若通知积压，可能连续翻转多次。示例将命令或通知丢失视为错误。

### 启停何时生效

`stim_timebase_inc()` 只将指定组的时基加 1。`stim_start_timer()` 和 `stim_stop_timer()` 只投递命令。**每次 `stim_poll()` 在同一临界区内读取时基和命令队列的写索引。** 本轮按入队顺序处理快照时已入队的命令，再用快照中的时基检查到期时间。

快照后入队的命令留到下一轮，即使本轮仍在处理命令。这样每轮最多处理 `command_queue_size - 1` 条命令，新提交的启动命令也不会从本轮较早的时基开始计时。

以周期为 3 个 tick 的定时器为例。假设已设置延迟回调，队列空间充足，期间尚未调用 `stim_dispatch()`。

| 时基 | 操作 | 结果 |
| ---: | --- | --- |
| 4 | 调用 `stim_start_timer()` | 命令入队，定时器尚未启动 |
| 10 | 调用 `stim_poll()` | 启动生效，首次到期时间为 13 |
| 20 | 再次调用 `stim_poll()` | 补算 13、16、19 三次到期，下一次为 22 |
| 21 | 提交停止命令并调用 `stim_poll()` | 定时器停止，已入队的三条通知仍可分发 |

* **重复启停**按命令处理时的状态判断。运行中再启动不会重置到期时间，已停止时再停止也无影响。要重新计时，可依次投递停止和启动命令，并检查两次入队结果。若轮询快照恰好落在两次入队之间，本轮停止，下一轮才重新启动。
* **停止与补算**取决于停止命令何时入队。若在上表时基 20 的快照前入队，本轮会跳过三次尚未处理的到期。若在快照后入队，即使此时还没开始检查到期时间，本轮仍会处理三次到期。立即回调中提交的停止命令同样要到下一轮才生效。
* **补算**沿用原定的到期时间。若 `expired_cb == NULL`，`stim_poll()` 对每个已到期的定时器只更新一次。上例若改为仅计数，在时基 20 轮询时会一次补算 3 次到期，并将下次到期时间推进到 22。启用回调时仍逐次处理到期事件。应保持回调简短，并确保单次轮询丢弃的通知总数不超过 `INT_MAX`。
* **链表操作**的开销取决于插入位置。检查最早到期时间为 O(1)，插入或重新排序最坏为 O(n)。

`period_ticks` 的有效范围为 1 到 `STIM_MAX_PERIOD_TICKS`。运行期间相邻两次轮询的时基差也应不超过该上限，才能在时基回绕时正确比较到期时间。使用默认的 `uint32_t` 时基时，最大周期为 2,147,483,647 个 tick。调整 `stim_tick_t` 位宽时，`stim_tick_diff_t` 必须为同宽的有符号类型，并确认目标编译器能将回绕后的差值转换成预期的有符号值。

### 回调、计数与队列

| 模式 | 到期处理 | 必需的队列 |
| --- | --- | --- |
| `STIM_CALLBACK_MODE_IMMEDIATE` | 在 `stim_poll()` 内调用 `expired_cb` | 命令队列 |
| `STIM_CALLBACK_MODE_DEFERRED` | 将定时器指针入队，由 `stim_dispatch()` 按顺序调用 `expired_cb` | 命令队列和到期队列 |

将 `expired_cb` 设为 `NULL` 可只计数，不投递通知。此时选立即模式可省去到期队列。**延迟模式始终要求有效的到期队列**，即使回调为空。

* `stim_init_group()` 接受 `const stim_group_config_t` 配置。`callback_mode` 为 0 时选择延迟模式。立即模式忽略 `expired_queue_buffer` 和 `expired_queue_size`，使用指定初始化器时可以省略这两个字段。
* 两种模式都需要 `command_queue_buffer`。延迟模式还需提供与其不重叠的 `expired_queue_buffer`。队列长度按 `stim_message_t` 数组的元素个数计算，必须是 2 到 256 之间的 2 的幂。环形队列保留一个空位，16 个元素最多存 15 条消息。命令队列满时新命令未入队，到期队列满时丢弃新通知。
* 即使没有回调或通知丢失，`stim_poll()` 也会累计到期次数。累加前先检查 `event_count` 距上限还有多少余量，达到 `STIM_MAX_EVENT_COUNT`（65535）后保持饱和，不会回绕。启停不会清零。计数饱和后，到期时间仍按原计划推进，通知仍按配置逐次处理。超出上限的次数不会留到下次读取。
* `stim_get_event_count()` 只读取计数，`stim_set_event_count()` 将计数设为指定值。需要读取并清零时，使用 `stim_take_event_count()`。它在同一临界区内完成这两步，正确配置移植锁后可避免丢失两步之间的新增计数。设置或清零计数不会改变到期时间或已入队的通知。

### 返回值速查

| 接口 | 返回值 |
| --- | --- |
| `stim_init_group` | 成功返回 0。组或配置为空、回调模式无效、缺少必需的缓冲区、必需的队列长度无效，或延迟模式下两个缓冲区的起始地址相同时返回 -1 |
| `stim_init_timer` | 成功返回 0。定时器为空或周期越界时返回 -1，`user_data` 可为空 |
| `stim_start_timer`、`stim_stop_timer` | 0 表示命令已入队，1 表示队满未入队，-1 表示定时器或组为空 |
| `stim_poll` | 返回本轮丢弃的到期通知数，立即模式或无回调时为 0。组为空返回 -1 |
| `stim_dispatch` | 最多处理 `max_event_count` 条通知，传 0 不处理。组为空返回 -1，其余情况返回 0 |
| `stim_timebase_inc`、`stim_set_event_count` | 成功返回 0，组或定时器指针为空返回 -1 |
| `stim_get_event_count` | 以 `int32_t` 返回当前计数（0 到 65535），定时器指针为空时返回 -1 |
| `stim_take_event_count` | 以 `int32_t` 返回清零前的计数（0 到 65535），定时器指针为空时返回 -1 |

### 对象何时可以复用

初始化失败时，定时器或分组保持原样。初始化成功后，`stim_t` 的链表节点和 `stim_group_t` 的链表头都会指向自身。即使定时器已停止或分组为空，也要保持对象地址不变。配置对象在初始化后即可销毁，队列缓冲区需在分组使用期间保持有效。库不检查定时器归属，同一定时器一次只能用于一个组。

延迟通知只保存定时器指针。回调收到的是当前对象，届时它可能已停止或再次到期。可通过指针或 `timer->user_data` 区分多个定时器。

释放、重新初始化或换组前，先阻止新的命令，确认需要的停止命令成功入队并已由 `stim_poll()` 处理，再分发所有仍引用该定时器的通知，等待相关回调结束。`user_data` 指向的数据也要保留到最后一次使用结束。重新初始化分组前应先停止组内定时器，重置组头不会逐个解除链表链接。

## 移植

### 并发要求

每组只允许一个轮询者和一个分发者，各自不可重入。不要在回调中调用 `stim_poll()`。

若改由中断推进时基，即使队列仅在主循环中使用，中断和轮询仍会访问同一时基。先实现中断可用的临界区或由应用串行化这些访问，完成初始化后再启用中断。主循环移除对应的 `stim_timebase_inc()` 调用，保留轮询与分发。

### 平台钩子

[simpletimer_port.h](simpletimer_port.h) 的钩子默认均为空操作。可在编译库和应用时传入 `-DSTIM_PORT_HEADER='"my_port.h"'` 选用自己的头文件。

移植头文件需定义锁状态类型 `stim_lock_state_t`，默认为 `int`。库将 `stim_lock()` 的返回值原样传给配对的 `stim_unlock()`。自定义移植可直接使用平台保存中断状态的原生类型。若旧版移植使用 `int`，只需在自定义头文件中补上 `typedef int stim_lock_state_t;`。

| 钩子 | 职责 |
| --- | --- |
| `stim_lock()`、`stim_unlock(state)` | 保护时基、到期计数与两个队列的写入端，串行化多个命令生产者。解锁时恢复本次加锁前的状态 |
| `STIM_ACQUIRE()` | 读写双方检查对端索引后，再访问槽位 |
| `STIM_RELEASE()` | 生产者写完消息再发布写索引，消费者复制完消息再推进读索引以归还槽位 |

时基更新、命令入队和轮询快照必须使用同一把锁。获取快照后即释放锁，逐条出队时不取锁。若生产者和消费者能并发执行，即使在单核上，也需确认索引读写的原子性、编译器与硬件的访问顺序和共享数据的可见性。仅靠 `volatile` 无法保证线程同步。无法满足这些条件时，由应用串行执行相关操作。

### Cortex-M 裸机示例

以下示例假设单核、参与的中断都受 PRIMASK 屏蔽，且平台保证索引访问的原子性，CMSIS 的 `__DMB()` 能提供所需的访问顺序。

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

### FreeRTOS 示例

若端口提供以下接口，且所有参与的中断都允许调用相应的 FreeRTOS API，可用下面的类型和函数替换裸机示例中的锁状态类型和锁函数。队列屏障仍需按平台配置。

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

请核对端口的中断优先级限制和调度器启动前的临界区行为。仅任务调用时可使用任务级临界区。中断中不能使用任务互斥锁。

### 多核平台

所有访问同一状态的核必须共享同一把锁。若中断也会取自旋锁，应在取锁前屏蔽相关本地中断，释放锁后恢复原状态，避免中断抢占持锁者后等待同一把锁。共享锁只定义一次，避免在头文件的 `static inline` 函数内为每个编译单元创建独立副本。缓存不一致时还需使用非缓存共享内存或显式维护缓存。
