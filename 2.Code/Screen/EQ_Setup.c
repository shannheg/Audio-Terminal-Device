#include "EQ_Setup.h"

#include <stdint.h>

/* 按 800 x 480 横屏布局，增益仅用于展示参考图中的初始状态。 */
#define EQ_BAND_COUNT       3
#define EQ_GAIN_MIN_DB      (-12)
#define EQ_GAIN_MAX_DB      12
#define EQ_GRAPH_WIDTH     700
#define EQ_GRAPH_HEIGHT    168
#define EQ_SLIDER_TOP       14
#define EQ_SLIDER_HEIGHT   144
#define EQ_CURVE_COUNT      9
#define EQ_CURVE_POINTS     71

static const int32_t eq_initial_gain[EQ_BAND_COUNT] = {-2, 10, 6};
static const lv_coord_t eq_band_x[EQ_BAND_COUNT] = {150, 350, 550};
static const char *const eq_band_name_cn[EQ_BAND_COUNT] = {
    "低音", "中音", "高音"
};
static const char *const eq_band_name_en[EQ_BAND_COUNT] = {
    "Bass", "Mid", "Treble"
};

/* lv_line_set_points() 引用点数组，不能使用函数返回后失效的局部数组。
 * 此处所有实例共用相同的初始示意图；后续联动时应改为每个界面独立存储。
 */
static lv_point_t eq_curve_points[EQ_CURVE_COUNT][EQ_CURVE_POINTS];

static void eq_back_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: 返回上一级界面。 */
}

static void eq_reset_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: 重置三段增益、数值和曲线。 */
}

static void eq_gain_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: user_data 为频段编号 0/1/2，后续更新数值、曲线及 EQ 参数。 */
}

static void eq_bass_boost_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: 低音增强。 */
}

static void eq_treble_boost_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: 高音增强。 */
}

static void eq_bass_cut_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: 低音减弱。 */
}

static void eq_treble_cut_event_cb(lv_event_t *event)
{
    (void)event;
    /* TODO: 高音减弱。 */
}

static lv_obj_t *eq_label_create(lv_obj_t *parent, const char *text)
{
    lv_obj_t *label = lv_label_create(parent);

    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, lv_color_hex(0x151515), LV_PART_MAIN);
    return label;
}

static lv_obj_t *eq_button_create(lv_obj_t *parent, const char *text,
                                  lv_coord_t x, lv_coord_t y,
                                  lv_coord_t width, lv_coord_t height,
                                  lv_color_t color, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_t *label;

    lv_obj_set_pos(button, x, y);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, color, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(0xE8E8E8), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(button, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_all(button, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);

    if (text != NULL) {
        label = eq_label_create(button, text);
        lv_obj_center(label);
    }

    return button;
}

/* 仅作视觉示意的平滑插值，不代表实际 EQ 滤波器频响。 */
static lv_coord_t eq_curve_y(lv_coord_t x, const lv_coord_t y[EQ_BAND_COUNT])
{
    unsigned int left;
    float t;

    if (x <= eq_band_x[0])
        return y[0];
    if (x >= eq_band_x[2])
        return y[2];

    left = x < eq_band_x[1] ? 0 : 1;
    t = (float)(x - eq_band_x[left]) /
        (float)(eq_band_x[left + 1] - eq_band_x[left]);
    t = t * t * (3.0f - 2.0f * t);
    return (lv_coord_t)(y[left] + (y[left + 1] - y[left]) * t + 0.5f);
}

static void eq_curves_create(lv_obj_t *graph)
{
    unsigned int curve;
    unsigned int point;
    unsigned int band;

    for (curve = 0; curve < EQ_CURVE_COUNT; curve++) {
        lv_coord_t y[EQ_BAND_COUNT];
        lv_obj_t *line;
        uint8_t shade = (uint8_t)(226 - curve * 18);

        for (band = 0; band < EQ_BAND_COUNT; band++) {
            y[band] = EQ_SLIDER_TOP + EQ_SLIDER_HEIGHT / 2 -
                      eq_initial_gain[band] * (EQ_SLIDER_HEIGHT / 24) *
                      (int32_t)(curve + 1) / EQ_CURVE_COUNT;
        }

        for (point = 0; point < EQ_CURVE_POINTS; point++) {
            lv_coord_t x = point * EQ_GRAPH_WIDTH / (EQ_CURVE_POINTS - 1);

            eq_curve_points[curve][point].x = x;
            eq_curve_points[curve][point].y = eq_curve_y(x, y);
        }

        line = lv_line_create(graph);
        lv_obj_set_pos(line, 0, 0);
        lv_line_set_points(line, eq_curve_points[curve], EQ_CURVE_POINTS);
        lv_obj_set_style_line_color(line,
                                    curve == EQ_CURVE_COUNT - 1 ?
                                    lv_color_hex(0x151515) :
                                    lv_color_make(shade, shade, shade),
                                    LV_PART_MAIN);
        lv_obj_set_style_line_width(line,
                                    curve == EQ_CURVE_COUNT - 1 ? 4 : 1,
                                    LV_PART_MAIN);
        lv_obj_set_style_line_rounded(line, true, LV_PART_MAIN);
    }
}

/* 在 LVGL 线程中调用；font 可复用 lvgl_demo 已初始化的中文字库。 */
lv_obj_t *eq_setup_init(lv_obj_t *parent, const lv_font_t *font)
{
    static const lv_point_t back_points[] = {{18, 0}, {6, 12}, {18, 24}};
    lv_obj_t *view;
    lv_obj_t *title;
    lv_obj_t *back;
    lv_obj_t *back_line;
    lv_obj_t *graph;
    unsigned int band;

    if (parent == NULL)
        parent = lv_scr_act();

    view = lv_obj_create(parent);
    lv_obj_remove_style_all(view);
    lv_obj_set_size(view, lv_pct(100), lv_pct(100));
    lv_obj_center(view);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(view, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(view, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_color(view, lv_color_hex(0x151515), LV_PART_MAIN);
    if (font != NULL)
        lv_obj_set_style_text_font(view, font, LV_PART_MAIN);

    title = eq_label_create(view, font != NULL ? "均衡器" : "Equalizer");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    back = eq_button_create(view, NULL, 18, 12, 48, 48,
                             lv_color_white(), eq_back_event_cb);
    back_line = lv_line_create(back);
    lv_line_set_points(back_line, back_points, 3);
    lv_obj_set_style_line_width(back_line, 2, LV_PART_MAIN);
    lv_obj_set_style_line_color(back_line, lv_color_hex(0x151515), LV_PART_MAIN);
    lv_obj_center(back_line);

    eq_button_create(view, font != NULL ? "重置" : "Reset",
                      684, 12, 98, 48, lv_color_white(), eq_reset_event_cb);

    for (band = 0; band < EQ_BAND_COUNT; band++) {
        lv_obj_t *name;
        lv_obj_t *value;
        lv_coord_t offset = eq_band_x[band] - EQ_GRAPH_WIDTH / 2;

        name = eq_label_create(view, font != NULL ? eq_band_name_cn[band] :
                                                    eq_band_name_en[band]);
        lv_obj_align(name, LV_ALIGN_TOP_MID, offset, 80);

        value = eq_label_create(view, "");
        lv_label_set_text_fmt(value, "%+d dB", (int)eq_initial_gain[band]);
#if LV_FONT_MONTSERRAT_32
        lv_obj_set_style_text_font(value, &lv_font_montserrat_32, LV_PART_MAIN);
#endif
        lv_obj_align(value, LV_ALIGN_TOP_MID, offset, 116);
    }

    graph = lv_obj_create(view);
    lv_obj_remove_style_all(graph);
    lv_obj_set_size(graph, EQ_GRAPH_WIDTH, EQ_GRAPH_HEIGHT);
    lv_obj_align(graph, LV_ALIGN_TOP_MID, 0, 156);
    lv_obj_clear_flag(graph, LV_OBJ_FLAG_SCROLLABLE);
    eq_curves_create(graph);

    for (band = 0; band < EQ_BAND_COUNT; band++) {
        lv_obj_t *slider = lv_slider_create(graph);

        /* 透明竖直滑轨，只显示白色圆形控制点。 */
        lv_obj_set_size(slider, 10, EQ_SLIDER_HEIGHT);
        lv_obj_set_pos(slider, eq_band_x[band] - 5, EQ_SLIDER_TOP);
        lv_slider_set_range(slider, EQ_GAIN_MIN_DB, EQ_GAIN_MAX_DB);
        lv_slider_set_value(slider, eq_initial_gain[band], LV_ANIM_OFF);
        lv_obj_set_style_bg_opa(slider, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(slider, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(slider, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(slider, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(slider, LV_OPA_TRANSP, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(slider, lv_color_white(), LV_PART_KNOB);
        lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
        lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
        lv_obj_set_style_pad_all(slider, 12, LV_PART_KNOB);
        lv_obj_set_style_shadow_color(slider, lv_color_hex(0x808080), LV_PART_KNOB);
        lv_obj_set_style_shadow_width(slider, 16, LV_PART_KNOB);
        lv_obj_set_style_shadow_opa(slider, LV_OPA_20, LV_PART_KNOB);
        lv_obj_set_ext_click_area(slider, 12);
        lv_obj_add_event_cb(slider, eq_gain_event_cb, LV_EVENT_VALUE_CHANGED,
                            (void *)(uintptr_t)band);
    }

    eq_button_create(view, font != NULL ? "低音增强" : "Bass boost",
                      50, 350, 340, 48, lv_color_hex(0xF4F4F4),
                      eq_bass_boost_event_cb);
    eq_button_create(view, font != NULL ? "高音增强" : "Treble boost",
                      410, 350, 340, 48, lv_color_hex(0xF4F4F4),
                      eq_treble_boost_event_cb);
    eq_button_create(view, font != NULL ? "低音减弱" : "Bass cut",
                      50, 410, 340, 48, lv_color_hex(0xF4F4F4),
                      eq_bass_cut_event_cb);
    eq_button_create(view, font != NULL ? "高音减弱" : "Treble cut",
                      410, 410, 340, 48, lv_color_hex(0xF4F4F4),
                      eq_treble_cut_event_cb);

    return view;
}
