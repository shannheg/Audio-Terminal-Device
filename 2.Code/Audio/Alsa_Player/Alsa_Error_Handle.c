#include "Alsa_Error_Handle.h"
#include "../player_config.h"

#include <errno.h>
#include <stdio.h>

/* 关闭旧 PCM 句柄，重开播放设备后切换为非阻塞模式。 */
static int reset_alsa_device(snd_pcm_t **pcm_handle)
{
    int ret;

    if (snd_pcm_state(*pcm_handle) != SND_PCM_STATE_OPEN)
        snd_pcm_drop(*pcm_handle);
    snd_pcm_close(*pcm_handle);
    *pcm_handle = NULL;

    ret = snd_pcm_open(pcm_handle, ALSA_DEVICE, SND_PCM_STREAM_PLAYBACK, 0);
    if (ret < 0) {
        *pcm_handle = NULL;
        fprintf(stderr, "ALSA reset snd_pcm_open failed: %s\n", snd_strerror(ret));
        return ret;
    }

    ret = snd_pcm_nonblock(*pcm_handle, 1);
    if (ret < 0) {
        fprintf(stderr, "ALSA reset snd_pcm_nonblock failed: %s\n", snd_strerror(ret));
        snd_pcm_close(*pcm_handle);
        *pcm_handle = NULL;
        return ret;
    }

    return 0;
}

/* 缓冲区溢出或欠载（XRUN），优先用 snd_pcm_recover 就地恢复。
 * 恢复失败时重置声卡。
 */
static AlsaErrorAction handle_epipe(snd_pcm_t **pcm_handle, int error_code, int *need_reconfig)
{
    fprintf(stderr, "ALSA XRUN: %s\n", snd_strerror(error_code));
    if (snd_pcm_recover(*pcm_handle, error_code, 0) >= 0)
        return ALSA_ERR_RECOVERED;
    if (reset_alsa_device(pcm_handle) < 0)
        return ALSA_ERR_FATAL;
    *need_reconfig = 1;
    return ALSA_ERR_RETRY_OPENING;
}

/* 声卡被挂起（SUSPENDED），先调用 snd_pcm_resume 非阻塞唤醒。
 * 返回 -EAGAIN 时由主循环短等后重试，避免 snd_pcm_recover 内部 sleep(1) 阻塞退出或暂停响应。
 * 其他唤醒错误交给 snd_pcm_recover 尝试恢复，仍失败时重置声卡。
 */
static AlsaErrorAction handle_estrpipe(snd_pcm_t **pcm_handle, int error_code, int *need_reconfig)
{
    int ret;

    fprintf(stderr, "ALSA suspended: %s\n", snd_strerror(error_code));
    ret = snd_pcm_resume(*pcm_handle);
    if (ret == 0)
        return ALSA_ERR_RECOVERED;
    if (ret == -EAGAIN)
        return ALSA_ERR_RETRY_OPENING;
    if (snd_pcm_recover(*pcm_handle, error_code, 0) >= 0)
        return ALSA_ERR_RECOVERED;
    if (reset_alsa_device(pcm_handle) < 0)
        return ALSA_ERR_FATAL;
    *need_reconfig = 1;
    return ALSA_ERR_RETRY_OPENING;
}

/* 系统调用被信号中断（EINTR），经 snd_pcm_recover 确认可忽略后返回原状态重试。 */
static AlsaErrorAction handle_eintr(snd_pcm_t **pcm_handle, int error_code)
{
    if (snd_pcm_recover(*pcm_handle, error_code, 0) >= 0)
        return ALSA_ERR_RECOVERED;
    return ALSA_ERR_FATAL;
}

/* 暂时无数据或资源暂不可用（EAGAIN），保留声卡，由主循环等待后重试 SND_OPENING。 */
static AlsaErrorAction handle_eagain(int error_code)
{
    fprintf(stderr, "ALSA temporarily unavailable: %s\n", snd_strerror(error_code));
    return ALSA_ERR_RETRY_OPENING;
}

/* PCM 句柄状态非法（-EBADFD）、设备断开（-ENODEV）或硬件 I/O 故障（-EIO）。
 * 关闭并重开声卡，再重新配置输出参数。
 */
static AlsaErrorAction handle_device_reset(snd_pcm_t **pcm_handle, int error_code, int *need_reconfig)
{
    fprintf(stderr, "ALSA device error, resetting: %s\n", snd_strerror(error_code));
    if (reset_alsa_device(pcm_handle) < 0)
        return ALSA_ERR_FATAL;
    *need_reconfig = 1;
    return ALSA_ERR_RETRY_OPENING;
}

AlsaErrorAction alsa_error_handle(snd_pcm_t **pcm_handle,
                                  int error_code,
                                  int *need_reconfig)
{
    *need_reconfig = 0;
    switch (error_code) {
    case -EPIPE:
        /* 缓冲区溢出或欠载，优先就地恢复。 */
        return handle_epipe(pcm_handle, error_code, need_reconfig);
    case -ESTRPIPE:
        /* 声卡被挂起，尝试唤醒。 */
        return handle_estrpipe(pcm_handle, error_code, need_reconfig);
    case -EINTR:
        /* 系统调用被信号中断，确认后返回原状态重试。 */
        return handle_eintr(pcm_handle, error_code);
    case -EAGAIN:
        /* 资源暂不可用，保留声卡并等待重试。 */
        return handle_eagain(error_code);
    case -EBADFD: /* PCM 句柄状态非法，重置声卡。 */
    case -ENODEV: /* 声卡已断开，重置声卡。 */
    case -EIO:    /* 硬件 I/O 故障，重置声卡。 */
        return handle_device_reset(pcm_handle, error_code, need_reconfig);
    default:
        /* 其他不可恢复错误，交由 SND_ERROR 统一收尾。 */
        return ALSA_ERR_FATAL;
    }
}
