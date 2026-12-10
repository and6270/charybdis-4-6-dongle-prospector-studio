#define DT_DRV_COMPAT zmk_behavior_random_jiggler

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/input/input.h>
#include <zephyr/random/random.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>

struct behavior_jiggler_config {
    uint32_t min_delay_ms;
    uint32_t max_delay_ms;
    int32_t max_delta;
};

struct behavior_jiggler_data {
    const struct device *dev;
    struct k_work_delayable work;
    bool active;
};

static int32_t rand_range(int32_t min, int32_t max) {
    if (min >= max) return min;
    uint32_t span = (uint32_t)(max - min + 1);
    return min + (int32_t)(sys_rand32_get() % span);
}

static void jiggler_work_handler(struct k_work *work) {
    struct k_work_delayable *dwork = k_work_delayable_from_work(work);
    struct behavior_jiggler_data *data =
        CONTAINER_OF(dwork, struct behavior_jiggler_data, work);

    if (!data->active) return;

    const struct behavior_jiggler_config *cfg = data->dev->config;

    int32_t dx = rand_range(-cfg->max_delta, cfg->max_delta);
    int32_t dy = rand_range(-cfg->max_delta, cfg->max_delta);

    if (dx == 0 && dy == 0) dx = 1;

    input_report_rel(data->dev, INPUT_REL_X, dx, false, K_NO_WAIT);
    input_report_rel(data->dev, INPUT_REL_Y, dy, true, K_NO_WAIT);

    uint32_t next_delay = (uint32_t)rand_range(cfg->min_delay_ms, cfg->max_delay_ms);
    k_work_schedule(&data->work, K_MSEC(next_delay));
}

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    struct behavior_jiggler_data *data = dev->data;

    data->active = !data->active;

    if (data->active) {
        k_work_schedule(&data->work, K_NO_WAIT);
    } else {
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
