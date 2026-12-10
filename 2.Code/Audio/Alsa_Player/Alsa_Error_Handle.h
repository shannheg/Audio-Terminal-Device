#ifndef ALSA_ERROR_HANDLE_H
#define ALSA_ERROR_HANDLE_H

#include <alsa/asoundlib.h>

typedef enum {
    ALSA_ERR_RECOVERED = 0, /* 已通过 snd_pcm_recover 就地恢复，可直接回到原状态 */
    ALSA_ERR_RETRY_OPENING, /* 暂态等待或已重置声卡，需回到 SND_OPENING 重试或重配 */
    ALSA_ERR_FATAL          /* 不可恢复错误或重置声卡失败，转入 SND_ERROR 收尾 */
} AlsaErrorAction;

/* pcm_handle (snd_pcm_t **, INOUT)：地址传参，由调用方保证 pcm_handle 与 *pcm_handle 均非 NULL。
 * 重置重开失败时，*pcm_handle 被置为 NULL，并返回 ALSA_ERR_FATAL。
 * error_code (int, IN)：值传递，由 SND_RECOVERING 统一传入的 ALSA 或打开阶段负错误码。
 * need_reconfig (int *, OUT)：地址传参，由调用方保证非 NULL，本次关闭并重开声卡时置 1，否则置 0。
 */
AlsaErrorAction alsa_error_handle(snd_pcm_t **pcm_handle,
                                  int error_code,
                                  int *need_reconfig);

#endif
