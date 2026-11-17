#ifndef MAIN_SCREEN_H
#define MAIN_SCREEN_H

/* 显示初始化完成后，在 LVGL 线程中调用一次。
 * 创建并加载最底层屏幕及 EQ/LR4 左右滑动页面。
 */
void screen_init(void);

#endif
