#include "media.h"
#include "hls.h"
#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <QScopeGuard>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
}
QByteArray flvHeader() {
    return QByteArray::fromHex("464c5601050000000900000000");
}
static quint32 u24(const char *p) {
    auto b = reinterpret_cast<const uchar *>(p);
    return (b[0] << 16) | (b[1] << 8) | b[2];
}
int tagSize(const char *p) {
    return int(u24(p + 1)) + 15;
}
qint64 stamp(const char *p) {
    return u24(p + 4) | (quint32(uchar(p[7])) << 24);
}
static void writeStamp(char *a, qint64 t) {
    a[4] = char(t >> 16);
    a[5] = char(t >> 8);
    a[6] = char(t);
    a[7] = char(t >> 24);
}
void retime(QByteArray &a, qint64 t) {
    writeStamp(a.data(), t);
}
bool configTag(QByteArrayView a) {
    if (a.size() < 17)
        return false;
    auto b = uchar(a[11]);
    if (a[0] == 8)
        return (b >> 4) == 10 && !a[12];
    if (a[0] != 9)
        return false;
    if (b & 128)
        return (b & 15) == 0;
    return ((b & 15) == 7 || (b & 15) == 12) && !a[12];
}
bool keyTag(QByteArrayView a) {
    if (a.size() < 17 || a[0] != 9 || configTag(a))
        return false;
    auto b = uchar(a[11]);
    return ((b >> 4) & 7) == 1 && ((b & 128) ? ((b & 15) == 1 || (b & 15) == 3) : uchar(a[12]) == 1);
}
Ring::Ring(QString directory) : dir(std::move(directory)) {
    QDir().mkpath(dir);
}
Ring::~Ring() {
    finish();
    writer.close();
    slices.clear();
    QDir().rmdir(dir);
}
void Ring::wake() {
    changed.notify_all();
}
void Ring::finish() {
    std::lock_guard guard(lock);
    stopped = true;
    wake();
}
void Ring::retain(bool active) {
    std::lock_guard guard(lock);
    keep = active;
}
qint64 Ring::first() {
    std::lock_guard guard(lock);
    return slices.empty() ? 0 : slices.front()->time;
}
qint64 Ring::last() {
    std::lock_guard guard(lock);
    return edge;
}
qint64 Ring::total() {
    std::lock_guard guard(lock);
    return count;
}
bool Ring::publish() {
    if (!writer.isOpen())
        return true;
    if (!writer.flush())
        return false;
    std::deque<std::shared_ptr<Slice>> expired;
    std::lock_guard guard(lock);
    if (!slices.empty()) {
        count += written - slices.back()->length;
        slices.back()->length = written;
        edge = pendingTime;
        while (!keep && slices.size() > 1 && slices.front()->time < edge - 600000) {
            expired.push_back(slices.front());
            slices.pop_front();
        }
    }
    wake();
    return true;
}
bool Ring::append(QByteArrayView tag, bool boundary, const QByteArray &config, int epoch, qint64 time) {
    if (tag.size() < 15)
        return false;
    if (boundary) {
        if (!publish())
            return false;
        writer.close();
        auto s = std::make_shared<Slice>();
        s->id = nextId++;
        s->time = time;
        s->config = config;
        s->epoch = epoch;
        s->path = dir + "/" + QString::number(s->id) + ".flvpart";
        writer.setFileName(s->path);
        if (!writer.open(QIODevice::WriteOnly))
            return false;
        written = 0;
        std::deque<std::shared_ptr<Slice>> expired;
        std::lock_guard guard(lock);
        s->origin = count;
        slices.push_back(s);
        while (!keep && slices.size() > 1 && slices.front()->time < time - 600000) {
            expired.push_back(slices.front());
            slices.pop_front();
        }
    }
    if (!writer.isOpen())
        return true;
    char header[11];
    memcpy(header, tag.data(), sizeof(header));
    writeStamp(header, time);
    const auto body = tag.sliced(sizeof(header));
    if (writer.write(header, sizeof(header)) != sizeof(header) ||
        writer.write(body.data(), body.size()) != body.size())
        return false;
    written += tag.size();
    pendingTime = std::max(pendingTime, time);
    return true;
}
Cursor Ring::locate(qint64 time) {
    std::lock_guard guard(lock);
    Cursor c;
    for (auto &s : slices) {
        if (c.id && s->time > time)
            break;
        c.id = s->id;
        c.total = s->origin;
        c.time = s->time;
    }
    return c;
}
bool Ring::locateByte(qint64 offset, Cursor &c) {
    std::lock_guard guard(lock);
    if (slices.empty() || offset < slices.front()->origin || offset > count)
        return false;
    auto it = std::upper_bound(slices.begin(), slices.end(), offset,
                               [](qint64 pos, const auto &s) { return pos < s->origin; });
    const auto &s = *std::prev(it);
    c = {s->id, offset - s->origin, offset, s->epoch, s->time};
    return true;
}
bool Ring::next(Cursor &c, RingReadFile &reader, Block &out, const std::atomic_bool &cancel,
                const std::atomic<qint64> *end) {
    reader.failed = false;
    std::shared_ptr<Slice> s;
    qint64 amount = 0;
    {
        std::unique_lock guard(lock);
        for (;;) {
            if (cancel.load() || (end && c.total >= end->load()))
                return false;
            if (!slices.empty()) {
                if (!c.id || c.id < slices.front()->id) {
                    c = {slices.front()->id, 0, slices.front()->origin, -1};
                }
                auto index = c.id - slices.front()->id;
                if (index >= 0 && index < qint64(slices.size())) {
                    s = slices[size_t(index)];
                    amount = s->length - c.pos;
                    if (amount > 0)
                        break;
                    if (index + 1 < qint64(slices.size())) {
                        ++c.id;
                        c.pos = 0;
                        continue;
                    }
                }
            }
            if (stopped)
                return false;
            changed.wait_for(guard, std::chrono::milliseconds(100));
        }
    }
    amount = std::min<qint64>(amount, 256 * 1024);
    if (end)
        amount = std::min(amount, end->load() - c.total);
    if (amount <= 0)
        return false;
    auto &f = reader.file;
    if (reader.slice != s) {
        f.close();
        reader.slice = s;
        f.setFileName(s->path);
    }
    if ((!f.isOpen() && !f.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) ||
        (f.pos() != c.pos && !f.seek(c.pos))) {
        reader.failed = true;
        return false;
    }
    out.first = c.pos == 0;
    out.epoch = s->epoch;
    out.time = s->time;
    out.config = s->config;
    out.bytes = f.read(amount);
    if (out.bytes.size() != amount) {
        reader.failed = true;
        return false;
    }
    c.pos += amount;
    c.total += amount;
    c.epoch = s->epoch;
    return true;
}

struct Ingest::Feed {
    QNetworkReply *reply = nullptr;
    QUrl url;
    QString room;
    QByteArray agent;
    QByteArray input, video, audio;
    bool header = false, accepted = false, changed = false;
    bool recovering = false, reportedLoss = false;
    Plan plan;
    quint64 source = 0;
    QString error;
    double fps = 0;
    qint64 bytes = 0, frameStart = -1, frames = 0, pictureDts = -1;
    QElapsedTimer rate, age, pictureAge, recoveryAge;
    std::deque<QByteArray> buffered;
    qsizetype bufferedBytes = 0;

    int stallMs() const { return plan.hls ? 3500 : 450; }
    qint64 idleMs() const { return pictureAge.isValid() ? pictureAge.elapsed() : age.elapsed(); }

    void buffer(QByteArrayView tag) {
        buffered.push_back(tag.toByteArray());
        bufferedBytes += tag.size();
        while (!buffered.empty() && (bufferedBytes > (12 << 20) || buffered.size() > 2048 ||
               stamp(tag.data()) - stamp(buffered.front().data()) > 6000)) {
            bufferedBytes -= buffered.front().size();
            buffered.pop_front();
        }
    }
};
// FLV sequence headers carry the decoder configuration. Parse one complete access
// unit per handover on the ingest thread, without creating a video decoder.
static QSize incomingSize(const QByteArray &config, QByteArrayView key) {
    constexpr int payload = 16; // FLV header (11) + AVC packet header or extended FourCC (5)
    if (config.size() <= payload + 4 || key.size() <= payload + 4)
        return {};
    const auto flags = uchar(config[11]);
    const bool extended = flags & 0x80;
    AVCodecID codec = AV_CODEC_ID_NONE;
    if (extended) {
        const auto code = QByteArrayView(config).sliced(12, 4);
        if (code == "hvc1" || code == "hev1")
            codec = AV_CODEC_ID_HEVC;
        else if (code == "avc1")
            codec = AV_CODEC_ID_H264;
    } else if ((flags & 15) == 7 || (flags & 15) == 12) {
        codec = (flags & 15) == 7 ? AV_CODEC_ID_H264 : AV_CODEC_ID_HEVC;
    }
    const int start = payload + (extended && (uchar(key[11]) & 15) == 1 ? 3 : 0);
    if (codec == AV_CODEC_ID_NONE || key.size() <= start + 4)
        return {};
    auto parser = av_parser_init(codec);
    auto context = avcodec_alloc_context3(nullptr);
    auto cleanup = qScopeGuard([&] {
        if (parser)
            av_parser_close(parser);
        avcodec_free_context(&context);
    });
    if (!parser || !context)
        return {};
    context->codec_id = codec;
    context->codec_type = AVMEDIA_TYPE_VIDEO;
    context->extradata_size = int(config.size()) - payload - 4;
    context->extradata = static_cast<uint8_t *>(av_mallocz(context->extradata_size + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!context->extradata)
        return {};
    memcpy(context->extradata, config.constData() + payload, context->extradata_size);
    auto packet = key.sliced(start, key.size() - start - 4).toByteArray();
    const int length = int(packet.size());
    packet.append(AV_INPUT_BUFFER_PADDING_SIZE, '\0');
    uint8_t *out = nullptr;
    int outLength = 0;
    parser->flags |= PARSER_FLAG_COMPLETE_FRAMES;
    av_parser_parse2(parser, context, &out, &outLength, reinterpret_cast<const uint8_t *>(packet.constData()),
                     length, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
    return QSize(parser->width, parser->height);
}
void Ingest::cancel(FeedPtr &slot) {
    if (auto feed = std::exchange(slot, {}))
        feed->reply->abort();
}
void Ingest::halt() {
    if (monitor)
        monitor->stop();
    cancel(standby);
    cancel(pending);
    cancel(current);
    lastVideo.clear();
    previousVideo.clear();
    lastAudio.clear();
    status.clear();
    emit routeStatus({}, false);
}
void Ingest::setDualLine(bool enabled) {
    if (dualLine == enabled)
        return;
    dualLine = enabled;
    if (!enabled) {
        cancel(standby);
        lastVideo.clear();
        previousVideo.clear();
        lastAudio.clear();
    }
    retryStandby = QDeadlineTimer(0);
    standbyFailures = 0;
    maintain();
}
void Ingest::start(QUrl url, QString room, Plan plan, quint64 source, QByteArray agent) {
    cancel(standby);
    cancel(pending);
    nextStandby = standbyFailures = 0;
    retryStandby = QDeadlineTimer(0);
    pending = open(url, room, std::move(plan), source, agent);
    maintain();
}
Ingest::FeedPtr Ingest::open(QUrl url, QString room, Plan plan, quint64 source, QByteArray agent) {
    if (!net)
        net = new QNetworkAccessManager(this);
    QNetworkRequest req(url);
    req.setTransferTimeout(8000);
    req.setRawHeader("Referer", ("https://live.bilibili.com/" + room).toUtf8());
    req.setRawHeader("User-Agent", agent);
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    auto f = std::make_shared<Feed>();
    f->url = url;
    f->room = room;
    f->agent = agent;
    f->reply = plan.hls ? static_cast<QNetworkReply *>(new HlsReply(url, room, agent, net)) : net->get(req);
    f->reply->setReadBufferSize(2 << 20);
    f->plan = std::move(plan);
    f->source = source;
    f->rate.start();
    f->age.start();
    QTimer::singleShot(15000, f->reply, [this, f] {
        if (f == pending && !f->accepted && !f->recovering) {
            f->error = "等待直播关键帧超时";
            f->reply->abort();
        }
    });
    connect(f->reply, &QIODevice::readyRead, this, [this, f] {
        if (f == pending || f == current || f == standby)
            consume(f);
    });
    connect(f->reply, &QNetworkReply::finished, this, [this, f] {
        finished(f);
        f->reply->deleteLater();
    });
    return f;
}
void Ingest::finished(const FeedPtr &f) {
    if (f == standby) {
        standby.reset();
        if (f->pictureAge.isValid() && f->age.elapsed() >= 10000)
            standbyFailures = 0;
        retryStandby = QDeadlineTimer(2000 << standbyFailures);
        standbyFailures = std::min(4, standbyFailures + 1);
        return;
    }
    bool active = f == current;
    if (!active && f != pending)
        return;
    (active ? current : pending).reset();
    if (standby) {
        auto replacement = pending = std::exchange(standby, {});
        replacement->recovering = true;
        replacement->recoveryAge.start();
        retryStandby = QDeadlineTimer(2000);
        if (takeBuffered(replacement))
            return;
        if (active) {
            replacement->reportedLoss = true;
            emit interrupted(f->source);
        }
        QTimer::singleShot(15000, replacement->reply, [this, replacement] {
            if (replacement == pending && replacement->recovering) {
                replacement->error = "等待备用线路关键帧超时";
                replacement->reply->abort();
            }
        });
        return;
    }
    if (active)
        emit interrupted(f->source);
    if (!active || !pending) {
        auto reason = f->error.isEmpty()
            ? QString("直播流中断（HTTP %1 / %2）")
                  .arg(f->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()).arg(int(f->reply->error()))
            : f->error;
        emit failed(f->source, reason, current != nullptr);
    }
}
void Ingest::maintain() {
    auto lead = pending ? pending : current;
    QString state;
    bool bothStalled = false;
    if (dualLine && lead) {
        if (!monitor) {
            monitor = new QTimer(this);
            monitor->setInterval(100);
            connect(monitor, &QTimer::timeout, this, &Ingest::maintain);
        }
        if (!monitor->isActive())
            monitor->start();
        const int stallMs = lead->stallMs();
        if (standby) {
            auto backup = standby;
            // A connected CDN can stop producing pictures while still sending bytes.
            if (backup->idleMs() > 15000 || (backup->video.isEmpty() && backup->age.elapsed() > 15000))
                backup->reply->abort();
            else if (backup->idleMs() < stallMs) {
                const auto idle = pending ? lead->age.elapsed() : lead->idleMs();
                constexpr int earlyLeadMs = 200;
                if (idle >= stallMs)
                    takeBuffered(backup);
                else if (!pending && !lead->plan.hls && idle >= earlyLeadMs)
                    takeBuffered(backup, earlyLeadMs);
            }
        } else if (lead->recovering) {
            takeBuffered(lead);
        } else if (!(pending && current) && retryStandby.hasExpired()) {
            const auto &urls = lead->plan.urls;
            for (qsizetype i = 0; i < urls.size(); ++i) {
                nextStandby %= urls.size();
                auto url = QUrl(urls[nextStandby++]);
                if (url.isValid() && !url.isEmpty() && !url.matches(lead->url, QUrl::RemoveFragment)) {
                    standby = open(url, lead->room, lead->plan, lead->source, lead->agent);
                    break;
                }
            }
            if (!standby) {
                state = "单线路";
                monitor->stop();
            }
        }
        if (current == lead && lead->idleMs() > 15000 && monitor->isActive())
            lead->reply->abort();
        if (standby) {
            bothStalled = current && current->pictureAge.isValid() && standby->pictureAge.isValid() &&
                          current->idleMs() >= stallMs && standby->idleMs() >= stallMs;
            if (bothStalled)
                state = "双线均未收到新画面";
            else
                state = standby->pictureAge.isValid() && standby->idleMs() < stallMs &&
                        !standby->video.isEmpty() && !standby->buffered.empty() ? "备线已缓冲" : "备线准备中";
        } else if (state.isEmpty())
            state = "备线准备中";
    } else if (monitor) {
        monitor->stop();
    }
    if (state != status) {
        status = state;
        emit routeStatus(status, bothStalled);
    }
}
void Ingest::activate(const FeedPtr &f) {
    const bool promoteStandby = standby == f;
    if (promoteStandby)
        standby.reset();
    if (pending == f)
        pending.reset();
    else
        cancel(pending);
    auto old = std::exchange(current, f);
    if (old && old != f) {
        if (promoteStandby) {
            // A stalled socket can recover. Keep it warm for a second outage.
            old->accepted = old->changed = old->reportedLoss = false;
            standby = std::move(old);
        } else {
            old->reply->abort();
        }
    }
    f->accepted = true;
    f->recovering = false;
    f->bytes = 0;
    f->rate.restart();
}
// Replicas can carry identical encoded packets with different FLV clock origins.
// The four DTS bytes are the only bytes excluded from this comparison.
static bool samePacket(QByteArrayView a, QByteArrayView b) {
    return a.size() == b.size() && a.size() >= 15 && a.first(4) == b.first(4) && a.sliced(8) == b.sliced(8);
}
bool Ingest::takeBuffered(FeedPtr f, int requiredLeadMs) {
    if (f->buffered.empty() || f->video.isEmpty())
        return false;
    if (!f->pictureAge.isValid() || f->idleMs() > 2 * f->stallMs())
        return false;
    const bool sameSource = epoch && writtenSource == f->source;
    const bool compatible = sameSource && lastConfig == f->video + f->audio && !lastVideo.isEmpty();
    const auto &packets = f->buffered;
    auto anchor = packets.end(), shifted = packets.end(), prior = packets.end(), key = packets.end();
    bool ambiguous = false;
    qint64 lastVideoDts = lastVideo.isEmpty() ? -1 : stamp(lastVideo.data());
    const auto edge = std::max({lastSourceTime, lastAudioDts, lastVideoDts});
    const bool comparable = sameSource && qAbs(f->pictureDts - edge) < 12000;
    const bool waited = f->recovering ? f->recoveryAge.elapsed() >= 3000 : current && current->idleMs() >= 4000;
    for (auto it = packets.begin(); it != packets.end(); ++it) {
        if (compatible && it->front() == 9) {
            if (*it == lastVideo)
                anchor = it;
            else if (prior != packets.end() && samePacket(*it, lastVideo) && samePacket(*prior, previousVideo) &&
                     stamp(it->data()) - stamp(prior->data()) == lastVideoDts - stamp(previousVideo.data())) {
                ambiguous |= shifted != packets.end();
                shifted = it;
            }
            prior = it;
        }
        if (keyTag(*it)) {
            if (!comparable)
                key = it; // Independent clocks: resume at the most recent complete keyframe.
            else if (key == packets.end() && stamp(it->data()) > edge)
                key = it;
        }
    }
    if (anchor == packets.end() && !ambiguous)
        anchor = shifted;
    bool exact = anchor != packets.end();
    if (exact && current && f->pictureDts <= stamp(anchor->data()))
        return false;
    const auto delta = exact ? stamp(anchor->data()) - lastVideoDts : 0;
    qsizetype audioIndex = -1;
    if (exact && lastAudioDts >= 0) {
        auto audio = std::find_if(packets.begin(), packets.end(), [&](const QByteArray &p) {
            return p.front() == 8 && stamp(p.data()) == lastAudioDts + delta && samePacket(p, lastAudio);
        });
        exact = audio != packets.end();
        audioIndex = std::distance(packets.begin(), audio);
    }
    // Before the normal stall timeout, only switch for a proven, lossless lead.
    if (requiredLeadMs && (!exact || f->pictureDts - stamp(anchor->data()) < requiredLeadMs))
        return false;
    if (!exact && key == packets.end()) {
        // Let lagging replicas catch up first. An independent clock can also
        // resemble a slightly older stream, so bound the wait for overlap.
        if (waited) {
            const auto latest = std::find_if(packets.rbegin(), packets.rend(), [](const auto &p) { return keyTag(p); });
            if (latest != packets.rend())
                key = std::prev(latest.base());
        }
        if (key == packets.end())
            return false;
    }
    auto first = exact ? 0 : std::distance(packets.begin(), key);
    auto matched = std::distance(packets.begin(), anchor);
    const bool restore = f->reportedLoss;
    const auto previousEdge = lastTime;
    auto buffered = std::move(f->buffered);
    f->bufferedBytes = 0;
    activate(f);
    retryStandby = QDeadlineTimer(2000);
    standbyFailures = 0;
    if (exact) {
        base += delta;
        lastSourceTime += delta;
        if (lastAudioDts >= 0)
            lastAudioDts += delta;
        if (delta) {
            retime(lastVideo, lastVideoDts + delta);
            retime(previousVideo, stamp(previousVideo.data()) + delta);
            if (!lastAudio.isEmpty())
                retime(lastAudio, lastAudioDts);
        }
    } else {
        f->changed = true;
    }
    for (auto i = first; i < qsizetype(buffered.size()); ++i) {
        const auto &tag = buffered[i];
        if (exact && i <= (tag.front() == 9 ? matched : audioIndex))
            continue;
        if (!writeMedia(f, tag))
            return true;
    }
    if (publish(f)) {
        if (exact && restore)
            emit ready(f->source, f->plan, pixels, f->fps, lastTime);
        if (sameSource)
            emit routeSwitched(f->source, previousEdge);
    }
    return true;
}
bool Ingest::publish(const FeedPtr &f) {
    if (ring->publish())
        return true;
    f->error = "回看缓存写入失败";
    f->reply->abort();
    return false;
}
bool Ingest::writeMedia(const FeedPtr &f, QByteArrayView tag) {
    const bool key = keyTag(tag);
    const auto dts = stamp(tag.data());
    bool joining = !f->accepted || f->changed;
    if (joining) {
        if (!key || f->video.isEmpty())
            return true;
        if (!f->accepted && current && current != f && lastSourceTime >= dts &&
            lastSourceTime - dts < 12000 && f->age.elapsed() < 6000)
            return true;
        if (!f->accepted)
            activate(f);
        base = dts;
        origin = epoch ? lastTime + 1 : 0;
        auto config = f->video + f->audio;
        if (!epoch || lastQuality != f->plan.qn || lastConfig != config)
            ++epoch;
        lastQuality = f->plan.qn;
        lastConfig = config;
        writtenSource = f->source;
        lastVideo.clear();
        previousVideo.clear();
        lastAudio.clear();
        lastAudioDts = -1;
        f->changed = false;
    }
    if (tag[0] == 8) {
        lastAudioDts = dts;
        if (dualLine)
            lastAudio = tag.toByteArray();
    } else if (dualLine) {
        previousVideo = std::move(lastVideo);
        lastVideo = tag.toByteArray();
    }
    lastSourceTime = dts;
    auto time = origin + std::max<qint64>(0, dts - base);
    lastTime = std::max(time, lastTime);
    if (!ring->append(tag, key, lastConfig, epoch, time)) {
        f->error = "回看缓存写入失败";
        f->reply->abort();
        return false;
    }
    if (joining) {
        if (!publish(f))
            return false;
        pixels = incomingSize(f->video, tag);
        emit ready(f->source, f->plan, pixels, f->fps, time);
    }
    return true;
}
void Ingest::consume(const FeedPtr &f) {
    auto r = f->reply;
    const auto previous = f->input.size();
    const auto available = r->bytesAvailable();
    if (available <= 0)
        return;
    f->input.resizeForOverwrite(previous + available);
    auto received = r->read(f->input.data() + previous, available);
    if (received < 0) {
        r->abort();
        return;
    }
    f->input.resize(previous + received);
    f->bytes += received;
    if (!f->header) {
        if (f->input.size() < 13)
            return;
        auto n = qFromBigEndian<quint32>(f->input.constData() + 5);
        if (!f->input.startsWith("FLV") || n < 9 || n > 4096) {
            r->abort();
            return;
        }
        if (f->input.size() < n + 4)
            return;
        f->input.remove(0, n + 4);
        f->header = true;
    }
    int off = 0;
    while (f->input.size() - off >= 15) {
        const char *p = f->input.constData() + off;
        int n = tagSize(p);
        if (n > 12 * 1024 * 1024) {
            r->abort();
            return;
        }
        if (f->input.size() - off < n)
            break;
        if (qFromBigEndian<quint32>(p + n - 4) != quint32(n - 4)) {
            r->abort();
            return;
        }
        const QByteArrayView tag(p, n);
        off += n;
        if (tag[0] != 8 && tag[0] != 9)
            continue;
        if (configTag(tag)) {
            auto &header = tag[0] == 8 ? f->audio : f->video;
            auto next = tag.toByteArray();
            retime(next, 0);
            if (header != next) {
                header = std::move(next);
                f->changed = f->accepted;
                f->buffered.clear();
                f->bufferedBytes = 0;
            }
            continue;
        }
        if (tag[0] == 9) {
            auto t = stamp(tag.data());
            if (t != f->pictureDts) {
                f->pictureAge.start();
                f->pictureDts = t;
            }
            if (f->frameStart < 0)
                f->frameStart = t;
            else if (t - f->frameStart >= 1500) {
                f->fps = 1000. * f->frames / (t - f->frameStart);
                if (f == current)
                    emit frameRate(f->fps);
                f->frameStart = t;
                f->frames = 0;
            }
            ++f->frames;
        }
        if (f == standby || f->recovering)
            f->buffer(tag);
        else if (!writeMedia(f, tag))
            return;
    }
    f->input.remove(0, off);
    if (f->recovering)
        takeBuffered(f);
    if (f != current || !publish(f))
        return;
    if (f->rate.elapsed() >= 1500) {
        emit bitrate(f->bytes * 0.008 / f->rate.elapsed());
        f->bytes = 0;
        f->rate.restart();
    }
}
