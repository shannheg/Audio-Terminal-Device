#ifndef USB_PCM_H
#define USB_PCM_H

/* USB PCM 采集线程入口；由 main 初始化播放器并启动唯一的 play_audio 线程。
 * 每个进程只启动一个 USB 线程，arg 可传 int * 接收退出状态，也可为 NULL。
 * 状态存储必须保留到 pthread_join 完成，调用方只能在 join 后读取。
 * 文件占用播放器时丢弃当前 USB 块并继续采集，空闲后重新申请 PCM 会话。
 */
void *usb_pcm_thread(void *arg);

/* 请求 USB 线程退出；也可在线程实际开始运行前调用，不会被入口重置。
 * 等待采集或提交的超时为 100 ms，ALSA recover 等操作仍可能延后退出。
 * 只停止 USB 生产者，不销毁全局播放器；由 main join 后统一释放资源。
 */
void usb_pcm_setStopping(void);

#endif
