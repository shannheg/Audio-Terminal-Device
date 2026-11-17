#include "LR4_Setup.h"

/* 界面范围及初始值，后续由实际音频参数确定。 */
#define CROSSOVER_MIN_HZ      20
#define CROSSOVER_MAX_HZ      20000
#define CROSSOVER_DEFAULT_HZ  2500

static void crossover_frequency_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: 后续读取滑块数值，更新分频参数。 */
}

/* 在 LVGL 线程中调用；parent 为 NULL 时使用当前活动屏幕。 */
lv_obj_t *lr4_setup_init(lv_obj_t *parent)
{
    lv_obj_t *view;
    lv_obj_t *title;
    lv_obj_t *description;
    lv_obj_t *panel;
    lv_obj_t *frequency_label;
    lv_obj_t *frequency_slider;
    lv_obj_t *min_label;
    lv_obj_t *max_label;

    if (parent == NULL)
        parent = lv_scr_act();

    view = lv_obj_create(parent);
    lv_obj_set_size(view, lv_pct(100), lv_pct(100));
    lv_obj_center(view);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(view, lv_color_hex(0x101827), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(view, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(view, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(view, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(view, 24, LV_PART_MAIN);
    lv_obj_set_style_text_color(view, lv_color_hex(0xF1F5F9), LV_PART_MAIN);

    /* 使用默认字体可显示的英文，不依赖参考程序的外部中文字库。 */
    title = lv_label_create(view);
    lv_label_set_text(title, "LR4 SETUP");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    description = lv_label_create(view);
    lv_label_set_text(description, "Shared crossover point for low and high bands");
    lv_obj_set_style_text_color(description, lv_color_hex(0x94A3B8),
                                LV_PART_MAIN);
    lv_obj_align(description, LV_ALIGN_TOP_MID, 0, 58);

    panel = lv_obj_create(view);
    lv_obj_set_size(panel, lv_pct(94), 220);
    lv_obj_align(panel, LV_ALIGN_CENTER, 0, 24);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 24, LV_PART_MAIN);

    frequency_label = lv_label_create(panel);
    lv_label_set_text(frequency_label, "Crossover frequency (Hz)");
    lv_obj_align(frequency_label, LV_ALIGN_TOP_LEFT, 0, 4);

    frequency_slider = lv_slider_create(panel);
    lv_obj_set_size(frequency_slider, lv_pct(90), 16);
    lv_obj_align(frequency_slider, LV_ALIGN_CENTER, 0, 10);
    lv_slider_set_range(frequency_slider, CROSSOVER_MIN_HZ, CROSSOVER_MAX_HZ);
    lv_slider_set_value(frequency_slider, CROSSOVER_DEFAULT_HZ, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(frequency_slider, lv_color_hex(0x475569),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_color(frequency_slider, lv_color_hex(0x22D3EE),
                              LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(frequency_slider, lv_color_hex(0xF1F5F9),
                              LV_PART_KNOB);
    lv_obj_set_style_pad_all(frequency_slider, 10, LV_PART_KNOB);
    lv_obj_add_event_cb(frequency_slider, crossover_frequency_event_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    min_label = lv_label_create(panel);
    lv_label_set_text_fmt(min_label, "%d Hz", CROSSOVER_MIN_HZ);
    lv_obj_set_style_text_color(min_label, lv_color_hex(0x94A3B8), LV_PART_MAIN);
    lv_obj_align_to(min_label, frequency_slider, LV_ALIGN_OUT_BOTTOM_LEFT,
                    0, 24);

    max_label = lv_label_create(panel);
    lv_label_set_text_fmt(max_label, "%d Hz", CROSSOVER_MAX_HZ);
    lv_obj_set_style_text_color(max_label, lv_color_hex(0x94A3B8), LV_PART_MAIN);
    lv_obj_align_to(max_label, frequency_slider, LV_ALIGN_OUT_BOTTOM_RIGHT,
                    0, 24);

    return view;
}
