#define DT_DRV_COMPAT zmk_behavior_random_jiggler

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/random/random.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/hid.h>
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <dt-bindings/zmk/keys.h>

#define STEP_INTERVAL_MS 12

enum jiggler_state {
    STATE_IDLE,
    STATE_MOVE_ARC,
    STATE_MICRO_ADJUST,
    STATE_SCROLL,
    STATE_KEY_RELEASE
};

struct behavior_jiggler_config {
    uint32_t min_delay_ms;
    uint32_t max_delay_ms;
    int32_t max_delta;
};

struct behavior_jiggler_data {
    const struct device *dev;
    struct k_work_delayable work;
    bool active;
    enum jiggler_state state;

    // Параметры дуги Безье
    int32_t p1_x;
    int32_t p1_y;
    int32_t p2_x;
    int32_t p2_y;
    int32_t last_x;
    int32_t last_y;
    uint32_t total_steps;
    uint32_t current_step;

    // Параметры прокрутки колеса
    int32_t scroll_dir;
    uint32_t scroll_steps_left;

    // Флаг для игнорирования собственных нажатий Shift при авто-стопе
    bool self_key_action;
};

static struct behavior_jiggler_data *active_jiggler_instance = NULL;

static int32_t rand_range(int32_t min, int32_t max) {
    if (min >= max) return min;
    uint32_t span = (uint32_t)(max - min + 1);
    return min + (int32_t)(sys_rand32_get() % span);
}

static void start_bezier_arc(struct behavior_jiggler_data *data, int32_t max_d, uint32_t min_s, uint32_t max_s) {
    data->p2_x = rand_range(-max_d, max_d);
    data->p2_y = rand_range(-max_d, max_d);

    if (data->p2_x == 0 && data->p2_y == 0) {
        data->p2_x = 12;
    }

    data->p1_x = (data->p2_x / 2) + rand_range(-max_d, max_d);
    data->p1_y = (data->p2_y / 2) + rand_range(-max_d, max_d);

    data->last_x = 0;
    data->last_y = 0;
    data->current_step = 0;
    data->total_steps = (uint32_t)rand_range(min_s, max_s);
}

static uint32_t get_next_pause_ms(const struct behavior_jiggler_config *cfg) {
    // В 20% случаев имитируем паузу «чтения» (12–35 секунд)
    if (rand_range(1, 100) <= 20) {
        return (uint32_t)rand_range(12000, 35000);
    }
    return (uint32_t)rand_range(cfg->min_delay_ms, cfg->max_delay_ms);
}

static void jiggler_work_handler(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct behavior_jiggler_data *data =
        CONTAINER_OF(dwork, struct behavior_jiggler_data, work);

    if (!data->active) return;

    const struct behavior_jiggler_config *cfg = data->dev->config;

    // 1. Завершение нажатия клавиши Left Shift
    if (data->state == STATE_KEY_RELEASE) {
        data->self_key_action = true;
        zmk_hid_keyboard_release(LEFT_SHIFT);
        zmk_endpoints_send_report(HID_USAGE_KEY);
        data->self_key_action = false;

        data->state = STATE_IDLE;
        k_work_schedule(&data->work, K_MSEC(get_next_pause_ms(cfg)));
        return;
    }

    // 2. Плавная серия тиков прокрутки колеса
    if (data->state == STATE_SCROLL) {
        if (data->scroll_steps_left > 0) {
            input_report_rel(data->dev, INPUT_REL_WHEEL, data->scroll_dir, true, K_NO_WAIT);
            data->scroll_steps_left--;
            k_work_schedule(&data->work, K_MSEC(rand_range(60, 140)));
            return;
        }
        data->state = STATE_IDLE;
        k_work_schedule(&data->work, K_MSEC(get_next_pause_ms(cfg)));
        return;
    }

    // 3. Выбор нового случайного действия в состоянии покоя
    if (data->state == STATE_IDLE) {
        int32_t roll = rand_range(1, 100);

        if (roll <= 60) {
            // 60%: плавное движение по дуге Безье
            data->state = STATE_MOVE_ARC;
            start_bezier_arc(data, cfg->max_delta, 20, 48);
        } else if (roll <= 85) {
            // 25%: прокрутка колеса мыши вверх или вниз (2–5 тиков)
            data->state = STATE_SCROLL;
            data->scroll_dir = (rand_range(0, 1) == 0) ? -1 : 1;
            data->scroll_steps_left = (uint32_t)rand_range(2, 5);
            k_work_schedule(&data->work, K_NO_WAIT);
            return;
        } else {
            // 15%: безопасное нажатие и отпускание Left Shift
            data->self_key_action = true;
            zmk_hid_keyboard_press(LEFT_SHIFT);
            zmk_endpoints_send_report(HID_USAGE_KEY);
            data->self_key_action = false;

            data->state = STATE_KEY_RELEASE;
            k_work_schedule(&data->work, K_MSEC(rand_range(45, 95)));
            return;
        }
    }

    // 4. Отрисовка шага дуги Безье или микро-подводки
    if (data->state == STATE_MOVE_ARC || data->state == STATE_MICRO_ADJUST) {
        data->current_step++;

        int64_t t_raw = ((int64_t)data->current_step * 1024) / (int64_t)data->total_steps;
        int64_t t = (t_raw * t_raw * (3 * 1024 - 2 * t_raw)) / (1024 * 1024);
        int64_t inv_t = 1024 - t;

        int64_t w1 = 2 * inv_t * t;
        int64_t w2 = t * t;

        int32_t target_x = (int32_t)((w1 * data->p1_x + w2 * data->p2_x) / (1024 * 1024));
        int32_t target_y = (int32_t)((w1 * data->p1_y + w2 * data->p2_y) / (1024 * 1024));

        int32_t dx = target_x - data->last_x;
        int32_t dy = target_y - data->last_y;

        data->last_x = target_x;
        data->last_y = target_y;

        if (dx != 0 || dy != 0) {
            input_report_rel(data->dev, INPUT_REL_X, dx, false, K_NO_WAIT);
            input_report_rel(data->dev, INPUT_REL_Y, dy, true, K_NO_WAIT);
        }

        if (data->current_step < data->total_steps) {
            k_work_schedule(&data->work, K_MSEC(STEP_INTERVAL_MS));
        } else {
            // После основной дуги в 40% случаев делаем короткую микро-подводку (3–8 пикс)
            if (data->state == STATE_MOVE_ARC && rand_range(1, 100) <= 40) {
                data->state = STATE_MICRO_ADJUST;
                start_bezier_arc(data, 8, 8, 15);
                k_work_schedule(&data->work, K_MSEC(rand_range(140, 280)));
            } else {
                data->state = STATE_IDLE;
                k_work_schedule(&data->work, K_MSEC(get_next_pause_ms(cfg)));
            }
        }
    }
}

// Слушатель нажатий клавиш: автоматически отключает джигглер, если вы начали печатать
static int jiggler_keycode_listener(const zmk_event_t *eh) {
    struct behavior_jiggler_data *data = active_jiggler_instance;
    if (!data || !data->active || data->self_key_action) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    const struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);
    if (ev && ev->state) {
        // Игнорируем F4 и F5, которыми включается/выключается само комбо
        if (ev->keycode == F4 || ev->keycode == F5) {
            return ZMK_EV_EVENT_BUBBLE;
        }

        data->active = false;
        data->state = STATE_IDLE;
        k_work_cancel_delayable(&data->work);
    }

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(random_jiggler_auto_stop, jiggler_keycode_listener);
ZMK_SUBSCRIPTION(random_jiggler_auto_stop, zmk_keycode_state_changed);

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    struct behavior_jiggler_data *data = dev->data;

    data->active = !data->active;

    if (data->active) {
        data->state = STATE_IDLE;
        k_work_schedule(&data->work, K_NO_WAIT);
    } else {
        if (data->state == STATE_KEY_RELEASE) {
            data->self_key_action = true;
            zmk_hid_keyboard_release(LEFT_SHIFT);
            zmk_endpoints_send_report(HID_USAGE_KEY);
            data->self_key_action = false;
        }
        data->state = STATE_IDLE;
        k_work_cancel_delayable(&data->work);
    }

    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api behavior_jiggler_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
};

static int behavior_jiggler_init(const struct device *dev) {
    struct behavior_jiggler_data *data = dev->data;
    data->dev = dev;
    data->active = false;
    data->state = STATE_IDLE;
    data->self_key_action = false;
    active_jiggler_instance = data;
    k_work_init_delayable(&data->work, jiggler_work_handler);
    return 0;
}

#define JIGGLER_INST(n)                                                        \
    static struct behavior_jiggler_data behavior_jiggler_data_##n;             \
    static const struct behavior_jiggler_config behavior_jiggler_config_##n = {\
        .min_delay_ms = DT_INST_PROP(n, min_delay_ms),                         \
        .max_delay_ms = DT_INST_PROP(n, max_delay_ms),                         \
        .max_delta = DT_INST_PROP(n, max_delta),                               \
    };                                                                         \
    BEHAVIOR_DT_INST_DEFINE(n, behavior_jiggler_init, NULL,                    \
                            &behavior_jiggler_data_##n,                        \
                            &behavior_jiggler_config_##n,                      \
                            POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,  \
                            &behavior_jiggler_driver_api);

DT_INST_FOREACH_STATUS_OKAY(JIGGLER_INST)
