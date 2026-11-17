#ifndef ALSA_PLAYER_H
#define ALSA_PLAYER_H

#include <stdint.h>

#define ALSA_PLAYER_DEFAULT_FILE "/oem/yexilijiangta.mp3"
#define ALSA_PLAYER_PCM_BLOCK_FRAMES 1024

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

/* 异步请求暂停/继续当前会话，返回 0 表示请求已提交。
 * 无会话返回 -EINVAL；尚未进入播放或正在恢复时返回 -EBUSY。
 * 暂停能力由音频线程现场查询；不支持时记录日志并继续播放。
 * 文件读取及 ALSA recover 等阻塞操作仍可能延后响应。
 */
int alsa_player_pause(void);
int alsa_player_resume(void);

/* 异步请求退出音频线程；空闲或暂停等待会被唤醒，由 play_audio 清理并退出。
 * 成功返回 0（重复请求也成功），未初始化返回 -EINVAL。
 * 提交退出请求后，play/pause/resume 返回 -ECANCELED；不再接收新任务。
 */
int alsa_player_setStopping(void);

/* setStopping 后先停止所有提交者并 pthread_join 播放线程，再释放资源。
 * 销毁后如需重新使用，必须再次初始化并重新启动播放线程。
 */
void alsa_player_deinit(void);

#endif
