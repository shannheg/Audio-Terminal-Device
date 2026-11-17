#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <alsa/asoundlib.h>

#include "../Alsa_Player/Alsa_Player.h"
#include "Usb_PCM.h"

/* 声卡号、设备号以板端 aplay -l / arecord -l 输出为准。 */
#define UAC2_DEVICE "hw:1,0"
#define OUTPUT_RATE 48000
#define OUTPUT_CHANNELS 2
#define OUTPUT_LATENCY 100000 /* 各端 ALSA 缓冲延迟请求，单位为微秒。 */

/* 每次请求读取的帧数；实际 ALSA period 由 set_params 协商。 */
#define PERIOD_FRAMES ALSA_PLAYER_PCM_BLOCK_FRAMES
#define PCM_WAIT_MS 100

static atomic_int stop_requested = ATOMIC_VAR_INIT(0);

static int usb_stopping(void)
{
    return atomic_load(&stop_requested);
}

void usb_pcm_setStopping(void)
{
    atomic_store(&stop_requested, 1);
}

static int capture_sw_params(snd_pcm_t *pcm_handle)
{
    snd_pcm_sw_params_t *params = NULL;
    int ret;

    ret = snd_pcm_sw_params_malloc(&params);
    if (ret < 0)
        return ret;

    ret = snd_pcm_sw_params_current(pcm_handle, params);
    if (ret >= 0)
        ret = snd_pcm_sw_params_set_start_threshold(pcm_handle, params, 1);
    if (ret >= 0)
        ret = snd_pcm_sw_params_set_avail_min(pcm_handle, params,
                                            PERIOD_FRAMES);
    if (ret >= 0)
        ret = snd_pcm_sw_params(pcm_handle, params);

    snd_pcm_sw_params_free(params);
    return ret;
}

static int pcm_init(snd_pcm_t **pcm_handle, const char *device,
                    snd_pcm_stream_t stream)
{
    int ret;
    int mode = SND_PCM_EINTR;

    /* 主机未开启 USB 音频流时没有数据，不能让 capture 阻塞到 EIO。 */
    if (stream == SND_PCM_STREAM_CAPTURE)
        mode |= SND_PCM_NONBLOCK;

    *pcm_handle = NULL;
    ret = snd_pcm_open(pcm_handle, device, stream, mode);
    if (ret < 0) {
        fprintf(stderr, "%s: snd_pcm_open failed: %s\n",
                device, snd_strerror(ret));
        *pcm_handle = NULL;
        return ret;
    }

    /* 采集使用交错 S16_LE；向播放器提交相同的采样率和声道数。 */
    ret = snd_pcm_set_params(*pcm_handle, SND_PCM_FORMAT_S16_LE,
                             SND_PCM_ACCESS_RW_INTERLEAVED,
                             OUTPUT_CHANNELS, OUTPUT_RATE, 0,
                             OUTPUT_LATENCY);
    if (ret < 0) {
        fprintf(stderr, "%s: snd_pcm_set_params failed: %s\n",
                device, snd_strerror(ret));
        goto fail;
    }

    if (stream == SND_PCM_STREAM_CAPTURE) {
        /* set_params 的默认启动阈值接近整个缓冲区，可能大于读取块。
         * 内核要求 readi 请求帧数达到阈值才启动 capture；设为 1，
         * 让首次 readi 及 xrun 恢复后的 readi 都能启动采集。
         */
        ret = capture_sw_params(*pcm_handle);
        if (ret < 0) {
            fprintf(stderr, "%s: capture software params failed: %s\n",
                    device, snd_strerror(ret));
            goto fail;
        }
    }

    return 0;

fail:
    snd_pcm_close(*pcm_handle);
    *pcm_handle = NULL;
    return ret;
}

static int uac2_init(snd_pcm_t **pcm_handle)
{
    /* PC 播放的数据，在板端从 UAC2 capture 读取。 */
    return pcm_init(pcm_handle, UAC2_DEVICE, SND_PCM_STREAM_CAPTURE);
}

static int recover_pcm(snd_pcm_t *pcm_handle, int error, const char *device)
{
    int ret;

    if (usb_stopping())
        return 0;

    ret = snd_pcm_recover(pcm_handle, error, 1);
    if (ret < 0)
        fprintf(stderr, "%s: PCM error %s; recovery failed: %s\n",
                device, snd_strerror(error), snd_strerror(ret));
    else if (error != -EINTR)
        fprintf(stderr, "%s: recovered from %s\n",
                device, snd_strerror(error));

    return ret;
}

static int wait_pcm(snd_pcm_t *pcm_handle, const char *device)
{
    int ret;

    if (usb_stopping())
        return 0;

    /* 无数据或暂时无空间时等待，避免零帧/EAGAIN 导致忙循环。 */
    ret = snd_pcm_wait(pcm_handle, PCM_WAIT_MS);
    if (ret < 0)
        return recover_pcm(pcm_handle, ret, device);

    return ret; /* 0 为等待超时，1 为就绪。 */
}

void *usb_pcm_thread(void *arg)
{
    int *thread_status = arg;
    snd_pcm_t *uac2_handle = NULL;
    int16_t buffer[PERIOD_FRAMES * OUTPUT_CHANNELS];
    int status = EXIT_FAILURE;
    int input_active = 0;
    int output_active = 0;
    int player_busy = 0;
    int ret;

    if (usb_stopping()) {
        status = EXIT_SUCCESS;
        goto out;
    }

    ret = uac2_init(&uac2_handle);
    if (ret < 0){
        fprintf(stderr, "UAC2 device %s init failed: %s\n",
                UAC2_DEVICE, snd_strerror(ret));
        goto out;        
    }


    fprintf(stderr, "Bridge %s capture -> Alsa_Player: "
            "%d Hz, %d channels, S16_LE.\n",
            UAC2_DEVICE, OUTPUT_RATE, OUTPUT_CHANNELS);
    fprintf(stderr, "Waiting for PCM from PC playback on the UAC2 device...\n");

    while (!usb_stopping()) {
        snd_pcm_sframes_t frames_read;

        frames_read = snd_pcm_readi(uac2_handle, buffer, PERIOD_FRAMES);
        if (usb_stopping())
            break;

        if (frames_read <= 0) {
            if (frames_read == 0 || frames_read == -EAGAIN)
                ret = wait_pcm(uac2_handle, UAC2_DEVICE);
            else
                ret = recover_pcm(uac2_handle, (int)frames_read,
                                  UAC2_DEVICE);
            if (ret < 0)
                goto out;
            if (usb_stopping())
                break;
            if ((frames_read == 0 || frames_read == -EAGAIN) &&
                ret == 0 && input_active) {
                /* 停流时丢弃播放端积压数据，恢复输入后再开始播放。 */
                ret = alsa_player_stop_pcm(PCM_WAIT_MS);
                if (ret < 0) {
                    if (usb_stopping())
                        break;
                    fprintf(stderr, "Alsa_Player: stop PCM failed: %d\n", ret);
                    goto out;
                }
                input_active = 0;
                output_active = 0;
                fprintf(stderr, "UAC2 input idle; playback stopped, "
                        "waiting for PC audio...\n");
            }
            continue;
        }

        if (!input_active) {
            ret = alsa_player_start_pcm(OUTPUT_RATE, OUTPUT_CHANNELS);
            if (ret == -EBUSY) {
                /* 不抢占当前文件；丢弃这一块，持续采集，避免稍后播放旧的 USB 数据。 */
                if (!player_busy)
                    fprintf(stderr, "Alsa_Player busy; USB PCM discarded until playback is idle.\n");
                player_busy = 1;
                continue;
            }
            if (ret < 0) {
                if (usb_stopping())
                    break;
                fprintf(stderr, "Alsa_Player: start PCM failed: %d\n", ret);
                goto out;
            }
            fprintf(stderr, "UAC2 received PCM: %ld frames.\n",
                    (long)frames_read);
            input_active = 1;
            player_busy = 0;
        }

        /* 返回值是帧数，只写实际读到的数据，不发送缓冲区旧内容。 */
        /* 播放器复制整块数据；队列满时有界等待，超时后重试同一块。
         * 声卡短写、XRUN 恢复和剩余数据偏移均由 play_audio 处理。
         */
        do {
            ret = alsa_player_write_pcm(buffer, (unsigned int)frames_read,
                                        PCM_WAIT_MS);
        } while (ret == -ETIMEDOUT && !usb_stopping());
        if (usb_stopping())
            break;
        if (ret < 0) {
            fprintf(stderr, "Alsa_Player: submit PCM failed: %d\n", ret);
            goto out;
        }
        if (!output_active) {
            fprintf(stderr, "Alsa_Player: queued %ld PCM frames.\n", (long)frames_read);
            output_active = 1;
        }
    }

    status = EXIT_SUCCESS;

out:
    /* 只结束本线程已申请的 PCM 会话，不终止全局播放器或其他输入源。 */
    if (input_active) {
        ret = alsa_player_stop_pcm(PCM_WAIT_MS);
        if (ret < 0 && ret != -ECANCELED) {
            fprintf(stderr, "Alsa_Player: USB session cleanup failed: %d\n", ret);
            status = EXIT_FAILURE;
        }
    }
    if (uac2_handle) {
        snd_pcm_drop(uac2_handle);
        snd_pcm_close(uac2_handle);
    }

    if (thread_status != NULL)
        *thread_status = status;
    return NULL;
}
