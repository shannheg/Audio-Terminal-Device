#include "MainScreen.h"

#include "EQ_Setup.h"
#include "LR4_Setup.h"

#if LVGL_VERSION_MAJOR != 8
#error "Screen pages require LVGL 8"
#endif

#if !LV_USE_TILEVIEW
#error "Enable LV_USE_TILEVIEW for horizontal page switching"
#endif

void screen_init(void)
{
    lv_obj_t *screen;
    lv_obj_t *tileview;
    lv_obj_t *eq_tile;
    lv_obj_t *lr4_tile;

    /* MainScreen 创建最底层屏幕，所有功能页面均挂在此屏幕下。 */
    screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(screen);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    tileview = lv_tileview_create(screen);
    lv_obj_set_size(tileview, lv_pct(100), lv_pct(100));
    lv_obj_set_scrollbar_mode(tileview, LV_SCROLLBAR_MODE_OFF);

    /* EQ 在左、LR4 在右；左滑进入 LR4，右滑返回 EQ。 */
    eq_tile = lv_tileview_add_tile(tileview, 0, 0, LV_DIR_RIGHT);
    lr4_tile = lv_tileview_add_tile(tileview, 1, 0, LV_DIR_LEFT);
    lv_obj_set_style_pad_all(eq_tile, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(eq_tile, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(lr4_tile, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(lr4_tile, 0, LV_PART_MAIN);

    eq_setup_init(eq_tile, NULL);
    lr4_setup_init(lr4_tile);
    lv_obj_set_tile_id(tileview, 0, 0, LV_ANIM_OFF);
    lv_scr_load(screen);
}
