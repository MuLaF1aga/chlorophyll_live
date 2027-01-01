#include "chat.h"
#include "icons.h"
#include <brotli/decode.h>
#include <QtEndian>
static QByteArray packet(int op, QByteArray body) {
    QByteArray h(16, 0);
    qToBigEndian<quint32>(body.size() + 16, h.data());
    qToBigEndian<quint16>(16, h.data() + 4);
    qToBigEndian<quint16>(1, h.data() + 6);
    qToBigEndian<quint32>(op, h.data() + 8);
    qToBigEndian<quint32>(1, h.data() + 12);
    return h + body;
}
void ChatSocket::open(QNetworkRequest request, QByteArray credentials) {
    auth = std::move(credentials);
    if (!ws) {
        ws = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
        ws->setMaxAllowedIncomingMessageSize(8 << 20);
        ws->setMaxAllowedIncomingFrameSize(8 << 20);
        auto beat = new QTimer(ws);
        beat->setInterval(30000);
        connect(beat, &QTimer::timeout, this, [this] { ws->sendBinaryMessage(packet(2, "[object Object]")); });
        connect(ws, &QWebSocket::connected, this, [this, beat] {
            ws->sendBinaryMessage(packet(7, auth));
            beat->start();
        });
        connect(ws, &QWebSocket::binaryMessageReceived, this, [this](const QByteArray &data) { receive(data); });
        connect(ws, &QWebSocket::disconnected, this, [this, beat] {
            beat->stop();
            emit disconnected();
        });
    }
    ws->open(request);
}
ChatWire::ChatWire(Api &a, QString id, QObject *p) : QObject(p), api(a), room(std::move(id)), socket(new ChatSocket) {
    auto lane = api.io.next();
    socket->moveToThread(lane->thread());
    QMetaObject::invokeMethod(socket, [s = socket, lane] { s->setParent(lane); }, Qt::QueuedConnection);
    retry.setSingleShot(true);
    connect(&retry, &QTimer::timeout, this, &ChatWire::begin);
    connect(socket, &ChatSocket::messages, this, &ChatWire::arrived);
    connect(socket, &ChatSocket::authenticated, this, [this] {
        attempts = 0;
        emit status({});
    });
    connect(socket, &ChatSocket::disconnected, this, [this] {
        emit status("弹幕连接已断开，正在重连");
        retry.start(std::min(60000, 2000 << std::min(5, attempts++)));
    });
}
ChatWire::~ChatWire() {
    socket->deleteLater();
}
void ChatWire::acceptPacket(QByteArray bytes) {
    QMetaObject::invokeMethod(socket, [s = socket, bytes = std::move(bytes)] { s->receive(bytes); },
                              Qt::QueuedConnection);
}
QJsonObject ChatWire::authentication(const Api &api, const QString &room, const QString &token) {
    auto device = cookieField(api.cookie, "buvid3");
    if (device.isEmpty())
        device = QString::fromUtf8(api.device);
    return {{"uid", api.uid.toLongLong()}, {"roomid", room.toLongLong()}, {"protover", 3},
            {"platform", "web"}, {"type", 2}, {"key", token}, {"buvid", device}};
}
void ChatWire::begin() {
    api.deviceId(this, [this] {
        api.signedGet(this, Api::live("/xlive/web-room/v1/index/getDanmuInfo"),
                      QUrlQuery({{"id", room}, {"type", "0"}, {"web_location", "444.8"}}),
                      [this](auto j, QString err) {
                          auto d = j["data"].toObject();
                          auto hosts = d["host_list"].toArray();
                          if (!err.isEmpty() || hosts.isEmpty() || d["token"].toString().isEmpty()) {
                              emit status("弹幕鉴权暂不可用 " + err);
                              retry.start(std::min(60000, 4000 << std::min(4, attempts++)));
                              return;
                          }
                          auto h = hosts[attempts % hosts.size()].toObject();
                          const auto body = authentication(api, room, d["token"].toString());
                          auto auth = QJsonDocument(body).toJson(QJsonDocument::Compact);
                          QUrl url;
                          url.setScheme("wss");
                          url.setHost(h["host"].toString());
                          url.setPort(h["wss_port"].toInt(443));
                          url.setPath("/sub");
                          QNetworkRequest req(url);
                          req.setRawHeader("User-Agent", api.userAgent());
                          QMetaObject::invokeMethod(socket, [s = socket, req, auth = std::move(auth)] {
                              s->open(req, auth);
                          }, Qt::QueuedConnection);
                      });
    });
}
static QJsonObject chatMessage(QJsonObject j);
void ChatSocket::receive(QByteArrayView bytes) {
    QList<QJsonObject> batch;
    unpack(bytes, batch);
    if (!batch.isEmpty())
        emit messages(std::move(batch));
}
void ChatSocket::unpack(QByteArrayView a, QList<QJsonObject> &batch, int depth) {
    if (depth > 2)
        return;
    while (a.size() >= 16) {
        auto p = a.data();
        auto n = qFromBigEndian<quint32>(p), op = qFromBigEndian<quint32>(p + 8);
        auto h = qFromBigEndian<quint16>(p + 4), v = qFromBigEndian<quint16>(p + 6);
        if (h < 16 || n < h || n > a.size())
            break;
        auto body = a.sliced(h, n - h);
        a = a.sliced(n);
        if (op == 8) {
            if (QJsonDocument::fromJson(body.toByteArray()).object()["code"].toInt(-1) == 0) {
                emit authenticated();
            } else if (ws)
                ws->close();
            continue;
        }
        if (op != 5)
            continue;
        if (v == 3) {
            constexpr qsizetype limit = 8 * 1024 * 1024;
            using Decoder = std::unique_ptr<BrotliDecoderState, decltype(&BrotliDecoderDestroyInstance)>;
            Decoder decoder(BrotliDecoderCreateInstance(nullptr, nullptr, nullptr), BrotliDecoderDestroyInstance);
            if (!decoder)
                continue;
            size_t remaining = body.size();
            auto input = reinterpret_cast<const uint8_t *>(body.data());
            QByteArray out;
            while (out.size() < limit) {
                const qsizetype old = out.size();
                out.resize(std::min(limit, old + 65536));
                size_t space = out.size() - old;
                auto output = reinterpret_cast<uint8_t *>(out.data() + old);
                auto state = BrotliDecoderDecompressStream(decoder.get(), &remaining, &input, &space, &output, nullptr);
                out.chop(space);
                if (state == BROTLI_DECODER_RESULT_SUCCESS) {
                    unpack(out, batch, depth + 1);
                    break;
                }
                if (state != BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT)
                    break;
            }
        } else if (v == 2) {
            continue;
        } else if (body.startsWith("{") &&
                   (body.contains("DANMU_MSG") || body.contains("SUPER_CHAT_MESSAGE"))) {
            auto message = chatMessage(QJsonDocument::fromJson(body.toByteArray()).object());
            if (!message.isEmpty())
                batch.append(std::move(message));
        }
    }
}
static QJsonValue val(const QJsonArray &a, int i) {
    return i < a.size() ? a[i] : QJsonValue();
}
static QJsonObject chatObject(const QJsonValue &value) {
    if (value.isString()) {
        const auto json = value.toString();
        if (json.size() > 2)
            return QJsonDocument::fromJson(json.toUtf8()).object();
    }
    return value.toObject();
}
static bool isStickerOnly(const QJsonArray &meta, const QJsonValue &extraValue, QStringView text) {
    // Web DANMU_MSG carries the whole-message sticker type and image options at slots 12 and 13.
    if (val(meta, 12).toInt() == 1)
        return true;
    const auto sticker = chatObject(val(meta, 13));
    if (!sticker["emoticon_unique"].toString().isEmpty() || !sticker["url"].toString().isEmpty())
        return true;
    const auto extra = chatObject(extraValue);
    if (extra["dm_type"].toInt() == 1 || !extra["emoticon_unique"].toString().isEmpty())
        return true;

    // Inline stickers count only when the server's emots dictionary covers the entire message.
    const auto emots = extra["emots"].toObject();
    text = text.trimmed();
    if (emots.isEmpty() || text.isEmpty())
        return false;
    while (!text.isEmpty()) {
        const auto end = text.indexOf(u']');
        if (!text.startsWith(u'[') || end < 0 || !emots.value(text.first(end + 1)).isObject())
            return false;
        text = text.sliced(end + 1).trimmed();
    }
    return true;
}
static QString messageId(const QJsonObject &obj) {
    for (auto key : {"id_str", "dmid_str", "dmid"}) {
        auto value = obj.value(key).toVariant().toString();
        if (!value.isEmpty() && value != "0")
            return value;
    }
    return {};
}
static void retainSticker(QJsonObject &message, const QJsonObject &sticker) {
    for (auto key : {"url", "emoticon_unique"})
        if (!sticker[key].toString().isEmpty())
            message[key] = sticker[key];
}
static QJsonObject superChatMessage(const QJsonObject &d) {
    const auto user = d["user_info"].toObject(), medal = d["medal_info"].toObject();
    auto id = d["id_str"].toString();
    if (id.isEmpty() || id == "0")
        id = d["id"].toVariant().toString();
    const auto start = d["start_time"].toVariant().toLongLong();
    QJsonObject message{{"type", "sc"}, {"name", user["uname"]}, {"face", user["face"]}, {"uid", d["uid"]},
                        {"text", d["message"]}, {"price", d["price"].toVariant().toInt()},
                        {"duration", d["time"].toVariant().toInt()}, {"timestamp_ms", start * 1000},
                        {"guard", user["guard_level"]}, {"medal", medal["medal_name"]}, {"level", medal["medal_level"]}};
    if (!id.isEmpty() && id != "0")
        message["id_str"] = id;
    return message;
}
static QJsonObject chatMessage(QJsonObject j) {
    QString cmd = j["cmd"].toString().section(':', 0, 0);
    QJsonObject m;
    if (cmd == "DANMU_MSG") {
        auto i = j["info"].toArray(), u = val(i, 2).toArray(), med = val(i, 3).toArray(),
             meta = val(i, 0).toArray();
        const auto details = val(meta, 15).toObject();
        const auto user = details["user"].toObject()["base"].toObject();
        const auto text = val(i, 1).toString();
        m = {{"type", "normal"},     {"name", val(u, 1)},     {"uid", val(u, 0)},
             {"text", text},         {"guard", val(i, 7)},    {"medal", val(med, 1)},
             {"level", val(med, 0)}, {"face", user["face"]},  {"timestamp_ms", val(meta, 4)}};
        if (isStickerOnly(meta, details["extra"], text))
            m["sticker_only"] = true;
        const auto extra = chatObject(details["extra"]);
        for (const auto &obj : {extra, details, j}) {
            auto id = messageId(obj);
            if (!id.isEmpty()) {
                m["id_str"] = id;
                break;
            }
        }
        retainSticker(m, chatObject(val(meta, 13)));
        const auto stamp = val(meta, 4).toVariant().toLongLong();
        if (stamp > 0) {
            const bool millis = stamp >= 100000000000LL;
            m["timestamp_ms"] = millis ? stamp : stamp * 1000;
            m["fine_time"] = millis;
        }
    } else if (cmd == "SUPER_CHAT_MESSAGE") {
        m = superChatMessage(j["data"].toObject());
    }
    return m["text"].toString().isEmpty() ? QJsonObject{} : m;
}
QList<QJsonObject> activeSuperChatMessages(const QJsonObject &data) {
    QList<QJsonObject> result;
    QSet<QString> ids;
    const auto now = QDateTime::currentSecsSinceEpoch();
    for (const auto &value : data["list"].toArray()) {
        const auto row = value.toObject();
        auto message = superChatMessage(row);
        const auto id = message["id_str"].toString();
        const auto start = row["start_time"].toVariant().toLongLong();
        const auto end = row["end_time"].toVariant().toLongLong();
        if (id.isEmpty() || ids.contains(id) || message["text"].toString().isEmpty() || start > now ||
            (end > 0 ? end <= now : message["duration"].toInt() <= 0))
            continue;
        ids.insert(id);
        message["history"] = true;
        // HTTP time is the remaining display time. The SC card shows its original duration.
        if (end > start && start > 0)
            message["duration"] = end - start;
        result.append(message);
    }
    return result;
}
QList<QJsonObject> recentChatMessages(const QJsonObject &data) {
    QList<QJsonObject> result;
    QSet<QString> ids;
    for (auto group : {"room", "admin"}) {
        for (const auto &value : data[group].toArray()) {
            const auto row = value.toObject();
            const auto sticker = row["emoticon"].toObject();
            const auto medal = row["medal"].toArray();
            auto text = row["text"].toString();
            if (text.isEmpty())
                text = sticker["text"].toString(sticker["emoticon_unique"].toString());
            if (text.isEmpty())
                continue;
            const auto id = messageId(row);
            if (!id.isEmpty() && ids.contains(id))
                continue;
            ids.insert(id);
            auto face = row["user"].toObject()["base"].toObject()["face"].toString();
            QJsonObject m{{"type", "normal"}, {"history", true}, {"name", row["nickname"]},
                          {"text", text}, {"uid", row["uid"]}, {"id_str", id},
                          {"face", face.isEmpty() ? row["face"].toString() : face},
                          {"guard", row["guard_level"]}, {"medal", val(medal, 1)}, {"level", val(medal, 0)}};
            retainSticker(m, sticker);
            const auto inlineEmotes = row["emots"].toObject();
            if (!inlineEmotes.isEmpty()) {
                m["emots"] = inlineEmotes;
                if (!m.contains("url"))
                    retainSticker(m, inlineEmotes[text.trimmed()].toObject());
            }
            if (isStickerOnly({}, row, text) || m.contains("emoticon_unique") || m.contains("url"))
                m["sticker_only"] = true;
            auto timeline = row["timeline"].toString().trimmed();
            timeline.replace(u' ', u'T');
            static const QRegularExpression zone("(Z|[+-]\\d\\d:?\\d\\d)$", QRegularExpression::CaseInsensitiveOption);
            if (!zone.match(timeline).hasMatch())
                timeline += "+08:00";
            auto time = QDateTime::fromString(timeline, Qt::ISODateWithMs);
            if (time.isValid()) {
                m["timestamp_ms"] = time.toMSecsSinceEpoch();
                m["fine_time"] = timeline.contains(u'.');
            }
            result.append(m);
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
        return a["timestamp_ms"].toInteger() < b["timestamp_ms"].toInteger();
    });
    return result;
}
bool isFilterableSticker(const QJsonObject &message, qint64 viewerUid) {
    if (!message["sticker_only"].toBool())
        return false;
    if (viewerUid <= 0)
        return true;
    const auto sender = message["uid"];
    return (sender.isString() ? sender.toString().toLongLong() : sender.toInteger()) != viewerUid;
}
ChatModel::ChatModel(QString cache, DiskWorker &disk, QObject *p, qint64 uid)
    : QAbstractListModel(p), pages(new ChatPages), viewerUid(uid) {
    elapsed.start();
    auto *lane = disk.context();
    pages->moveToThread(lane->thread());
    connect(pages, &ChatPages::committed, this, [this](SealedChatPages committed) {
        sealed = std::move(committed);
        emit pagesCommitted();
    });
    connect(pages, &ChatPages::failed, this, [this] {
        pageError = true;
        emit storageError();
    });
    connect(pages, &ChatPages::ready, this, [this](int page, QList<QJsonObject> items) {
        const auto wanted = requests.take(page);
        if (items.isEmpty())
            return;
        for (auto id : wanted) {
            int offset = id % ChatPages::pageSize;
            if (offset < items.size())
                visible.insert(id, new QJsonObject(items[offset]));
        }
        cold.insert(page, new QList<QJsonObject>(std::move(items)));
        const int first = std::max(prefixRows(), firstFilteredRow(page)), stop = firstFilteredRow(page + 1);
        if (first < stop)
            emit dataChanged(index(first), index(stop - 1), {Qt::UserRole});
    });
    QMetaObject::invokeMethod(pages, [pages = pages, lane, cache = std::move(cache)] {
        pages->setParent(lane);
        pages->open(cache);
    }, Qt::QueuedConnection);
}
ChatModel::~ChatModel() {
    if (historyScanSession)
        *historyScanSession = false;
    pages->deleteLater();
}
int ChatModel::rowCount(const QModelIndex &p) const {
    return p.isValid() ? 0 : prefixRows() + visibleCount(counts) - visibleCount(sessionStart);
}
int ChatModel::visibleCount(Counts items) const {
    if (mode == 2)
        return items.sc;
    return items.total - (mode == 1 ? items.sc : 0) - (hideStickers ? items.stickers : 0);
}
bool ChatModel::accepts(bool sc, bool sticker) const {
    return sc ? mode != 1 : mode != 2 && !(hideStickers && sticker);
}
int ChatModel::firstFilteredRow(int page) const {
    return page < groups.size() ? prefixRows() + visibleCount(groups[page].before) - visibleCount(sessionStart) : rowCount();
}
int ChatModel::idAtRow(int row) const {
    if (!mode && !hideStickers)
        return row;
    auto end = std::upper_bound(groups.cbegin(), groups.cend(), row, [this](int r, const Group &g) {
        return r < visibleCount(g.before);
    });
    if (end == groups.cbegin())
        return -1;
    const auto &g = *--end;
    int skip = row - visibleCount(g.before);
    for (int i = 0; i < std::min(ChatPages::pageSize, counts.total - g.before.total); ++i)
        if (accepts(g.sc.testBit(i), g.stickers.testBit(i)) && skip-- == 0)
            return g.before.total + i;
    return -1;
}
QJsonObject ChatModel::at(int id) const {
    if (id < -1)
        for (const auto &[key, m] : prefix)
            if (key == id)
                return m;
    if (id < 0 || id >= counts.total)
        return {};
    int recent = id - (counts.total - int(hot.size()));
    if (recent >= 0)
        return hot[recent].message;
    if (auto m = visible.object(id))
        return *m;
    int page = id / ChatPages::pageSize;
    if (auto block = cold.object(page))
        return block->value(id % ChatPages::pageSize);
    if (!pageError) {
        const bool queued = requests.contains(page);
        requests[page].insert(id);
        if (!queued)
            QMetaObject::invokeMethod(pages, [pages = pages, page] { pages->read(page); }, Qt::QueuedConnection);
    }
    return {};
}
int ChatModel::keyAtRow(int row) const {
    if (row < 0 || row >= rowCount())
        return -1;
    if (row < prefixRows())
        return row < visiblePrefix.size() ? visiblePrefix[row] : -1;
    return idAtRow(row - prefixRows() + visibleCount(sessionStart));
}
int ChatModel::rowForKey(int key) const {
    if (key < 0)
        return visiblePrefix.indexOf(key);
    if (key < sessionStart.total || key >= counts.total)
        return -1;
    const auto page = key / ChatPages::pageSize, offset = key % ChatPages::pageSize;
    const auto &g = groups[page];
    if (!accepts(g.sc.testBit(offset), g.stickers.testBit(offset)))
        return -1;
    int row = firstFilteredRow(page);
    for (int i = 0; i < offset; ++i)
        row += accepts(g.sc.testBit(i), g.stickers.testBit(i));
    return row;
}
QVariant ChatModel::data(const QModelIndex &i, int role) const {
    if (!i.isValid() || i.row() >= rowCount() || (role != Qt::UserRole && role != Qt::UserRole + 1))
        return {};
    const int id = keyAtRow(i.row());
    if (role == Qt::UserRole)
        return id == -1 ? QJsonObject{{"divider", true}} : at(id);
    if (id < 0)
        return qint64(180);
    const int recent = id - (counts.total - int(hot.size()));
    return recent >= 0 ? elapsed.elapsed() - hot[recent].arrival : qint64(180);
}
void ChatModel::filter(int type, bool hide) {
    if (mode == type && hideStickers == hide)
        return;
    beginResetModel();
    mode = type;
    hideStickers = hide;
    rebuildPrefix();
    endResetModel();
}
void ChatModel::rebuildPrefix() {
    visiblePrefix.clear();
    for (const auto &[key, m] : prefix)
        if (accepts(m["type"] == "sc", isFilterableSticker(m, viewerUid)))
            visiblePrefix.append(key);
}
void ChatModel::beginSession(qint64 uid) {
    beginResetModel();
    viewerUid = uid;
    sessionStart = counts;
    prefix.clear();
    visiblePrefix.clear();
    firstLiveTime = 0;
    firstLiveFine = false;
    history.clear();
    if (historyScanSession) {
        *historyScanSession = false;
        historyScanSession.reset();
    }
    endResetModel();
    emit sessionReset();
}
static bool sameFineMessage(const QJsonObject &a, const QJsonObject &b) {
    if (!a["fine_time"].toBool() || !b["fine_time"].toBool() || a["timestamp_ms"] != b["timestamp_ms"])
        return false;
    const auto uid = a["uid"].toVariant().toLongLong();
    if (!uid || uid != b["uid"].toVariant().toLongLong() || b["type"] == "sc")
        return false;
    const auto sticker = a["emoticon_unique"].toString();
    return a["text"] == b["text"] || (!sticker.isEmpty() && sticker == b["emoticon_unique"].toString());
}
bool ChatModel::observe(QList<Candidate> &items, const QJsonObject &live) {
    bool changed = false;
    const auto id = live["id_str"].toString();
    for (auto &item : items) {
        if (item.exact || item.message["type"] != live["type"])
            continue;
        const auto other = item.message["id_str"].toString();
        if (!id.isEmpty() && !other.isEmpty()) {
            if (id == other)
                changed = item.exact = true;
        } else if (item.unique && item.fine < 2 && sameFineMessage(item.message, live)) {
            ++item.fine;
            changed = true;
        }
    }
    return changed;
}
void ChatModel::publishHistory() {
    QList<QPair<int, QJsonObject>> next, superChats;
    for (const auto &item : history) {
        if (item.scanning || item.exact || (item.unique && item.fine == 1))
            continue;
        auto &rows = item.message["type"] == "sc" ? superChats : next;
        rows.append({item.key, item.message});
    }
    if (next.size() > 50)
        next.remove(0, next.size() - 50);
    if (!superChats.isEmpty()) {
        next.append(superChats);
        std::stable_sort(next.begin(), next.end(), [](const auto &a, const auto &b) {
            return a.second["timestamp_ms"].toInteger() < b.second["timestamp_ms"].toInteger();
        });
    }
    if (prefix == next)
        return;
    emit prefixChanging();
    beginResetModel();
    prefix = std::move(next);
    rebuildPrefix();
    endResetModel();
    emit prefixChanged();
}
void ChatModel::addHistory(QList<QJsonObject> messages, QJsonObject firstWaiting) {
    if (counts.total == sessionStart.total) {
        firstLiveTime = firstWaiting["timestamp_ms"].toInteger();
        firstLiveFine = firstWaiting["fine_time"].toBool();
    }
    QList<Candidate> candidates;
    for (const auto &m : messages) {
        const auto time = m["timestamp_ms"].toInteger();
        if (m["type"] != "sc" && firstLiveTime && time &&
            (firstLiveFine && m["fine_time"].toBool() ? time > firstLiveTime : time / 1000 > firstLiveTime / 1000))
            continue;
        candidates.append({nextPrefixKey--, m});
    }
    if (candidates.isEmpty())
        return;
    for (auto &item : candidates)
        if (item.message["fine_time"].toBool())
            item.unique = std::count_if(candidates.cbegin(), candidates.cend(), [&](const Candidate &other) {
                return sameFineMessage(item.message, other.message);
            }) == 1;
    const int hotStart = counts.total - int(hot.size());
    const int first = sessionStart.total;
    for (int i = std::max(0, first - hotStart); i < hot.size(); ++i)
        observe(candidates, hot[i].message);
    const auto offset = history.size();
    for (auto &item : candidates)
        item.scanning = hotStart > first;
    history.append(candidates);
    if (hotStart <= first) {
        publishHistory();
        return;
    }
    // A late first expansion or retry can overlap messages already evicted from RAM.
    // Take a file lease after queued writes and scan only the missing range on another thread.
    using Result = QList<Candidate>;
    auto pending = std::make_shared<QPromise<Result>>();
    pending->start();
    auto watcher = new QFutureWatcher<Result>(this);
    if (!historyScanSession)
        historyScanSession = std::make_shared<std::atomic_bool>(true);
    auto active = historyScanSession;
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, active, offset] {
        watcher->deleteLater();
        if (!active->load())
            return;
        auto older = watcher->result();
        for (int i = 0; i < older.size(); ++i) {
            auto &item = history[offset + i];
            item.exact |= older[i].exact;
            item.fine += older[i].fine;
            item.scanning = false;
        }
        publishHistory();
    });
    watcher->setFuture(pending->future());
    for (auto &item : candidates) {
        item.fine = 0;
        item.exact = false;
    }
    QMetaObject::invokeMethod(pages, [pages = pages, pending, active, candidates, first, hotStart] {
        const auto file = pages->committedPages();
        QThreadPool::globalInstance()->start([file, pending, active, candidates, first, hotStart]() mutable {
            QFile raw(file.file ? file.file->path : QString());
            const int page = first / ChatPages::pageSize;
            if (file.file && page < file.ends.size() && raw.open(QIODevice::ReadOnly) &&
                raw.seek(page ? file.ends[page - 1] : 0)) {
                const int end = std::min(hotStart, int(file.ends.size()) * ChatPages::pageSize);
                for (int id = page * ChatPages::pageSize; id < end && active->load(); ++id) {
                    auto line = raw.readLine();
                    if (line.isEmpty())
                        break;
                    if (id >= first)
                        observe(candidates, QJsonDocument::fromJson(line).object());
                }
            }
            pending->addResult(std::move(candidates));
            pending->finish();
        }, -1);
    });
}
ChatModel::Source ChatModel::searchSource() const {
    Source source{sealed, sessionStart.total, counts.total};
    source.viewerUid = viewerUid;
    const int committed = int(sealed.ends.size()) * ChatPages::pageSize;
    source.tailStart = std::max({source.first, committed, counts.total - int(hot.size())});
    source.incomplete = source.tailStart > std::max(committed, source.first) || pageError;
    source.storageFailed = pageError;
    for (int id = source.tailStart; id < source.end; ++id)
        source.tail.append(hot[id - counts.total + hot.size()].message);
    source.prefix = prefix;
    return source;
}
void ChatModel::add(QList<QJsonObject> batch) {
    if (batch.isEmpty())
        return;
    const int first = counts.total;
    if (first == sessionStart.total) {
        const auto &opening = batch.constFirst();
        firstLiveTime = opening.value("timestamp_ms").toInteger();
        firstLiveFine = opening.value("fine_time").toBool();
    }
    if (!history.isEmpty()) {
        bool changed = false;
        for (const auto &m : batch)
            changed |= observe(history, m);
        if (changed)
            publishHistory();
    }
    int n = 0;
    for (const auto &m : batch)
        if (accepts(m["type"] == "sc", isFilterableSticker(m, viewerUid)))
            ++n;
    if (n)
        beginInsertRows({}, rowCount(), rowCount() + n - 1);
    auto arrival = elapsed.elapsed();
    for (const auto &m : batch) {
        int offset = counts.total % ChatPages::pageSize;
        if (!offset)
            groups.append({counts, QBitArray(ChatPages::pageSize), QBitArray(ChatPages::pageSize)});
        if (m["type"] == "sc") {
            groups.last().sc.setBit(offset);
            ++counts.sc;
        } else if (isFilterableSticker(m, viewerUid)) {
            groups.last().stickers.setBit(offset);
            ++counts.stickers;
        }
        ++counts.total;
        hot.append({m, arrival});
    }
    if (hot.size() > 2000)
        hot.remove(0, hot.size() - 2000);
    emit liveAdded(first, batch);
    QMetaObject::invokeMethod(pages, [pages = pages, batch = std::move(batch)] { pages->append(batch); },
                              Qt::QueuedConnection);
    if (n)
        endInsertRows();
}
ChatSnapshot ChatModel::snapshot(qint64 from) {
    auto promise = std::make_shared<std::promise<ChatRange>>();
    auto result = promise->get_future().share();
    QMetaObject::invokeMethod(pages, [pages = pages, promise, from] {
        promise->set_value(pages->snapshot(from));
    }, Qt::QueuedConnection);
    return result;
}
static void configureChatBody(QLabel &label) {
    label.setTextFormat(Qt::PlainText);
    label.setTextInteractionFlags(Qt::TextSelectableByMouse);
    label.setWordWrap(true);
    label.setAlignment(Qt::AlignLeft | Qt::AlignTop);
    label.setIndent(0);
    label.setCursor(Qt::IBeamCursor);
}
static QMargins chatBodyMargins(const QJsonObject &message) {
    return {40, message["price"].toInt() ? 48 : 26, 10, 8};
}
ChatDelegate::ChatDelegate(Api &a, QAbstractItemView *v)
    : QStyledItemDelegate(v), api(a), view(v) {
    configureChatBody(bodyMeasure);
    animation.setSingleShot(true);
    animation.setInterval(16);
    connect(&animation, &QTimer::timeout, v->viewport(), qOverload<>(&QWidget::update));
}
QSize ChatDelegate::sizeHint(const QStyleOptionViewItem &o, const QModelIndex &i) const {
    const auto message = i.data(Qt::UserRole).toJsonObject();
    const int width = view->viewport()->width();
    if (message["divider"].toBool())
        return {width, 24};
    if (message["history"].toBool() && !Api::stickerImageUrl(message["url"].toString()).isEmpty())
        return {width, 80};
    const auto margins = chatBodyMargins(message);
    bodyMeasure.setFont(o.font);
    bodyMeasure.setText(message["text"].toString());
    const int textHeight = bodyMeasure.heightForWidth(std::max(1, width - margins.left() - margins.right()));
    return {width, margins.top() + textHeight + margins.bottom()};
}
QWidget *ChatDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &) const {
    auto *label = new QLabel(parent);
    configureChatBody(*label);
    return label;
}
void ChatDelegate::setEditorData(QWidget *editor, const QModelIndex &i) const {
    auto *label = static_cast<QLabel *>(editor);
    const auto message = i.data(Qt::UserRole).toJsonObject();
    label->setText(message["text"].toString());
    const auto url = Api::stickerImageUrl(message["url"].toString());
    if (message["history"].toBool() && !url.isEmpty()) {
        api.image(label, url, {110, 44}, [label, index = QPersistentModelIndex(i)](QImage image) {
            if (index.isValid() && !image.isNull())
                label->setPixmap(QPixmap::fromImage(image));
        }, Qt::KeepAspectRatio);
    }
}
void ChatDelegate::updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &o, const QModelIndex &i) const {
    const auto message = i.data(Qt::UserRole).toJsonObject();
    editor->setGeometry(message["divider"].toBool() ? QRect(o.rect.topLeft(), QSize(0, 0))
                                                    : o.rect.marginsRemoved(chatBodyMargins(message)));
}
void ChatDelegate::paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const {
    auto m = i.data(Qt::UserRole).toJsonObject();
    if (m["divider"].toBool()) {
        p->save();
        p->setPen(ink::track.get());
        p->drawLine(o.rect.left() + 8, o.rect.center().y(), o.rect.right() - 8, o.rect.center().y());
        p->setBackgroundMode(Qt::OpaqueMode);
        p->setBackground(ink::panel.get());
        p->setPen(ink::muted.get());
        p->drawText(o.rect, Qt::AlignCenter, "  以下为实时弹幕  ");
        p->restore();
        return;
    }
    int guard = m["guard"].toInt(), price = m["price"].toInt();
    QColor bg = (o.state & QStyle::State_MouseOver) ? ink::raised.get() : QColor(Qt::transparent);
    QColor accent = ink::muted.get(), body = ink::text.get(), border = Qt::transparent;
    if (price) {
        struct Tier { ink::Color surface, title; };
        static constexpr Tier tiers[] = {
            {{0xe8f2ff, 0x293e5d}, {0x205a95, 0x85c4fc}},
            {{0xddf8f3, 0x205051}, {0x00685f, 0x62decb}},
            {{0xfff3da, 0x514339}, {0x88500c, 0xf8c970}},
            {{0xffe9ef, 0x632c4a}, {0xa1264b, 0xff879e}},
        };
        const auto &tier = tiers[price >= 500 ? 3 : price >= 100 ? 2 : price >= 50 ? 1 : 0];
        bg = tier.surface.get();
        accent = border = tier.title.get();
    } else if (guard == 3) {
        bg = ink::Color{0xeaf3ff, 0x293858}.get();
        accent = ink::Color{0x205a95, 0xa6d9ff}.get();
        border = "#65b7ff";
    } else if (guard == 2) {
        bg = ink::Color{0xf2ecff, 0x3b305b}.get();
        accent = ink::Color{0x67419a, 0xd9c2ff}.get();
        border = "#b48bff";
    } else if (guard == 1) {
        bg = ink::Color{0xfff0e6, 0x523248}.get();
        accent = ink::Color{0x8a450b, 0xfde68a}.get();
        border = "#ffc757";
    }
    p->save();
    auto age = i.data(Qt::UserRole + 1).toLongLong();
    if (age < 180) {
        p->setOpacity(std::clamp(0.25 + age / 240., 0.25, 1.));
        if (!animation.isActive())
            animation.start();
        if (!guard && !price)
            bg = QColor(38, 143, 151, int(78 * (180 - age) / 180));
    }
    p->setRenderHint(QPainter::Antialiasing);
    auto r = o.rect.adjusted(4, 2, -4, -2);
    QColor stroke = border;
    stroke.setAlpha(border.alpha() ? (price ? 170 : guard == 1 ? 115 : guard == 2 ? 102 : 89) : 0);
    p->setPen(stroke);
    p->setBrush(bg);
    p->drawRoundedRect(r, 6, 6);
    if (guard || price) {
        p->setPen(Qt::NoPen);
        p->setBrush(border);
        p->drawRoundedRect(QRect(r.left() + 1, r.top() + 5, 2, r.height() - 10), 1, 1);
    }
    QRect face(r.x() + 5, r.y() + 6, 24, 24);
    QString name = m["name"].toString(), url = m["face"].toString();
    if (m["history"].toBool()) {
        const auto ms = m["timestamp_ms"].toInteger();
        name += " · " + (ms ? QDateTime::fromMSecsSinceEpoch(ms).toString("HH:mm:ss") : QStringLiteral("近期"));
    }
    QUrl picture(url);
    auto host = picture.host();
    picture.setScheme("https");
    p->setPen(Qt::NoPen);
    p->setBrush(QColor("#505276"));
    p->drawEllipse(face);
    const auto pic = url.isEmpty() ? nullptr : api.cachedImage(picture, {32, 32});
    if (pic && !pic->isNull()) {
        QPainterPath mask;
        mask.addEllipse(face);
        p->save();
        p->setClipPath(mask);
        p->drawImage(face, *pic);
        p->restore();
    } else {
        p->setPen(Qt::white);
        p->drawText(face, Qt::AlignCenter, name.left(1));
        if (!url.isEmpty() && !pic && !pending.contains(url) && pending.size() < 12 &&
            (host.endsWith(".hdslb.com") || host.endsWith(".biliimg.com"))) {
            pending.insert(url);
            api.image(this, picture, {32, 32}, [this, url](QImage) {
                pending.remove(url);
                view->viewport()->update();
            });
        }
    }
    int x = r.left() + 36;
    QString medal = m["medal"].toString();
    auto f = o.font;
    f.setPointSizeF(std::max(8., f.pointSizeF() - 1));
    p->setFont(f);
    auto badge = [&](int left, int top, QString text, int maximum, QColor fill, QColor ink) {
        text = p->fontMetrics().elidedText(text, Qt::ElideRight, std::max(0, maximum - 8));
        const int width = std::min(maximum, p->fontMetrics().horizontalAdvance(text) + 8);
        QRect box(left, top, width, 17);
        p->setPen(Qt::NoPen);
        p->setBrush(fill);
        p->drawRoundedRect(box, 3, 3);
        p->setPen(ink);
        p->drawText(box, Qt::AlignCenter, text);
        return box.right() + 6;
    };
    const int available = std::max(0, r.right() - x - 5);
    const int nickStart = medal.isEmpty() ? x : badge(x, r.y() + 4, medal + " " + QString::number(m["level"].toInt()),
                                                       available / 2, ink::selected.get(), ink::accent.get());
    p->setPen(accent);
    p->drawText(QRect(nickStart, r.y() + 4, r.right() - nickStart - 5, 18), Qt::AlignVCenter,
                p->fontMetrics().elidedText(name, Qt::ElideRight, r.right() - nickStart - 5));
    if (price) {
        int afterPrice = badge(x, r.y() + 25, QString("¥%1").arg(price), available / 2, accent, bg);
        const int seconds = m["duration"].toInt();
        QString duration = seconds > 0 && seconds % 60 == 0
                               ? QString("%1 分钟").arg(seconds / 60) : QString("%1 秒").arg(seconds);
        p->setPen(accent);
        p->drawText(QRect(afterPrice, r.y() + 25, r.right() - afterPrice - 5, 17), Qt::AlignVCenter, duration);
    }
    if (auto *label = view->indexWidget(i)) {
        body.setAlphaF(p->opacity());
        auto palette = label->palette();
        if (palette.color(QPalette::WindowText) != body) {
            palette.setColor(QPalette::WindowText, body);
            label->setPalette(palette);
        }
    }
    p->restore();
}
