#include "record.h"
#include "store.h"
#include <QtEndian>
#include <cstring>
#include <windows.h>
QString sideBase(QString path) {
    return QFileInfo(path).absolutePath() + "/" + QFileInfo(path).completeBaseName() + ".dm";
}
static QByteArray be32(quint32 n) {
    QByteArray a(4, 0);
    qToBigEndian(n, a.data());
    return a;
}
static QByteArray be64(quint64 n) {
    QByteArray a(8, 0);
    qToBigEndian(n, a.data());
    return a;
}
static QByteArray number(double n) {
    quint64 bits;
    memcpy(&bits, &n, 8);
    return be64(bits);
}
struct Keyframe {
    qint64 ms, pos;
};
static QByteArray metadata(double duration, double bytes, const QList<Keyframe> &keys = {}, int capacity = 0,
                           double fps = 0) {
    QByteArray payload = QByteArray::fromHex("02000a") + "onMetaData" + QByteArray::fromHex("08") +
                         be32((capacity ? 4 : 2) + (fps > 0));
    payload += QByteArray::fromHex("00086475726174696f6e00") + number(duration) +
               QByteArray::fromHex("000866696c6573697a6500") + number(bytes);
    if (fps > 0)
        payload += QByteArray::fromHex("00096672616d657261746500") + number(fps);
    if (capacity) {
        payload += QByteArray::fromHex("00096b65796672616d657303");
        // Bound the front-of-file index even for an unusually short GOP.
        int maxKeys = (capacity - 192) / 18;
        qsizetype stride = std::max<qsizetype>(1, (keys.size() + maxKeys - 1) / maxKeys);
        quint32 count = quint32((keys.size() + stride - 1) / stride);
        for (bool times : {false, true}) {
            payload += times ? QByteArray::fromHex("000574696d65730a")
                             : QByteArray::fromHex("000d66696c65706f736974696f6e730a");
            payload += be32(count);
            for (qsizetype i = 0; i < keys.size(); i += stride) {
                payload += char(0);
                payload += number(times ? keys[i].ms / 1000. : double(keys[i].pos));
            }
        }
        payload += QByteArray::fromHex("000009000770616464696e6703");
        qsizetype remaining = capacity - payload.size() - 6;
        while (remaining >= 6) {
            int n = int(std::min<qsizetype>(900, remaining - 6));
            if (remaining - n - 6 > 0 && remaining - n - 6 < 6)
                n -= 6;
            payload += QByteArray::fromHex("00017002") + be32(n).right(2) + QByteArray(n, ' ');
            remaining -= n + 6;
        }
        payload += QByteArray::fromHex("000009");
    }
    payload += QByteArray::fromHex("000009");
    QByteArray tag(11, 0);
    tag[0] = 18;
    tag.replace(1, 3, be32(payload.size()).mid(1));
    return tag + payload + be32(payload.size() + 11);
}
static bool fullWrite(QFile &f, const QByteArray &a) {
    return f.write(a) == a.size();
}
struct Output {
    QFile video, chat, index, journal;
    QString path;
    QList<Keyframe> keys;
    int capacity = 0;
    qint64 start = 0, latest = 0, bucket = -1;
    qint64 firstFrame = -1, lastFrame = -1, frameCount = 0;
    bool open(const QString &stem, qint64 time, const QByteArray &cfg, qint64 maxMs) {
        keys.clear();
        capacity = int(std::clamp<qint64>(160 + 18 * (maxMs / 2000 + 2), 8192, 1 << 20));
        start = latest = time;
        firstFrame = lastFrame = -1;
        frameCount = 0;
        bucket = -1;
        // Duplicate tabs may start or split in the same second. Claim the complete file set
        // with exclusive creation, including orphaned sidecars left by an earlier recording.
        for (int suffix = 0;; ++suffix) {
            path = stem + (suffix ? "_" + QString::number(suffix) : QString()) + ".flv";
            video.setFileName(path);
            chat.setFileName(sideBase(path) + ".ndjson");
            index.setFileName(sideBase(path) + ".dmidx");
            journal.setFileName(path + ".kfpart");
            if (chat.exists() || index.exists() || journal.exists())
                continue;
            QList<QFile *> created;
            bool collision = false;
            for (QFile *file : {&video, &chat, &index, &journal}) {
                if (!file->open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
                    collision = QFileInfo::exists(file->fileName());
                    break;
                }
                created.append(file);
            }
            if (created.size() == 4 && fullWrite(video, flvHeader() + metadata(0, 0, {}, capacity) + cfg))
                return true;
            // Remove in reverse order, keeping the filename reserved until the other files are gone.
            bool removed = true;
            for (auto it = created.crbegin(); it != created.crend(); ++it)
                removed &= (*it)->remove();
            if (!removed || !collision)
                return false;
        }
    }
    bool addMessage(QJsonObject m) {
        if (m.take("outside_broadcast").toBool())
            return true;
        auto offset = m.take("stream_ms").toInteger() - start;
        if (offset < 0)
            return true;
        m["offset_ms"] = offset;
        if (offset / 10000 != bucket) {
            bucket = offset / 10000;
            if (!fullWrite(index, be64(offset) + be64(chat.pos())))
                return false;
        }
        return fullWrite(chat, QJsonDocument(m).toJson(QJsonDocument::Compact) + "\n");
    }
    void close() {
        video.close();
        chat.close();
        index.close();
        journal.close();
    }
    bool seal() {
        auto size = video.size();
        const double fps = frameCount > 1 && lastFrame > firstFrame
                               ? 1000.0 * (frameCount - 1) / (lastFrame - firstFrame)
                               : 0;
        bool ok = video.seek(13) &&
                  fullWrite(video, metadata((latest - start) / 1000., size, keys, capacity, fps)) &&
                  video.flush() && chat.flush() && index.flush();
        close();
        if (ok)
            journal.remove();
        return ok;
    }
};
Recorder::Recorder(std::shared_ptr<Ring> r, RecordOptions opt, QObject *p)
    : QObject(p), ring(std::move(r)), options(std::move(opt)) {}
Recorder::~Recorder() {
    stop();
    join();
}
void Recorder::join() {
    if (thread.joinable())
        thread.join();
}
void Recorder::start(bool history, QList<QJsonObject> msgs, ChatSnapshot prior) {
    ring->retain(true);
    auto cursor = ring->locate(history ? std::max<qint64>(0, ring->last() - 600000) : ring->last());
    for (auto &m : msgs)
        queue.push_back(m);
    thread = std::thread([this, cursor, prior = std::move(prior)]() mutable { run(cursor, std::move(prior)); });
}
void Recorder::message(QJsonObject m) {
    {
        std::lock_guard guard(mutex);
        if (end.load() != INT64_MAX || chatOverflow.load())
            return;
        if (queue.size() < 100000) {
            queue.push_back(std::move(m));
            return;
        }
        chatOverflow = true;
    }
    stop();
    emit warning("录制弹幕积压已满，正在封尾");
}
void Recorder::stop() {
    qint64 max = INT64_MAX;
    end.compare_exchange_strong(max, ring->total());
    ring->wake();
}
void Recorder::run(Cursor c, ChatSnapshot snapshot) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    QString error;
    Output out;
    int part = 0, epoch = -1;
    qint64 firstTime = -1, baseline = ring->total(), finishedBytes = 0;
    bool backfilled = false;
    bool writeFailed = false;
    QDir().mkpath(options.directory);
    QString stem = options.directory + "/" + options.base;
    ChatRange prior;
    if (snapshot.valid()) {
        try {
            prior = snapshot.get();
        } catch (const std::future_error &) {
            prior.valid = false;
        }
        snapshot = {};
        if (!prior.valid)
            error = "历史弹幕缓存读取失败";
    }
    QFile history(prior.path);
    QJsonObject nextMessage;
    if (!prior.path.isEmpty() && prior.begin < prior.end) {
        if (!history.open(QIODevice::ReadOnly) || !history.seek(prior.begin))
            error = "历史弹幕缓存读取失败";
    }
    auto drain = [&](qint64 until) {
        while (history.isOpen()) {
            if (nextMessage.isEmpty()) {
                if (history.pos() >= prior.end) {
                    history.close();
                    prior.file.reset();
                    break;
                }
                auto line = history.readLine();
                if (line.isEmpty())
                    return false;
                nextMessage = QJsonDocument::fromJson(line).object();
            }
            if (nextMessage["stream_ms"].toInteger() > until)
                break;
            if (!nextMessage.isEmpty() && !out.addMessage(nextMessage))
                return false;
            nextMessage = {};
        }
        std::deque<QJsonObject> batch;
        {
            std::lock_guard g(mutex);
            while (!queue.empty() && queue.front()["stream_ms"].toInteger() <= until) {
                batch.push_back(std::move(queue.front()));
                queue.pop_front();
            }
        }
        for (auto &m : batch)
            if (!out.addMessage(m))
                return false;
        return true;
    };
    auto seal = [&]() {
        if (out.video.isOpen()) {
            const bool chatOk = drain(out.latest);
            // A short media or sidecar write needs the original keyframe journal for recovery.
            const bool ioFailed = writeFailed || !chatOk || out.video.error() != QFileDevice::NoError ||
                                  out.chat.error() != QFileDevice::NoError || out.index.error() != QFileDevice::NoError ||
                                  out.journal.error() != QFileDevice::NoError;
            if (ioFailed || !out.seal()) {
                if (ioFailed)
                    out.close();
                if (error.isEmpty())
                    error = "录制文件封尾失败";
                emit repairNeeded(out.path);
            } else
                emit closed(out.path);
        }
    };
    Block b;
    RingReadFile reader;
    QByteArray carry;
    QElapsedTimer disk;
    disk.start();
    while (error.isEmpty() && ring->next(c, reader, b, cancel, &end)) {
        if (c.total > baseline && ring->total() - c.total > (32LL << 20)) {
            error = "录制写入积压超过 32 MB";
            break;
        }
        if (!part || disk.elapsed() > 1500) {
            disk.restart();
            QStorageInfo space(options.directory);
            if (space.isValid() && space.bytesAvailable() < 500LL * 1024 * 1024) {
                error = "磁盘可用空间低于 500 MB，录制已停止";
                break;
            }
        }
        bool split = b.first && (epoch != b.epoch || (part && (out.video.pos() >= options.maxBytes ||
                                                               b.time - out.start >= options.maxMs)));
        if (!part || split) {
            if (part) {
                finishedBytes += out.video.pos();
                seal();
                if (!error.isEmpty())
                    break;
            }
            ++part;
            const QString segment = stem + (part == 1 ? QString() : QString("_part%1").arg(part, 2, 10, QChar('0')));
            if (!out.open(segment, b.time, b.config, options.maxMs)) {
                error = "无法创建录制文件";
                break;
            }
            if (part == 1)
                stem = out.path.chopped(4); // Preserve the selected basename for subsequent segments.
            emit opened(out.path, b.time);
            epoch = b.epoch;
            if (firstTime < 0)
                firstTime = b.time;
        }
        carry += b.bytes;
        qsizetype offset = 0;
        QByteArray batch;
        while (carry.size() - offset >= 15) {
            int n = tagSize(carry.constData() + offset);
            if (carry.size() - offset < n)
                break;
            QByteArray tag = carry.mid(offset, n);
            offset += n;
            auto ts = stamp(tag.data());
            if (tag[0] == 9 && tag.size() >= 17) {
                const auto kind = uchar(tag[11]);
                const bool picture = kind & 128 ? (kind & 15) == 1 || (kind & 15) == 3 : tag[12] == 1;
                if (picture) {
                    if (out.firstFrame < 0)
                        out.firstFrame = ts;
                    out.lastFrame = ts;
                    ++out.frameCount;
                }
            }
            if (keyTag(tag)) {
                auto at = out.video.pos() + batch.size();
                out.keys.append({ts - out.start, at});
                if (!fullWrite(out.journal, be64(ts - out.start) + be64(at)) || !out.journal.flush()) {
                    error = "写入关键帧索引失败";
                    break;
                }
            }
            out.latest = std::max(out.latest, ts);
            retime(tag, std::max<qint64>(0, ts - out.start));
            batch += tag;
        }
        carry.remove(0, offset);
        if (!error.isEmpty() || !fullWrite(out.video, batch) || !drain(out.latest)) {
            writeFailed = true;
            if (error.isEmpty())
                error = "录制写盘失败";
            break;
        }
        duration = out.latest - firstTime;
        bytes = finishedBytes + out.video.pos();
        if (!backfilled && c.total >= baseline) {
            backfilled = true;
            ring->retain(false);
        }
    }
    if (reader.failed)
        error = "回看缓存读取失败，录制已停止";
    seal();
    if (error.isEmpty() && chatOverflow)
        error = "录制弹幕积压已满，录制已停止";
    ring->retain(false);
    emit done(error);
}
bool repairRecording(QString path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadWrite) || f.read(13) != flvHeader())
        return false;
    // Search backwards in bounded pages for the last complete, self-consistent tag.
    qint64 size = f.size(), last = 0, ts = 0, hi = size;
    while (hi >= 28 && !last) {
        qint64 lo = std::max<qint64>(13, hi - 65536);
        f.seek(lo);
        auto buf = f.read(hi - lo);
        for (int i = buf.size() - 4; i >= 0; --i) {
            auto n = qFromBigEndian<quint32>(buf.constData() + i);
            auto at = lo + i - n;
            if (n < 11 || n > 0x100000a || at < 13)
                continue;
            f.seek(at);
            auto h = f.read(11);
            if (h.size() == 11 && (h[0] == 8 || h[0] == 9 || h[0] == 18) && tagSize(h.data()) == n + 4) {
                last = lo + i + 4;
                ts = stamp(h.data());
                break;
            }
        }
        if (lo == 13)
            break;
        hi = lo + 3;
    }
    if (!last || !f.resize(last))
        return false;
    f.seek(13);
    auto head = f.read(11);
    if (head.size() == 11 && head[0] == 18) {
        int capacity = tagSize(head.data()) - 15;
        f.seek(24);
        auto first = f.read(std::min(64, capacity));
        QFile journal(path + ".kfpart");
        if (capacity >= 8192 && capacity <= 1 << 20 && journal.open(QIODevice::ReadOnly)) {
            QList<Keyframe> keys;
            while (!journal.atEnd()) {
                auto entry = journal.read(16);
                if (entry.size() != 16)
                    break;
                auto ms = qFromBigEndian<qint64>(entry.data()),
                     pos = qFromBigEndian<qint64>(entry.data() + 8);
                if (ms < 0 || ms > ts || pos < 13 || pos >= last)
                    break;
                keys.append({ms, pos});
            }
            f.seek(13);
            if (!fullWrite(f, metadata(ts / 1000., last, keys, capacity)) || !f.flush())
                return false;
            journal.close();
            journal.remove();
        } else if (first.contains("onMetaData") && first.contains("duration") && first.contains("filesize")) {
            // Patch only AMF number fields, preserving an existing keyframe index.
            auto offset = first.indexOf("duration") + 9;
            f.seek(24 + offset);
            if (!fullWrite(f, number(ts / 1000.)))
                return false;
            offset = first.indexOf("filesize") + 9;
            f.seek(24 + offset);
            if (!fullWrite(f, number(last)))
                return false;
        }
    }
    QFile chat(sideBase(path) + ".ndjson"), previous(sideBase(path) + ".dmidx");
    QByteArray prefix;
    if (previous.open(QIODevice::ReadOnly)) {
        prefix = previous.readAll();
        previous.close();
    }
    QSaveFile index(sideBase(path) + ".dmidx");
    if (!chat.open(QIODevice::ReadWrite) || !index.open(QIODevice::WriteOnly))
        return false;
    {
        qint64 bucket = -1;
        prefix.truncate(prefix.size() / 16 * 16);
        while (prefix.size() >= 16) {
            auto lastEntry = prefix.constData() + prefix.size() - 16;
            qint64 t = qFromBigEndian<qint64>(lastEntry), pos = qFromBigEndian<qint64>(lastEntry + 8);
            prefix.chop(16);
            if (pos < 0 || pos >= chat.size() || !chat.seek(pos))
                continue;
            auto line = chat.readLine();
            auto obj = QJsonDocument::fromJson(line).object();
            if (!obj.isEmpty() && line.endsWith('\n') && obj["offset_ms"].toInteger() == t) {
                chat.seek(pos);
                break;
            }
        }
        if (prefix.isEmpty())
            chat.seek(0);
        if (!prefix.isEmpty()) {
            if (index.write(prefix) != prefix.size())
                return false;
            bucket = qFromBigEndian<qint64>(prefix.constData() + prefix.size() - 16) / 10000;
        }
        while (!chat.atEnd()) {
            auto pos = chat.pos();
            auto line = chat.readLine();
            auto m = QJsonDocument::fromJson(line).object();
            if (m.isEmpty() || !line.endsWith('\n')) {
                if (!chat.atEnd() || !chat.resize(pos))
                    return false;
                break;
            }
            auto t = m["offset_ms"].toInteger();
            if (t / 10000 != bucket) {
                bucket = t / 10000;
                auto entry = be64(t) + be64(pos);
                if (index.write(entry) != 16)
                    return false;
            }
        }
        if (chat.error() != QFileDevice::NoError || !chat.flush() || !index.commit())
            return false;
    }
    return f.flush();
}
QList<QJsonObject> replayMessages(QString path, qint64 from, qint64 to,
                                 const std::function<bool()> &cancelled) {
    QList<QJsonObject> result;
    QFile idx(sideBase(path) + ".dmidx"), dm(sideBase(path) + ".ndjson");
    if (!dm.open(QIODevice::ReadOnly))
        return result;
    if (idx.open(QIODevice::ReadOnly)) {
        qint64 lo = 0, hi = idx.size() / 16;
        while (lo < hi) {
            auto mid = (lo + hi) / 2;
            idx.seek(mid * 16);
            auto entry = idx.read(16);
            if (entry.size() != 16)
                break;
            if (qFromBigEndian<qint64>(entry.data()) <= from) {
                dm.seek(qFromBigEndian<qint64>(entry.data() + 8));
                lo = mid + 1;
            } else
                hi = mid;
        }
    }
    QByteArray chunk;
    while (!dm.atEnd()) {
        if (cancelled && cancelled())
            return {};
        chunk += dm.read(128 * 1024);
        qsizetype begin = 0;
        while (begin < chunk.size()) {
            auto end = chunk.indexOf('\n', begin);
            if (end < 0)
                break;
            auto m = QJsonDocument::fromJson(QByteArray::fromRawData(chunk.constData() + begin, end - begin))
                         .object();
            begin = end + 1;
            if (m.isEmpty())
                continue;
            auto t = m["offset_ms"].toInteger();
            if (t > to)
                return result;
            if (t >= from)
                result << m;
        }
        chunk.remove(0, begin);
        if (chunk.size() > 1024 * 1024)
            break;
    }
    return result;
}
