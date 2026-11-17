#ifndef EQ_SETUP_H
#define EQ_SETUP_H

#include <lvgl/lvgl.h>

/* parent 为 NULL 时使用当前活动屏幕。
 * font 需支持中文且在界面存续期间有效；传 NULL 则使用默认字体及英文文案。
 * 返回的界面容器由调用方或其父对象负责删除。
 */
lv_obj_t *eq_setup_init(lv_obj_t *parent, const lv_font_t *font);

#endif
