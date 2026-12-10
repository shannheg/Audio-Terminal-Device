#ifndef PLAYER_CONFIG_H
#define PLAYER_CONFIG_H

#define ALSA_DEVICE "hw:0,0"  /* 物理播放声卡设备名 */
#define UAC2_DEVICE "hw:1,0"  /* UAC2 采集声卡设备名 */
#define OUTPUT_RATE 48000     /* 输出和采集采样率，单位为 Hz */
#define OUTPUT_CHANNELS 2     /* PCM5102A 播放和 UAC2 采集均使用双声道 */
#define OUTPUT_LATENCY 100000 /* ALSA 缓冲延迟目标，单位为微秒 */
#define PERIOD_FRAMES 1024    /* 每块读写及重采样冲刷的帧数 */
#define BUFFER_PERIODS 4      /* 缓冲区包含的周期数 */
#define PCM_WAIT_MS 100       /* USB PCM 等待及停止超时，单位为毫秒 */

#endif
