#include "lvgl/lvgl.h"
#include "lv_drivers/display/fbdev.h"
#include "lv_drivers/indev/evdev.h"
#include "screen_ui/include/lock_screen.h"
#include "screen_ui/include/home_screen.h"
#include "screen_ui/include/weather_service.h"
#include <unistd.h>
#include <stdlib.h>
#include <pthread.h>
#include <time.h>
#include <sys/time.h>

#define DISP_BUF_SIZE (8 * 1024 * 1024)
#define WEATHER_REFRESH_SEC 60

/* 后台线程拉到新天气后，由 LVGL 线程在这里刷新卡片 */
static void weather_refresh_cb(lv_timer_t *t)
{
    (void)t;

    /* 城市名不依赖网络：锁屏城市一变就同步到卡片 */
    lock_screen_weather_sync_location();

    weather_info_t info;
    if(weather_service_poll(&info)) {
        lock_screen_weather_update(&info);
    }
}

int main(void)
{
    setenv("TZ", "CST-8", 1);   /* 中国标准时间，不依赖 tzdata */
    tzset();
    /*LittlevGL init*/
    lv_init();

    /*Linux frame buffer device init*/
    fbdev_init();

    /*A small buffer for LittlevGL to draw the screen's content*/
    static lv_color_t buf[DISP_BUF_SIZE];

    /*Initialize a descriptor for the buffer*/
    static lv_disp_draw_buf_t disp_buf;
    lv_disp_draw_buf_init(&disp_buf, buf, NULL, DISP_BUF_SIZE);

    /*Initialize and register a display driver*/
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.draw_buf   = &disp_buf;
    disp_drv.flush_cb   = fbdev_flush;
    disp_drv.hor_res    = 1024;
    disp_drv.ver_res    = 600;
    lv_disp_drv_register(&disp_drv);

    evdev_init();
    static lv_indev_drv_t indev_drv_1;
    lv_indev_drv_init(&indev_drv_1); /*Basic initialization*/
    indev_drv_1.type = LV_INDEV_TYPE_POINTER;

    /*This function will be called periodically (by the library) to get the mouse position and state*/
    indev_drv_1.read_cb = evdev_read;
    lv_indev_t *mouse_indev = lv_indev_drv_register(&indev_drv_1);


    /*Set a cursor for the mouse*/
    LV_IMG_DECLARE(mouse_cursor_icon)
    lv_obj_t * cursor_obj = lv_img_create(lv_scr_act()); /*Create an image object for the cursor */
    lv_img_set_src(cursor_obj, &mouse_cursor_icon);           /*Set the image source*/
    lv_indev_set_cursor(mouse_indev, cursor_obj);             /*Connect the image  object to the driver*/


    /* 先读上次保存的城市/锁定状态，锁屏创建时城市名就能直接用 */
    weather_service_load_location();

    /*显示划屏解锁界面，解锁成功后进入主页面*/
    lock_screen_show(home_screen_show);

    /* 启动时拉取一次天气；位置优先用上次保存的城市 */
    weather_info_t weather;
    if(weather_service_fetch(&weather)) {
        lock_screen_weather_update(&weather);
    }

    /* 之后每 60 秒后台刷新一次，网络请求不阻塞界面 */
    weather_service_start_periodic(WEATHER_REFRESH_SEC);
    lv_timer_create(weather_refresh_cb, 500, NULL);

    /*Handle LitlevGL tasks (tickless mode)*/
    while(1) {
        lv_timer_handler();
        usleep(5000);
    }

    return 0;
}

/*Set in lv_conf.h as `LV_TICK_CUSTOM_SYS_TIME_EXPR`*/
uint32_t custom_tick_get(void)
{
    static uint64_t start_ms = 0;
    if(start_ms == 0) {
        struct timeval tv_start;
        gettimeofday(&tv_start, NULL);
        start_ms = (tv_start.tv_sec * 1000000 + tv_start.tv_usec) / 1000;
    }

    struct timeval tv_now;
    gettimeofday(&tv_now, NULL);
    uint64_t now_ms;
    now_ms = (tv_now.tv_sec * 1000000 + tv_now.tv_usec) / 1000;

    uint32_t time_ms = now_ms - start_ms;
    return time_ms;
}
