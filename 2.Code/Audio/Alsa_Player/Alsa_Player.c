#include "Alsa_Player.h"
#include "Alsa_Error_Handle.h"
#include "../player_config.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <alsa/asoundlib.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>

/* 保留原预设：当前用 PERIOD_FRAMES 冲刷重采样尾部，实际 writei 帧数
 * 取决于重采样结果；ALSA 的 period/buffer 仍由 snd_pcm_set_params 协商。
 */
/*
AVFormatContext   整个输入文件/网络流
AVStream          文件中的某一路流
AVCodecParameters 从文件中读取到的编码参数
AVCodec           具体的解码器实现
AVCodecContext    正在工作的解码器实例及状态
AVPacket          等待解码的压缩数据
AVFrame           解码得到的原始 PCM 数据
*/

typedef enum {
    SND_IDLE,        // 空闲
    SND_OPENING,     // 正在打开文件、准备输出
    SND_PLAYING,     // 正在播放
    SND_STOPPING,    // 已暂停：停止 PCM 写入与声卡输出，保留当前会话
    SND_RECOVERING,  // 正在恢复 ALSA
    SND_ERROR,       // 恢复失败等错误
    SND_CLOSING,     // 请求停止当前 PCM 会话，清理后回到空闲
    SND_MEDIA_CLOSE, // 请求关闭当前媒体会话，清理后回到空闲，不退出音频线程
    SND_EXITING      // 请求退出，由音频线程清理当前会话后结束
} SndStatus;

/* 仅作为切换条件，表示不限制原状态；不是播放器运行状态。 */
#define SND_STATUS_ANY ((SndStatus)-1)
#define OPENING_RETRY_MAX 3
#define OPENING_RETRY_WAIT_MS 20

/* PLAYING 内部的文件处理进度，尾部输出完成后才释放当前会话。 */
typedef enum {
    MEDIA_DECODING,        // 读取并解码音频，包含文件结束时取完解码器中的剩余帧
    MEDIA_RESAMPLER_DRAIN, // 解码结束后，取出并输出重采样器中剩余的 PCM 数据
    MEDIA_OUTPUT_DRAIN    // PCM 全部提交后，等待 ALSA 缓冲区中的音频播放完成
} MediaPhase;

typedef enum {
    INPUT_NONE, // 无输入会话
    INPUT_FILE, // FFmpeg 文件解码
    INPUT_PCM   // 外部提交的交错 S16_LE PCM
} PlayerInput;

typedef struct AlsaPlayer {
    snd_pcm_t *pcm_handle;
    AVFormatContext *format_context;
    AVCodecContext *codec_context;//解码器实例
    AVPacket *packet;//压缩信息包
    AVFrame *frame;//解码后的PCM数据
    SwrContext *swr_ctx;//正在使用的音频转换器实例
    uint8_t *output_data;//输出的数据缓冲区
    unsigned int output_size;
    int audio_index;
    int decoder_flushing;
    snd_pcm_uframes_t pcm_frames;
    snd_pcm_uframes_t pcm_offset;
    unsigned int output_rate;
    unsigned int output_channels;
    PlayerInput input_type;
    unsigned int input_rate;
    unsigned int input_channels;
    unsigned long pcm_session;
    int pcm_error;
    unsigned int pcm_input_frames;
    int16_t pcm_input[ALSA_PLAYER_PCM_BLOCK_FRAMES * 2];
    /* 调度目标由接口提交；实际 ALSA 状态由音频线程查询并执行。 */
    SndStatus snd_status;

    pthread_mutex_t mutex;
    pthread_cond_t ready;//用于线程等待或被唤醒的变量
    char *filename;//存放可被修改的音频文件路劲
} AlsaPlayer;

static AlsaPlayer *player = NULL;//全局的音频播放器实例指针

/* 文件输出使用原参数；外部 PCM 会话保留其采样率和声道数。 */
static int configure_output(unsigned int sample_rate, unsigned int channels)
{
    int ret;

    if (player->output_rate == sample_rate && player->output_channels == channels) {
        snd_pcm_state_t state = snd_pcm_state(player->pcm_handle);

        /* drain/drop 后重新 prepare；已 PREPARED 时不重复准备。 */
        if (state == SND_PCM_STATE_SETUP)
            return snd_pcm_prepare(player->pcm_handle);
        return state == SND_PCM_STATE_PREPARED ? 0 : AVERROR(EBADFD);
    }

    ret = snd_pcm_set_params(player->pcm_handle,
                             SND_PCM_FORMAT_S16_LE, // PCM格式
                             SND_PCM_ACCESS_RW_INTERLEAVED, // 交错访问
                             channels, // 声道数
                             sample_rate, // 采样率
                             player->input_type == INPUT_FILE, // 是否允许软件重采样
                             OUTPUT_LATENCY); // 延迟
    if (ret < 0) {
        fprintf(stderr, "snd_pcm_set_params failed: %s\n", snd_strerror(ret));
        player->output_rate = 0;
        player->output_channels = 0;
    } else {
        player->output_rate = sample_rate;
        player->output_channels = channels;
    }
    return ret;
}

static int alsa_init(void)
{
    int ret;

    //打开ALSA设备
    ret = snd_pcm_open(&player->pcm_handle, ALSA_DEVICE, SND_PCM_STREAM_PLAYBACK, 0);
    if (ret < 0) {
        player->pcm_handle = NULL;
        fprintf(stderr, "snd_pcm_open failed: %s\n", snd_strerror(ret));
        return ret;
    }

    /* 每轮只推进一段写入或排空，让控制请求返回统一调度入口。 */
    ret = snd_pcm_nonblock(player->pcm_handle, 1);
    if (ret < 0) {
        fprintf(stderr, "snd_pcm_nonblock failed: %s\n", snd_strerror(ret));
        snd_pcm_close(player->pcm_handle);
        player->pcm_handle = NULL;
        return ret;
    }
    return ret;
}

/* 文件或 PCM 会话结束后收尾；ALSA、packet/frame 和输出缓冲区继续保留。 */
static void close_media(void)
{
    if (player->frame != NULL)
        av_frame_unref(player->frame);
    if (player->packet != NULL)
        av_packet_unref(player->packet);
    swr_free(&player->swr_ctx);
    avcodec_free_context(&player->codec_context);
    avformat_close_input(&player->format_context);
    player->decoder_flushing = 0;
    player->pcm_frames = 0;
    player->pcm_offset = 0;

    /* 当前文件处理完成后再释放路径，清空前拒绝新的播放请求。 */
    pthread_mutex_lock(&player->mutex);
    av_freep(&player->filename);
    player->input_type = INPUT_NONE;
    player->pcm_input_frames = 0;
    pthread_cond_broadcast(&player->ready);
    pthread_mutex_unlock(&player->mutex);
}

int alsa_player_init(void)
{
    int ret;

    if (player != NULL){//已存在实例
        fprintf(stderr, "Audio player already initialized\n");
        return AVERROR(EALREADY);
    }
        
    player = av_mallocz(sizeof(*player));
    if (player == NULL){
        return AVERROR(ENOMEM);        
    }
    player->snd_status = SND_IDLE;


    ret = pthread_mutex_init(&player->mutex, NULL);
    if (ret != 0) {
        av_freep(&player);
        return AVERROR(ret);
    }
    ret = pthread_cond_init(&player->ready, NULL);
    if (ret != 0) {
        pthread_mutex_destroy(&player->mutex);
        av_freep(&player);
        return AVERROR(ret);
    }

    //提前分配指向压缩信息包的数据AVPacket和指向解码后PCM帧数据AVFrame的指针
    /* 描述对象只分配一次，每次循环释放数据引用后继续复用。 */
    player->packet = av_packet_alloc();
    player->frame = av_frame_alloc();
    if (player->packet == NULL || player->frame == NULL) {
        ret = AVERROR(ENOMEM);
        goto fail;
    }
    ret = alsa_init();
    if (ret < 0)
        goto fail;

    return 0;

fail:
    alsa_player_deinit();
    return ret;
}

/* 内部调用此接口提交文件路径；复制路径，避免调用方的临时字符串失效。
 * 路径保留到当前文件处理完成，期间提交新文件返回 -EBUSY。
 */
int alsa_player_play(const char *filename)
{
    char *copy;
    int ret = 0;

    if(player == NULL){
        fprintf(stderr, "Audio player not initialized\n");
        return AVERROR(EINVAL);
    }
    if (filename == NULL || filename[0] == '\0'){
        fprintf(stderr, "Invalid filename\n");
        return AVERROR(EINVAL);        
    }

    copy = av_strdup(filename);
    if (copy == NULL){
        fprintf(stderr, "Failed to duplicate filename\n");
        return AVERROR(ENOMEM);        
    }


    pthread_mutex_lock(&player->mutex);
    if (player->snd_status == SND_EXITING)
        ret = AVERROR(ECANCELED);
    else if (player->input_type != INPUT_NONE || player->snd_status != SND_IDLE)
        ret = AVERROR(EBUSY);
    else {
        player->filename = copy;
        player->input_type = INPUT_FILE;
        copy = NULL;
        pthread_cond_broadcast(&player->ready);
    }
    pthread_mutex_unlock(&player->mutex);
    av_free(copy);
    return ret;
}

int alsa_player_start_pcm(unsigned int sample_rate, unsigned int channels)
{
    int ret = 0;

    if (player == NULL || sample_rate == 0 || sample_rate > INT_MAX ||
        channels == 0 || channels > 2)
        return AVERROR(EINVAL);
    pthread_mutex_lock(&player->mutex);
    if (player->snd_status == SND_EXITING)
        ret = AVERROR(ECANCELED);
    else if (player->input_type != INPUT_NONE || player->snd_status != SND_IDLE)
        ret = AVERROR(EBUSY);
    else {
        player->input_type = INPUT_PCM;
        player->input_rate = sample_rate;
        player->input_channels = channels;
        player->pcm_input_frames = 0;
        player->pcm_error = 0;
        player->pcm_session++;
        pthread_cond_broadcast(&player->ready);
    }
    pthread_mutex_unlock(&player->mutex);
    return ret;
}

static int make_deadline(struct timespec *deadline, int timeout_ms)
{
    if (timeout_ms < 0)
        return 0;
    if (clock_gettime(CLOCK_REALTIME, deadline) != 0)
        return AVERROR(errno);
    deadline->tv_sec += timeout_ms / 1000;
    deadline->tv_nsec += (long)(timeout_ms % 1000) * 1000000;
    if (deadline->tv_nsec >= 1000000000) {
        deadline->tv_sec++;
        deadline->tv_nsec -= 1000000000;
    }
    return 0;
}

int alsa_player_write_pcm(const int16_t *data, unsigned int frames, int timeout_ms)
{
    struct timespec deadline;
    unsigned long session;
    int ret;

    if (player == NULL || data == NULL || frames == 0 ||
        frames > ALSA_PLAYER_PCM_BLOCK_FRAMES)
        return AVERROR(EINVAL);
    ret = make_deadline(&deadline, timeout_ms);
    if (ret < 0)
        return ret;
    pthread_mutex_lock(&player->mutex);
    session = player->pcm_session;
    while (player->input_type == INPUT_PCM && player->pcm_session == session &&
           player->pcm_input_frames != 0 && player->snd_status != SND_EXITING &&
           player->snd_status != SND_CLOSING && player->snd_status != SND_MEDIA_CLOSE &&
           player->snd_status != SND_ERROR && ret == 0) {
        if (timeout_ms == 0)
            ret = EAGAIN;
        else if (timeout_ms < 0)
            ret = pthread_cond_wait(&player->ready, &player->mutex);
        else
            ret = pthread_cond_timedwait(&player->ready, &player->mutex, &deadline);
    }
    if (player->snd_status == SND_EXITING || player->snd_status == SND_CLOSING ||
        player->snd_status == SND_MEDIA_CLOSE)
        ret = AVERROR(ECANCELED);
    else if (player->input_type != INPUT_PCM || player->pcm_session != session)
        ret = player->pcm_error < 0 ? player->pcm_error : AVERROR(EPIPE);
    else if (player->snd_status == SND_ERROR)
        ret = AVERROR(EIO);
    else if (ret != 0)
        ret = AVERROR(ret);
    else {
        memcpy(player->pcm_input, data,
               (size_t)frames * player->input_channels * sizeof(int16_t));
        player->pcm_input_frames = frames;
        pthread_cond_broadcast(&player->ready);
    }
    pthread_mutex_unlock(&player->mutex);
    return ret;
}

/* 控制接口只发布调度目标，ALSA 操作和后续状态转换由音频线程执行。 */
static int request_status(SndStatus status)
{
    int ret = 0;

    if (player == NULL)
        return AVERROR(EINVAL);
    pthread_mutex_lock(&player->mutex);
    if (status == SND_EXITING) {
        player->snd_status = SND_EXITING;
        pthread_cond_broadcast(&player->ready);
    } else if (player->snd_status == SND_EXITING) {
        ret = AVERROR(ECANCELED);
    } else if (status == SND_MEDIA_CLOSE) {
        if (player->input_type == INPUT_NONE && player->snd_status == SND_IDLE)
            ret = 0;
        else if (player->snd_status != SND_CLOSING) {
            player->snd_status = SND_MEDIA_CLOSE;
            pthread_cond_broadcast(&player->ready);
        }
    } else if (player->input_type == INPUT_NONE) {
        ret = AVERROR(EINVAL);
    } else if (player->snd_status != SND_PLAYING && player->snd_status != SND_STOPPING) {
        ret = AVERROR(EBUSY);
    } else {
        player->snd_status = status;
        pthread_cond_broadcast(&player->ready);
    }
    pthread_mutex_unlock(&player->mutex);
    return ret;
}

int alsa_player_pause(void)
{
    return request_status(SND_STOPPING);
}

int alsa_player_resume(void)
{
    return request_status(SND_PLAYING);
}

int alsa_player_close_media(void)
{
    return request_status(SND_MEDIA_CLOSE);
}

int alsa_player_exit(void)
{
    return request_status(SND_EXITING);
}

/* snd status状态切换 */
/* 退出优先，CLOSING 和 MEDIA_CLOSE 只由对应的收尾分支结束。 */
static void snd_change_status(SndStatus expected, SndStatus next)
{
    pthread_mutex_lock(&player->mutex);
    if (player->snd_status != SND_EXITING &&
        (player->snd_status != SND_CLOSING || expected == SND_CLOSING) &&
        (player->snd_status != SND_MEDIA_CLOSE || expected == SND_MEDIA_CLOSE) &&
        (expected == SND_STATUS_ANY || player->snd_status == expected)) {
        player->snd_status = next;
        pthread_cond_broadcast(&player->ready);
    }
    pthread_mutex_unlock(&player->mutex);
}

/* 暂停时等待控制请求；排空期间使用有界等待，避免循环空转。 */
static int wait_snd_drain(SndStatus status, int timeout_ms)
{
    struct timespec deadline;
    int ret = make_deadline(&deadline, timeout_ms);

    if (ret < 0)
        return ret;
    pthread_mutex_lock(&player->mutex);
    while (player->snd_status == status && ret == 0) {
        if (timeout_ms < 0)
            ret = pthread_cond_wait(&player->ready, &player->mutex);
        else
            ret = pthread_cond_timedwait(&player->ready, &player->mutex, &deadline);
    }
    pthread_mutex_unlock(&player->mutex);
    return ret == ETIMEDOUT ? 0 : AVERROR(ret);
}

int alsa_player_stop_pcm(int timeout_ms)
{
    unsigned long session;
    int ret;

    if (player == NULL)
        return AVERROR(EINVAL);
    pthread_mutex_lock(&player->mutex);
    session = player->pcm_session;
    if (player->snd_status == SND_EXITING)
        ret = AVERROR(ECANCELED);
    else if (player->input_type == INPUT_NONE)
        ret = player->pcm_error;
    else if (player->input_type != INPUT_PCM)
        ret = AVERROR(EBUSY);
    else {
        player->snd_status = SND_CLOSING;
        pthread_cond_broadcast(&player->ready);
        ret = 1;
    }
    pthread_mutex_unlock(&player->mutex);
    if (ret <= 0)
        return ret;
    ret = wait_snd_drain(SND_CLOSING, timeout_ms);
    if (ret < 0)
        return ret;
    pthread_mutex_lock(&player->mutex);
    if (player->snd_status == SND_EXITING)
        ret = AVERROR(ECANCELED);
    else if (player->input_type == INPUT_PCM && player->pcm_session == session)
        ret = AVERROR(ETIMEDOUT);
    else if (player->pcm_session == session)
        ret = player->pcm_error;
    pthread_mutex_unlock(&player->mutex);
    return ret;
}

static int wait_for_source(void)//等待文件或 PCM 会话；1=可处理，0=停止
{
    int has_source;

    pthread_mutex_lock(&player->mutex);
    while (player->snd_status == SND_IDLE && player->input_type == INPUT_NONE)
        pthread_cond_wait(&player->ready, &player->mutex);
    has_source = player->snd_status == SND_IDLE && player->input_type != INPUT_NONE;
    pthread_mutex_unlock(&player->mutex);
    return has_source;
}

/* 取出一块外部 PCM；无数据时休眠，状态改变后返回主调度循环。 */
static int receive_pcm(void)
{
    size_t bytes;
    int ret = 0;

    pthread_mutex_lock(&player->mutex);
    while (player->snd_status == SND_PLAYING && player->pcm_input_frames == 0 && ret == 0)
        ret = pthread_cond_wait(&player->ready, &player->mutex);
    if (ret != 0) {
        pthread_mutex_unlock(&player->mutex);
        return AVERROR(ret);
    }
    if (player->snd_status != SND_PLAYING) {
        pthread_mutex_unlock(&player->mutex);
        return AVERROR(EAGAIN);
    }
    bytes = (size_t)player->pcm_input_frames * player->input_channels * sizeof(int16_t);
    av_fast_malloc(&player->output_data, &player->output_size, bytes);
    if (player->output_data == NULL) {
        pthread_mutex_unlock(&player->mutex);
        return AVERROR(ENOMEM);
    }
    memcpy(player->output_data, player->pcm_input, bytes);
    player->pcm_frames = player->pcm_input_frames;
    player->pcm_offset = 0;
    player->pcm_input_frames = 0;
    pthread_cond_broadcast(&player->ready);
    pthread_mutex_unlock(&player->mutex);
    return 0;
}

static int open_media(void)
{
    const AVCodec *codec;
    int ret;

    //打开输入文件，读取文件信息
    ret = avformat_open_input(&player->format_context, player->filename, NULL, NULL);
    if (ret < 0)
        goto fail;
    ret = avformat_find_stream_info(player->format_context, NULL);
    if (ret < 0)
        goto fail;

    //找到最合适的音频流
    player->audio_index = av_find_best_stream(player->format_context,
                                             AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (player->audio_index < 0) {
        ret = player->audio_index;
        goto fail;
    }

    //创建并打开解码器
    codec = avcodec_find_decoder(
        player->format_context->streams[player->audio_index]->codecpar->codec_id);
    if (codec == NULL) {
        ret = AVERROR_DECODER_NOT_FOUND;
        goto fail;
    }
    player->codec_context = avcodec_alloc_context3(codec);
    if (player->codec_context == NULL) {
        ret = AVERROR(ENOMEM);
        goto fail;
    }
    ret = avcodec_parameters_to_context(
        player->codec_context,
        player->format_context->streams[player->audio_index]->codecpar);
    if (ret < 0)
        goto fail;
    ret = avcodec_open2(player->codec_context, codec, NULL);
    if (ret < 0)
        goto fail;
    return ret;

fail:
    avcodec_free_context(&player->codec_context);
    avformat_close_input(&player->format_context);
    return ret;
}

/* 每送入一个压缩包，循环取完其可用的解码帧，再读取下一个包。 */
/* 每次最多接收一帧或读取一个包：1=取得 frame，0=解码结束，
 * -EAGAIN=本次未取得帧，返回主循环重新调度，其他负值=错误。
 * 此函数只负责读取及解码，不检查播放状态、不做格式转换，也不写 ALSA。
 */
static int decode_packet(void)
{
    int ret;

    ret = avcodec_receive_frame(player->codec_context, player->frame);
    if (ret == 0)
        return 1;
    if (ret == AVERROR_EOF)
        return 0;
    if (ret != AVERROR(EAGAIN))
        return ret;
    /* 已发送 NULL 后应持续输出直至 EOF，不再送入新的压缩包。 */
    if (player->decoder_flushing)
        return AVERROR_INVALIDDATA;

    //读取压缩数据包并解码
    ret = av_read_frame(player->format_context, player->packet);
    if (ret == AVERROR_EOF) {
        ret = avcodec_send_packet(player->codec_context, NULL);
        if (ret >= 0)
            player->decoder_flushing = 1;
    } else if (ret >= 0) {
        if (player->packet->stream_index != player->audio_index) {
            av_packet_unref(player->packet);
            return AVERROR(EAGAIN);
        }
        ret = avcodec_send_packet(player->codec_context, player->packet);
        av_packet_unref(player->packet);
    }
    return ret < 0 ? ret : AVERROR(EAGAIN);
}

/* 返回转换后的帧数；frame 为 NULL 时取出重采样器中剩余的 PCM。 */
/* 按 OUTPUT_RATE 和 OUTPUT_CHANNELS 转换为交错 S16，仅生成 PCM 数据。 */
static int convert_pcm(const AVFrame *frame)
{
    int output_samples = PERIOD_FRAMES;//输出的样本数
    int buffer_size;//输出的行大小
    int converted;//转换后的样本数

    if (frame != NULL) {
        int64_t samples;

        if (frame->sample_rate <= 0 || frame->channels <= 0)
            return AVERROR(EINVAL);
        if (player->swr_ctx == NULL) {
            int64_t input_layout = frame->channel_layout;

            if (input_layout == 0)
                input_layout = av_get_default_channel_layout(frame->channels);
            if (input_layout == 0)
                return AVERROR(EINVAL);
            /* 使用 FFmpeg 4.4 的声道布局及重采样接口。 */
            //swr_alloc参数：现有SwrContext上下文的指针， 输出通道布局， 输出通道样本， 输出采样率， 输入通道布局， 输入样本格式，输入采样率，日志偏移，父日志上下文
            player->swr_ctx = swr_alloc_set_opts(
                NULL, av_get_default_channel_layout(OUTPUT_CHANNELS),
                AV_SAMPLE_FMT_S16, OUTPUT_RATE, input_layout,
                (enum AVSampleFormat)frame->format, frame->sample_rate, 0, NULL);
            if (player->swr_ctx == NULL)
                return AVERROR(ENOMEM);
            converted = swr_init(player->swr_ctx);
            if (converted < 0)
                return converted;
        }

        //计算输出缓冲区所需要的样本数
        //第一个参数：计算重采样器内部需要缓存的大小，其中frame->nb_samples代表原始帧数据中样本数量，swr_get_delay(swr_ctx, frame->sample_rate)代表重采样器内部尚未输出的延迟样本数量
        //重采样滤波器需要缓存的原因是输入和输出的样本频率可能不同，因此需要上下文来确定将要输出的样本
        //第二个参数：输出采样率，代表最后交给ALSA经过转换的PCM数据的采样率
        //第三个参数：原始帧数据的采样率
        //第四个参数：向上取整，样本空间必须大于实际的样本数量
        samples = av_rescale_rnd(
            swr_get_delay(player->swr_ctx, frame->sample_rate) + frame->nb_samples,
            OUTPUT_RATE, frame->sample_rate, AV_ROUND_UP);
        if (samples < 0 || samples > INT_MAX)
            return AVERROR(EINVAL);
        output_samples = (int)samples;
        if (output_samples == 0)
            return 0;
    } else if (player->swr_ctx == NULL) {
        return 0;
    }

    buffer_size = av_samples_get_buffer_size(NULL, OUTPUT_CHANNELS,
                                             output_samples, AV_SAMPLE_FMT_S16, 1);
    if (buffer_size < 0)
        return buffer_size;

    //分配输出缓冲区
    /* 重用输出缓冲区，仅在容量不足时扩容。 */
    av_fast_malloc(&player->output_data, &player->output_size, buffer_size);
    if (player->output_data == NULL)
        return AVERROR(ENOMEM);

    //重采样，将frame中的数据转换为输出格式
    converted = swr_convert(player->swr_ctx, &player->output_data, output_samples,
                            frame != NULL ?
                            (const uint8_t **)frame->extended_data : NULL,
                            frame != NULL ? frame->nb_samples : 0);
    return converted;
}

/* 只写入已经转换好的 PCM；不读取文件、不解码、不重采样。 */
static int write_pcm(void)
{
    snd_pcm_sframes_t written;
    snd_pcm_uframes_t frames_to_write = player->pcm_frames; //需要写入的帧数
    //指定的格式为S16_LE，每个样本占用2个字节；单声道每帧2字节，双声道每帧4字节
    const size_t bytes_per_frame = sizeof(int16_t) * player->output_channels; //每帧的字节数
    uint8_t *data_ptr = player->output_data + player->pcm_offset * bytes_per_frame; //指向输出数据的指针

    //写入PCM数据到ALSA设备
    written = snd_pcm_writei(player->pcm_handle, data_ptr, frames_to_write);
    if (written > 0) {
        //更新剩余帧数和数据指针
        player->pcm_frames -= (snd_pcm_uframes_t)written;
        player->pcm_offset += (snd_pcm_uframes_t)written;
    }
    return (int)written;
}

/* 音频线程入口：持续等待文件或外部 PCM，会话结束后返回等待状态。 */
void *play_audio(void *arg)
{
    MediaPhase phase = MEDIA_DECODING;
    SndStatus recover_to = SND_PLAYING;
    int last_error = 0;
    int media_opened = 0;
    int opening_retries = 0;

    (void)arg;
    if (player == NULL)
        return NULL;
    for (;;) {
        SndStatus status;
        snd_pcm_state_t pcm_state;
        int ret;

        pthread_mutex_lock(&player->mutex);
        status = player->snd_status;
        pthread_mutex_unlock(&player->mutex);

        switch (status) {
        case SND_IDLE:
            if (wait_for_source())
                snd_change_status(SND_IDLE, SND_OPENING);
            break;

        case SND_OPENING:
            if (player->pcm_handle == NULL) {
                ret = alsa_init();
                if (ret < 0) {
                    last_error = ret;
                    snd_change_status(SND_STATUS_ANY, SND_ERROR);
                    break;
                }
                player->output_rate = 0;
                player->output_channels = 0;
            }
            if (player->input_type == INPUT_FILE && !media_opened) {
                ret = open_media();
                if (ret >= 0)
                    media_opened = 1;
            } else {
                ret = 0;
            }
            /* drain 后 ALSA 处于 SETUP，下一文件播放前重新 prepare。 */
            /* drop 同样回到 SETUP；首次配置已是 PREPARED 时跳过重复准备。 */
            if (ret >= 0) {
                ret = configure_output(
                    player->input_type == INPUT_PCM ? player->input_rate : OUTPUT_RATE,
                    player->input_type == INPUT_PCM ? player->input_channels : OUTPUT_CHANNELS);
            }
            if (ret < 0) {
                last_error = ret;
                recover_to = SND_OPENING;
                snd_change_status(SND_OPENING, SND_RECOVERING);
            } else {
                snd_change_status(SND_OPENING, SND_PLAYING);
            }
            break;

        case SND_PLAYING:
            pcm_state = snd_pcm_state(player->pcm_handle);
            if (pcm_state == SND_PCM_STATE_SETUP) {
                /* 从 SND_STOPPING（drop 暂停）恢复播放时重新 prepare，无缝续播当前会话。 */
                ret = snd_pcm_prepare(player->pcm_handle);
                if (ret < 0) {
                    last_error = ret;
                    recover_to = SND_PLAYING;
                    snd_change_status(SND_PLAYING, SND_RECOVERING);
                    break;
                }
            }
            if (pcm_state == SND_PCM_STATE_XRUN ||
                pcm_state == SND_PCM_STATE_SUSPENDED) {
                last_error = pcm_state == SND_PCM_STATE_XRUN ? -EPIPE : -ESTRPIPE;
                recover_to = SND_PLAYING;
                snd_change_status(SND_PLAYING, SND_RECOVERING);
                break;
            }

            if (player->pcm_frames > 0) {
                /* 原先的调用说明保留：目前由本线程先转换，再调用 write_pcm。 */
                //调用play_audio函数将解码后的PCM数据写入ALSA设备
                ret = write_pcm();
                if (ret == 0 || ret == -EAGAIN)
                    ret = snd_pcm_wait(player->pcm_handle, 20);
                if (ret < 0) {
                    last_error = ret;
                    recover_to = SND_PLAYING;
                    snd_change_status(SND_PLAYING, SND_RECOVERING);
                }
                break;
            }

            if (player->input_type == INPUT_PCM) {
                ret = receive_pcm();
                if (ret < 0 && ret != AVERROR(EAGAIN)) {
                    last_error = ret;
                    snd_change_status(SND_STATUS_ANY, SND_ERROR);
                }
                break;
            }

            if (phase == MEDIA_DECODING) {
                int samples;

                ret = decode_packet();
                if (ret == AVERROR(EAGAIN))
                    break;
                if (ret == 0) {
                    phase = MEDIA_RESAMPLER_DRAIN;
                    break;
                }
                if (ret < 0) {
                    last_error = ret;
                    snd_change_status(SND_STATUS_ANY, SND_ERROR);
                    break;
                }
                //处理解码后的PCM数据
                samples = convert_pcm(player->frame);
                av_frame_unref(player->frame);
                if (samples < 0) {
                    last_error = samples;
                    snd_change_status(SND_STATUS_ANY, SND_ERROR);
                } else {
                    player->pcm_frames = (snd_pcm_uframes_t)samples;
                    player->pcm_offset = 0;
                }
                break;
            }

            /* 文件结束后，依次输出解码器、重采样器和 ALSA 缓冲区中的尾部数据。 */
            /* 解码器尾部已由 decode_packet 在 EOF 时发送 NULL 包并取完。 */
            if (phase == MEDIA_RESAMPLER_DRAIN) {
                ret = convert_pcm(NULL);
                if (ret < 0) {
                    last_error = ret;
                    snd_change_status(SND_STATUS_ANY, SND_ERROR);
                } else {
                    player->pcm_frames = (snd_pcm_uframes_t)ret;
                    player->pcm_offset = 0;
                    if (ret == 0)
                        phase = MEDIA_OUTPUT_DRAIN;
                }
                break;
            }

            ret = snd_pcm_drain(player->pcm_handle);
            if (ret == -EAGAIN) {
                ret = wait_snd_drain(SND_PLAYING, 10);
                if (ret < 0) {
                    last_error = ret;
                    snd_change_status(SND_STATUS_ANY, SND_ERROR);
                }
            } else if (ret < 0) {
                fprintf(stderr, "snd_pcm_drain failed: %s\n", snd_strerror(ret));
                last_error = ret;
                recover_to = SND_PLAYING;
                snd_change_status(SND_PLAYING, SND_RECOVERING);
            } else {
                close_media();
                media_opened = 0;
                opening_retries = 0;
                phase = MEDIA_DECODING;
                snd_change_status(SND_STATUS_ANY, SND_IDLE);
            }
            break;

        case SND_STOPPING:
            /* 暂停当前播放：停止 PCM 写入与声卡 DMA（drop 回到 SETUP），保留当前媒体会话。 */
            pcm_state = snd_pcm_state(player->pcm_handle);
            if (pcm_state == SND_PCM_STATE_RUNNING ||
                pcm_state == SND_PCM_STATE_DRAINING) {
                ret = snd_pcm_drop(player->pcm_handle);
                if (ret < 0) {
                    last_error = ret;
                    recover_to = SND_STOPPING;
                    snd_change_status(SND_STOPPING, SND_RECOVERING);
                    break;
                }
            } else if (pcm_state == SND_PCM_STATE_XRUN ||
                       pcm_state == SND_PCM_STATE_SUSPENDED) {
                last_error = pcm_state == SND_PCM_STATE_XRUN ? -EPIPE : -ESTRPIPE;
                recover_to = SND_STOPPING;
                snd_change_status(SND_STOPPING, SND_RECOVERING);
                break;
            }
            ret = wait_snd_drain(SND_STOPPING, -1);
            if (ret < 0) {
                last_error = ret;
                snd_change_status(SND_STATUS_ANY, SND_ERROR);
            }
            break;

        case SND_RECOVERING: {//尝试恢复状态
            int need_reconfig;
            AlsaErrorAction action;

            if (recover_to == SND_OPENING && opening_retries >= OPENING_RETRY_MAX) {
                snd_change_status(SND_STATUS_ANY, SND_ERROR);
                break;
            }
            action = alsa_error_handle(&player->pcm_handle, last_error, &need_reconfig);
            //此时实际参数已丢失，需要重新configure_output，输出采样率和声道数清零，等待下一次配置
            if (need_reconfig) {
                player->output_rate = 0;
                player->output_channels = 0;
            }
            if (action == ALSA_ERR_RECOVERED && recover_to != SND_OPENING) {
                last_error = 0;
                snd_change_status(SND_RECOVERING, recover_to);
            } else if ((action == ALSA_ERR_RECOVERED || action == ALSA_ERR_RETRY_OPENING) &&
                       opening_retries < OPENING_RETRY_MAX) {//最多尝试OPENING_RETRY_MAX次
                opening_retries++;
                ret = wait_snd_drain(SND_RECOVERING, OPENING_RETRY_WAIT_MS);
                if (ret < 0) {
                    last_error = ret;
                    snd_change_status(SND_STATUS_ANY, SND_ERROR);
                } else {
                    last_error = 0;
                    snd_change_status(SND_RECOVERING, SND_OPENING);
                }
            } else {
                snd_change_status(SND_STATUS_ANY, SND_ERROR);
            }
            break;
        }

        case SND_ERROR:
            fprintf(stderr, "Audio playback failed (%s): %s\n",
                    player->filename != NULL ? player->filename : "PCM", av_err2str(last_error));
            pthread_mutex_lock(&player->mutex);
            if (player->input_type == INPUT_PCM)
                player->pcm_error = last_error;
            pthread_mutex_unlock(&player->mutex);
            if (player->pcm_handle != NULL)
                snd_pcm_drop(player->pcm_handle);
            close_media();
            media_opened = 0;
            opening_retries = 0;
            phase = MEDIA_DECODING;
            last_error = 0;
            snd_change_status(SND_STATUS_ANY, SND_IDLE);
            break;

        case SND_CLOSING:
            if (player->pcm_handle == NULL ||
                snd_pcm_state(player->pcm_handle) == SND_PCM_STATE_OPEN)
                ret = 0;
            else
                ret = snd_pcm_drop(player->pcm_handle);
            pthread_mutex_lock(&player->mutex);
            player->pcm_error = ret;
            pthread_mutex_unlock(&player->mutex);
            close_media();
            media_opened = 0;
            opening_retries = 0;
            phase = MEDIA_DECODING;
            snd_change_status(SND_CLOSING, SND_IDLE);
            break;

        case SND_MEDIA_CLOSE:
            /* 关闭当前媒体会话并停止声卡输出，清理后回到空闲等待新任务。 */
            if (player->pcm_handle != NULL &&
                snd_pcm_state(player->pcm_handle) != SND_PCM_STATE_OPEN)
                snd_pcm_drop(player->pcm_handle);
            close_media();
            media_opened = 0;
            opening_retries = 0;
            phase = MEDIA_DECODING;
            last_error = 0;
            snd_change_status(SND_MEDIA_CLOSE, SND_IDLE);
            break;

        case SND_EXITING:
        //退出音频线程
            if (player->pcm_handle != NULL)
                snd_pcm_drop(player->pcm_handle);
            close_media();
            /* 保留退出状态，拒绝新请求；pthread_join 后再销毁播放器。 */
            return NULL;

        default:
            last_error = AVERROR(EINVAL);
            snd_change_status(SND_STATUS_ANY, SND_ERROR);
            break;
        }
    }
}

/* 必须在播放线程退出并 pthread_join 完成后调用。 */
void alsa_player_deinit(void)
{
    if (player == NULL)
        return;
    close_media();
    if (player->pcm_handle != NULL) {
        snd_pcm_drop(player->pcm_handle);
        snd_pcm_close(player->pcm_handle);
    }
    av_freep(&player->output_data); //释放输出缓冲区
    av_frame_free(&player->frame);
    av_packet_free(&player->packet);
    pthread_cond_destroy(&player->ready);
    pthread_mutex_destroy(&player->mutex);
    av_freep(&player);
}
