#include "hls.h"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/packet.h>
#include <libavutil/opt.h>
}
#include <memory>
#include <cstring>
#include <vector>
HlsReply::HlsReply(QUrl url, QString room, QByteArray agent, QObject *owner) : QNetworkReply(owner) {
    setUrl(url);
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    thread = std::thread([this, u = url.toEncoded(), ref = ("https://live.bilibili.com/" + room).toUtf8(),
                          agent = std::move(agent)] {
        auto rc = remux(u, ref, agent);
        QMetaObject::invokeMethod(
            this,
            [this, rc] {
                if (rc < 0 && !canceled)
                    setError(QNetworkReply::ProtocolFailure, QString("HLS 读取失败 (%1)").arg(rc));
                setFinished(true);
                emit readyRead();
                emit finished();
            },
            Qt::QueuedConnection);
    });
}
HlsReply::~HlsReply() {
    abort();
    if (thread.joinable())
        thread.join();
}
void HlsReply::abort() {
    canceled = true;
    writable.notify_all();
}
qint64 HlsReply::bytesAvailable() const {
    std::lock_guard g(mutex);
    return pending.size() + QIODevice::bytesAvailable();
}
qint64 HlsReply::readData(char *dst, qint64 len) {
    std::lock_guard g(mutex);
    auto n = std::min<qint64>(len, pending.size());
    if (n)
        memcpy(dst, pending.data(), n);
    pending.remove(0, n);
    writable.notify_one();
    return n;
}
int HlsReply::push(const uint8_t *buf, int size) {
    std::unique_lock g(mutex);
    writable.wait(g, [&] { return canceled || pending.size() < 2 * 1024 * 1024; });
    if (canceled)
        return AVERROR_EXIT;
    pending.append(reinterpret_cast<const char *>(buf), size);
    if (!notified) {
        notified = true;
        QMetaObject::invokeMethod(
            this,
            [this] {
                {
                    std::lock_guard g(mutex);
                    notified = false;
                }
                emit readyRead();
            },
            Qt::QueuedConnection);
    }
    return size;
}
int HlsReply::remux(QByteArray url, QByteArray referer, const QByteArray &agent) {
    av_log_set_level(AV_LOG_QUIET);
    AVFormatContext *input = avformat_alloc_context(), *output = nullptr;
    AVIOContext *io = nullptr;
    AVPacket *pkt = nullptr;
    if (!input)
        return AVERROR(ENOMEM);
    input->interrupt_callback = {[](void *p) -> int { return static_cast<HlsReply *>(p)->canceled.load(); },
                                 this};
    AVDictionary *options = nullptr;
    av_dict_set(&options, "protocol_whitelist", "http,https,tcp,tls,crypto", 0);
    av_dict_set(&options, "rw_timeout", "8000000", 0);
    av_dict_set(&options, "user_agent", agent.constData(), 0);
    av_dict_set(&options, "referer", referer.constData(), 0);
    av_dict_set(&options, "live_start_index", "-2", 0);
    av_dict_set(&options, "tls_verify", "1", 0);
    int rc = avformat_open_input(&input, url.constData(), av_find_input_format("hls"), &options);
    av_dict_free(&options);
    auto work = [&]() -> int {
        if (rc < 0)
            return rc;
        if ((rc = avformat_find_stream_info(input, nullptr)) < 0)
            return rc;
        if ((rc = avformat_alloc_output_context2(&output, nullptr, "flv", nullptr)) < 0)
            return rc;
        std::vector<int> map(input->nb_streams, -1);
        bool video = false, audio = false;
        for (unsigned i = 0; i < input->nb_streams; ++i) {
            auto in = input->streams[i];
            auto type = in->codecpar->codec_type;
            if (type == AVMEDIA_TYPE_VIDEO && !video)
                video = true;
            else if (type == AVMEDIA_TYPE_AUDIO && !audio)
                audio = true;
            else {
                in->discard = AVDISCARD_ALL;
                continue;
            }
            auto out = avformat_new_stream(output, nullptr);
            if (!out)
                return AVERROR(ENOMEM);
            if ((rc = avcodec_parameters_copy(out->codecpar, in->codecpar)) < 0)
                return rc;
            out->codecpar->codec_tag = 0;
            out->time_base = in->time_base;
            map[i] = out->index;
        }
        if (!video)
            return AVERROR_STREAM_NOT_FOUND;
        auto buffer = static_cast<unsigned char *>(av_malloc(32768));
        if (!buffer)
            return AVERROR(ENOMEM);
        io = avio_alloc_context(
            buffer, 32768, 1, this, nullptr,
            [](void *p, const uint8_t *b, int n) { return static_cast<HlsReply *>(p)->push(b, n); }, nullptr);
        if (!io) {
            av_free(buffer);
            return AVERROR(ENOMEM);
        }
        output->pb = io;
        output->flags |= AVFMT_FLAG_CUSTOM_IO | AVFMT_FLAG_FLUSH_PACKETS;
        av_dict_set(&options, "flvflags", "no_duration_filesize", 0);
        rc = avformat_write_header(output, &options);
        av_dict_free(&options);
        if (rc < 0)
            return rc;
        pkt = av_packet_alloc();
        if (!pkt)
            return AVERROR(ENOMEM);
        while (!canceled && (rc = av_read_frame(input, pkt)) >= 0) {
            auto i = pkt->stream_index;
            if (i >= 0 && i < int(map.size()) && map[i] >= 0) {
                auto out = output->streams[map[i]];
                av_packet_rescale_ts(pkt, input->streams[i]->time_base, out->time_base);
                pkt->pos = -1;
                pkt->stream_index = map[i];
                rc = av_interleaved_write_frame(output, pkt);
            }
            av_packet_unref(pkt);
            if (rc < 0)
                break;
        }
        if (!canceled)
            av_write_trailer(output);
        return rc;
    };
    int result = work();
    av_packet_free(&pkt);
    if (output)
        avformat_free_context(output);
    if (io) {
        av_freep(&io->buffer);
        avio_context_free(&io);
    }
    if (input)
        avformat_close_input(&input);
    return result;
}
