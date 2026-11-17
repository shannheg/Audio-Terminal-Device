#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <lvgl/lvgl.h>
#include "lv_port_disp.h"
#include "lv_port_indev.h"

#include "Screen/MainScreen.h"
#include "Audio/Alsa_Player/Alsa_Player.h"
#include "Audio/USB/Usb_PCM.h"

static atomic_int app_stopping = ATOMIC_VAR_INIT(0);

#if !LV_TICK_CUSTOM
static uint32_t screen_tick_ms(void)
{
    struct timespec now;

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }

    return (uint32_t)((uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
}
#endif

static void *screen_thread(void *arg)
{
    int *status = arg;
    const struct timespec delay = {0, 5 * 1000 * 1000};
#if !LV_TICK_CUSTOM
    uint32_t last_tick;
#endif

    /* 复用 SDK app/lvgl_demo/lvgl8 的显示和触摸移植层。
     * LVGL 初始化、页面创建和定时处理均由本线程执行。
     */
    lv_init();
    lv_port_disp_init(0, 0, 0);
    if (lv_disp_get_default() == NULL) {
        fprintf(stderr, "Screen display initialization failed\n");
        *status = EXIT_FAILURE;
        atomic_store(&app_stopping, 1);
        return NULL;
    }
    lv_port_indev_init(0);
    screen_init();

#if !LV_TICK_CUSTOM
    last_tick = screen_tick_ms();
#endif
    while (!atomic_load(&app_stopping)) {
#if !LV_TICK_CUSTOM
        uint32_t now = screen_tick_ms();

        lv_tick_inc(now - last_tick);
        last_tick = now;
#endif
        lv_timer_handler();
        nanosleep(&delay, NULL);
    }

    return NULL;
}

int main(void)
{
    pthread_t screen_tid;
    pthread_t audio_tid;
    pthread_t usb_tid;
    sigset_t stop_signals;
    const struct timespec control_wait = {0, 100 * 1000 * 1000};
    int screen_status = EXIT_SUCCESS;
    int usb_status = EXIT_SUCCESS;
    int status = EXIT_SUCCESS;
    int screen_started = 0;
    int audio_started = 0;
    int usb_started = 0;
    int ret;

    /* 工作线程继承信号屏蔽；由主线程同步接收退出信号，再统一停止和 join。 */
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    ret = pthread_sigmask(SIG_BLOCK, &stop_signals, NULL);
    if (ret != 0) {
        fprintf(stderr, "Block stop signals failed: %s\n", strerror(ret));
        return EXIT_FAILURE;
    }

    ret = alsa_player_init();
    if (ret < 0) {
        fprintf(stderr, "Audio player initialization failed: %d\n", ret);
        return EXIT_FAILURE;
    }

    /* 文件由内部接口传入，程序启动不需要命令行参数。
     * 后续界面或其他模块可以调用此接口提交下一首音频。
     */
    ret = alsa_player_play(ALSA_PLAYER_DEFAULT_FILE);
    if (ret < 0) {
        fprintf(stderr, "Submit audio file failed: %d\n", ret);
        status = EXIT_FAILURE;
        goto out;
    }

    ret = pthread_create(&screen_tid, NULL, screen_thread, &screen_status);
    if (ret != 0) {
        fprintf(stderr, "Create screen thread failed: %s\n", strerror(ret));
        status = EXIT_FAILURE;
        goto out;
    }
    screen_started = 1;

    /* 读取压缩包、循环接收 FFmpeg 解码帧及 ALSA 写入都在本线程中执行。 */
    ret = pthread_create(&audio_tid, NULL, play_audio, NULL);
    if (ret != 0) {
        fprintf(stderr, "Create audio thread failed: %s\n", strerror(ret));
        status = EXIT_FAILURE;
        goto out;
    }
    audio_started = 1;

    ret = pthread_create(&usb_tid, NULL, usb_pcm_thread, &usb_status);
    if (ret != 0) {
        fprintf(stderr, "Create USB thread failed: %s\n", strerror(ret));
        status = EXIT_FAILURE;
        goto out;
    }
    usb_started = 1;

    /* 三个工作线程已启动；音频线程播完文件后继续等待文件或 USB PCM。
     * 超时仅用于观察界面线程是否结束，不参与音频数据的采集或播放。
     */
    while (!atomic_load(&app_stopping)) {
        ret = sigtimedwait(&stop_signals, NULL, &control_wait);
        if (ret == SIGINT || ret == SIGTERM)
            break;
        if (ret < 0 && errno != EAGAIN && errno != EINTR) {
            perror("sigtimedwait");
            status = EXIT_FAILURE;
            break;
        }
    }

out:
    atomic_store(&app_stopping, 1);
    if (usb_started)
        usb_pcm_setStopping();
    if (audio_started)
        alsa_player_setStopping();
    if (usb_started) {
        ret = pthread_join(usb_tid, NULL);
        if (ret != 0) {
            fprintf(stderr, "Join USB thread failed: %s\n", strerror(ret));
            return EXIT_FAILURE;
        }
    }
    if (screen_started) {
        ret = pthread_join(screen_tid, NULL);
        if (ret != 0) {
            fprintf(stderr, "Join screen thread failed: %s\n", strerror(ret));
            return EXIT_FAILURE;
        }
    }
    if (audio_started) {
        ret = pthread_join(audio_tid, NULL);
        if (ret != 0) {
            fprintf(stderr, "Join audio thread failed: %s\n", strerror(ret));
            return EXIT_FAILURE;
        }
    }
    alsa_player_deinit();

    if (screen_status != EXIT_SUCCESS || usb_status != EXIT_SUCCESS)
        status = EXIT_FAILURE;
    return status;
}
