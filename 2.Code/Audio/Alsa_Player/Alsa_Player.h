#ifndef ALSA_PLAYER_H
#define ALSA_PLAYER_H

#include <stdint.h>
#include "../player_config.h"

#define ALSA_PLAYER_PCM_BLOCK_FRAMES PERIOD_FRAMES

/* init：在线程启动前初始化模块内部唯一的播放器及 ALSA 句柄、packet/frame 和线程同步资源。
 * 输出参数由播放线程按文件或 PCM 会话设置。
 * 初始化和销毁由调用方串行执行；初始化成功后才能启动线程或提交文件。
 * 成功返回 0，重复初始化返回 -EALREADY，其他失败返回负值。
 */
int alsa_player_init(void);

/* 内部函数传入文件路径，复制并提交给播放线程，不阻塞等待文件播完。
 * 已有文件或 PCM 会话等待处理、正在处理或收尾时返回 -EBUSY。
 * 当前会话处理完成后才能提交下一文件。
 * 文件播放结束不自动重播，线程继续等待新的调用。
 */
int alsa_player_play(const char *filename);

/* 提交原始 PCM 会话，格式为交错 S16_LE，支持单/双声道；采样率由调用方指定。
 * 与文件播放互斥，已有会话或仍在收尾时返回 -EBUSY。
 * 返回 0 只表示会话已提交，输出配置失败由后续 write/stop 返回负错误码。
 */
int alsa_player_start_pcm(unsigned int sample_rate, unsigned int channels);

/* 复制并提交一块 PCM，每块 1..ALSA_PLAYER_PCM_BLOCK_FRAMES 帧。
 * 内部仅缓存一块待处理数据；timeout_ms < 0 一直等待，0 不等待，正值为超时毫秒数。
 * 返回 0 表示整块已复制，可复用调用方缓冲区；无空间返回 -EAGAIN/-ETIMEDOUT。
 * 同一会话的提交/停止由一个生产者串行调用，线程退出请求可由其他线程提交。
 */
int alsa_player_write_pcm(const int16_t *data, unsigned int frames, int timeout_ms);

/* 丢弃 PCM 会话的待播数据并等待音频线程收尾；不退出常驻音频线程。
 * 超时返回 -ETIMEDOUT，停止请求仍有效；成功后才能启动下一会话。
 * timeout_ms 的等待规则同 write_pcm；暂停中的 PCM 会话也可以停止。
 */
int alsa_player_stop_pcm(int timeout_ms);

/* 常驻线程入口，统一使用模块内部播放器；arg 不使用，传 NULL。
 * 初始化成功后只启动一个播放线程。
 */
void *play_audio(void *arg);

/* alsa_player_pause() 异步请求进入 SND_STOPPING，停止 PCM 写入和声卡 DMA 输出，保留当前会话。
 * alsa_player_resume() 请求从暂停回到 SND_PLAYING，drop 后重新 prepare 并继续播放。
 * 返回 0 表示请求已提交。无会话返回 -EINVAL，尚未进入播放或正在恢复、收尾时返回 -EBUSY。
 * 提交退出请求后返回 -ECANCELED。
 * 文件读取及 ALSA recover 等阻塞操作仍可能延后响应。
 */
int alsa_player_pause(void);
int alsa_player_resume(void);

/* 异步请求关闭当前媒体会话（文件或 PCM），停止声卡并释放媒体资源后回到空闲。
 * 不退出常驻音频线程；已空闲时返回 0，退出请求生效后返回 -ECANCELED。
 */
int alsa_player_close_media(void);

/* 异步请求退出常驻音频线程；空闲或暂停等待会被唤醒，由 play_audio 清理并退出。
 * 成功返回 0（重复请求也成功），未初始化返回 -EINVAL。
 * 提交退出请求后，play/start_pcm/pause/resume/close_media 返回 -ECANCELED；不再接收新任务。
 */
int alsa_player_exit(void);

/* alsa_player_exit 后先停止所有提交者并 pthread_join 播放线程，再释放资源。
 * 销毁后如需重新使用，必须再次初始化并重新启动播放线程。
 */
void alsa_player_deinit(void);

#endif
