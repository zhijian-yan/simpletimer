// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

#include "simpletimer.h"
#include <stddef.h>
#include <string.h>

#define STIM_STATE_STOPPED 0
#define STIM_STATE_RUNNING 1

#define STIM_COMMAND_STOP  0
#define STIM_COMMAND_START 1

#define stim_check_param(param) \
    do {                        \
        if ((param) == 0)       \
            return -1;          \
    } while (0)

#define stim_container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

static inline int stim_period_valid(stim_tick_t period_ticks) {
    return period_ticks > 0 && period_ticks <= STIM_MAX_PERIOD_TICKS;
}

static inline int stim_queue_size_valid(uint16_t size) {
    return size >= STIM_MIN_QUEUE_SIZE && size <= STIM_MAX_QUEUE_SIZE &&
           (size & (size - 1)) == 0;
}

int stim_timebase_inc(stim_group_t *group) {
    stim_check_param(group);
    stim_lock_state_t lock_state = stim_lock();
    group->timebase_ticks += 1;
    stim_unlock(lock_state);
    return 0;
}

static int stim_queue_send(stim_queue_t *queue, const stim_message_t *message) {
    stim_lock_state_t lock_state = stim_lock();
    uint8_t w = queue->write_index;
    uint8_t next = (w + 1) & queue->capacity;
    if (next == queue->read_index) {
        stim_unlock(lock_state);
        return 1;
    }
    STIM_ACQUIRE();
    queue->buffer[w] = *message;
    STIM_RELEASE();
    queue->write_index = next;
    stim_unlock(lock_state);
    return 0;
}

static int stim_queue_receive(stim_queue_t *queue, stim_message_t *message) {
    uint8_t r = queue->read_index;
    if (r == queue->write_index)
        return 1;
    STIM_ACQUIRE();
    *message = queue->buffer[r];
    STIM_RELEASE();
    queue->read_index = (r + 1) & queue->capacity;
    return 0;
}

static inline stim_tick_diff_t stim_deadline_offset(struct stim_node *node,
                                                    stim_tick_t now) {
    const stim_t *timer = stim_container_of(node, stim_t, node);
    return (stim_tick_diff_t)(timer->expire_ticks - now);
}

static void stim_list_add(stim_t *timer, struct stim_node *head,
                          stim_tick_t now) {
    struct stim_node *node = &timer->node;
    if (node->next != node)
        return;
    struct stim_node *pos = head;
    struct stim_node *tail = head->prev;
    stim_tick_diff_t offset = stim_deadline_offset(node, now);
    if (tail != head && offset < stim_deadline_offset(tail, now)) {
        for (pos = head->next; pos != tail; pos = pos->next) {
            if (offset < stim_deadline_offset(pos, now))
                break;
        }
    }
    node->next = pos;
    node->prev = pos->prev;
    pos->prev->next = node;
    pos->prev = node;
}

static void stim_list_del(stim_t *timer) {
    struct stim_node *node = &timer->node;
    if (node->next == node)
        return;
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->next = node;
    node->prev = node;
}

int stim_init_timer(stim_t *timer, stim_tick_t period_ticks, void *user_data) {
    stim_check_param(timer);
    stim_check_param(stim_period_valid(period_ticks));
    memset(timer, 0, sizeof(stim_t));
    timer->period_ticks = period_ticks;
    timer->user_data = user_data;
    timer->state = STIM_STATE_STOPPED;
    timer->node.next = &timer->node;
    timer->node.prev = &timer->node;
    return 0;
}

int stim_init_group(stim_group_t *group, const stim_group_config_t *config) {
    stim_check_param(group);
    stim_check_param(config);
    stim_check_param(config->callback_mode == STIM_CALLBACK_MODE_IMMEDIATE ||
                     config->callback_mode == STIM_CALLBACK_MODE_DEFERRED);
    stim_check_param(config->command_queue_buffer);
    stim_check_param(stim_queue_size_valid(config->command_queue_size));
    if (config->callback_mode == STIM_CALLBACK_MODE_DEFERRED) {
        stim_check_param(config->expired_queue_buffer);
        stim_check_param(config->expired_queue_buffer !=
                         config->command_queue_buffer);
        stim_check_param(stim_queue_size_valid(config->expired_queue_size));
    }
    memset(group, 0, sizeof(stim_group_t));
    group->expired_cb = config->expired_cb;
    group->callback_mode = config->callback_mode;
    group->command_queue.buffer = config->command_queue_buffer;
    group->command_queue.capacity = (uint8_t)(config->command_queue_size - 1);
    if (config->callback_mode == STIM_CALLBACK_MODE_DEFERRED) {
        group->expired_queue.buffer = config->expired_queue_buffer;
        group->expired_queue.capacity =
            (uint8_t)(config->expired_queue_size - 1);
    }
    group->head.next = &group->head;
    group->head.prev = &group->head;
    return 0;
}

int stim_start_timer(stim_t *timer, stim_group_t *group) {
    stim_check_param(timer);
    stim_check_param(group);
    stim_message_t message;
    message.timer = timer;
    message.command = STIM_COMMAND_START;
    return stim_queue_send(&group->command_queue, &message);
}

int stim_stop_timer(stim_t *timer, stim_group_t *group) {
    stim_check_param(timer);
    stim_check_param(group);
    stim_message_t message;
    message.timer = timer;
    message.command = STIM_COMMAND_STOP;
    return stim_queue_send(&group->command_queue, &message);
}

static void stim_process_commands(stim_tick_t now, uint8_t command_end,
                                  stim_group_t *group) {
    stim_queue_t *queue = &group->command_queue;
    stim_message_t message;
    while (queue->read_index != command_end &&
           !stim_queue_receive(queue, &message)) {
        if (message.command == STIM_COMMAND_START &&
            message.timer->state == STIM_STATE_STOPPED) {
            message.timer->state = STIM_STATE_RUNNING;
            message.timer->expire_ticks = message.timer->period_ticks + now;
            stim_list_add(message.timer, &group->head, now);
        } else if (message.command == STIM_COMMAND_STOP &&
                   message.timer->state == STIM_STATE_RUNNING) {
            message.timer->state = STIM_STATE_STOPPED;
            stim_list_del(message.timer);
        }
    }
}

int stim_poll(stim_group_t *group) {
    stim_check_param(group);
    int ret = 0;
    stim_message_t message = {0};
    stim_lock_state_t lock_state = stim_lock();
    stim_tick_t now = group->timebase_ticks;
    uint8_t command_end = group->command_queue.write_index;
    stim_unlock(lock_state);
    stim_process_commands(now, command_end, group);
    while (group->head.next != &group->head) {
        stim_t *timer = stim_container_of(group->head.next, stim_t, node);
        if ((stim_tick_diff_t)(timer->expire_ticks - now) <= 0) {
            stim_list_del(timer);
            stim_tick_t count = 1;
            // batch expirations only when no callback is configured
            if (!group->expired_cb) {
                stim_tick_t elapsed = now - timer->expire_ticks;
                if (elapsed >= timer->period_ticks)
                    count += elapsed / timer->period_ticks;
            }
            timer->expire_ticks += timer->period_ticks * count;
            stim_lock_state_t lock_state = stim_lock();
            uint16_t current_count = timer->event_count;
            if (count >= (uint16_t)(STIM_MAX_EVENT_COUNT - current_count))
                timer->event_count = STIM_MAX_EVENT_COUNT;
            else
                timer->event_count = (uint16_t)(current_count + count);
            stim_unlock(lock_state);
            stim_list_add(timer, &group->head, now);
            if (group->expired_cb) {
                if (group->callback_mode == STIM_CALLBACK_MODE_IMMEDIATE) {
                    group->expired_cb(timer);
                } else {
                    message.timer = timer;
                    ret += stim_queue_send(&group->expired_queue, &message);
                }
            }
        } else
            break;
    }
    return ret;
}

int stim_dispatch(uint8_t max_event_count, stim_group_t *group) {
    stim_check_param(group);
    stim_message_t message;
    while (max_event_count > 0 &&
           !stim_queue_receive(&group->expired_queue, &message)) {
        max_event_count -= 1;
        group->expired_cb(message.timer);
    }
    return 0;
}

int stim_set_event_count(stim_t *timer, uint16_t event_count) {
    stim_check_param(timer);
    stim_lock_state_t lock_state = stim_lock();
    timer->event_count = event_count;
    stim_unlock(lock_state);
    return 0;
}

int32_t stim_get_event_count(const stim_t *timer) {
    stim_check_param(timer);
    stim_lock_state_t lock_state = stim_lock();
    uint16_t event_count = timer->event_count;
    stim_unlock(lock_state);
    return (int32_t)event_count;
}

int32_t stim_take_event_count(stim_t *timer) {
    stim_check_param(timer);
    stim_lock_state_t lock_state = stim_lock();
    uint16_t event_count = timer->event_count;
    timer->event_count = 0;
    stim_unlock(lock_state);
    return (int32_t)event_count;
}
