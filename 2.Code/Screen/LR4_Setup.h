#ifndef LR4_SETUP_H
#define LR4_SETUP_H

#include <lvgl/lvgl.h>

/* LVGL 初始化完成后调用；返回的容器由调用方或其父对象负责删除。 */
lv_obj_t *lr4_setup_init(lv_obj_t *parent);

#endif
