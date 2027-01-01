#include "api.h"
#include <QImageReader>
QString cookieField(const QByteArray &cookie, const QByteArray &name) {
    for (auto part : cookie.split(';')) {
        part = part.trimmed();
        if (part.startsWith(name + "="))
            return QString::fromUtf8(part.mid(name.size() + 1));
    }
    return {};
}
QByteArray parseCookie(QString source) {
    QMap<QString, QString> items;
    auto add = [&](QString k, QString v) {
        static QRegularExpression key("^[A-Za-z0-9_%-]+$");
        if (key.match(k).hasMatch() && !v.contains(QRegularExpression("[\\x00-\\x20;\\x7f]")))
            items[k] = v;
    };
    for (auto line : source.split('\n')) {
        line = line.trimmed();
        if (line.startsWith("#HttpOnly_"))
            line.remove(0, 10);
        if (line.startsWith('#'))
            continue;
        if (line.contains('\t')) {
            auto col = line.split('\t');
            if (col.size() == 7 && (col[0] == "bilibili.com" || col[0].endsWith(".bilibili.com")))
                add(col[5], col[6]);
        } else
            for (auto part : line.split(';')) {
                int i = part.indexOf('=');
                if (i > 0)
                    add(part.left(i).trimmed(), part.mid(i + 1).trimmed());
            }
    }
    QByteArrayList parts;
    for (auto i = items.begin(); i != items.end(); ++i)
        parts << i.key().toUtf8() + "=" + i.value().toUtf8();
    return parts.join("; ");
}
QString roomNumber(QString input) {
    input = input.trimmed();
    static QRegularExpression digits("^[1-9][0-9]{0,15}$");
    if (digits.match(input).hasMatch())
        return input;
    QUrl u = QUrl::fromUserInput(input);
    if (u.scheme() == "bililive" && u.host() == "room") {
        const auto id = u.path().section('/', 1, 1);
        return digits.match(id).hasMatch() ? id : QString();
    }
    if (u.host() != "live.bilibili.com" || (u.scheme() != "https" && u.scheme() != "http"))
        return {};
    static const QRegularExpression livePath("^/(?:(?:blanc|h5)/)?([1-9][0-9]{0,15})(?:/|$)");
    return livePath.match(u.path()).captured(1);
}
static const QByteArray defaultAgent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, "
                                       "like Gecko) Chrome/131.0.0.0 Safari/537.36";
Api::Api(const QString &configRoot) : configRoot(configRoot), ua(defaultAgent) {
    if (configRoot.isEmpty())
        return;
    const auto file = QDir(configRoot).filePath("network.json");
    reload.setSingleShot(true);
    reload.setInterval(150);
    connect(&reload, &QTimer::timeout, this, [this, file] { loadProfile(file); });
    connect(&watcher, &QFileSystemWatcher::fileChanged, this, [this] { reload.start(); });
    connect(&watcher, &QFileSystemWatcher::directoryChanged, this, [this] { reload.start(); });
    watcher.addPath(configRoot);
    loadProfile(file);
}
Api &Api::roomSession(bool anonymous) {
    if (!anonymous)
        return *this;
    if (!guest)
        guest = std::make_unique<Api>(configRoot);
    return *guest;
}
void Api::loadProfile(const QString &file) {
    QFile input(file);
    if (!input.exists()) {
        ua = defaultAgent;
        endpoints.clear();
        return;
    }
    if (!watcher.files().contains(file))
        watcher.addPath(file);
    if (!input.open(QIODevice::ReadOnly) || input.size() > 65536)
        return;
    auto doc = QJsonDocument::fromJson(input.readAll());
    if (!doc.isObject())
        return;
    auto obj = doc.object();
    auto agent = obj["user_agent"].toString().toUtf8();
    if (agent.size() > 512 ||
        std::any_of(agent.begin(), agent.end(), [](uchar c) { return c < 32 || c > 126; }))
        return;
    QHash<QString, QUrl> next;
    auto values = obj["endpoints"].toObject();
    auto official = [](const QUrl &u) {
        return u.isValid() && u.scheme() == "https" && u.host().endsWith(".bilibili.com") &&
               u.userInfo().isEmpty() && u.port(443) == 443 && !u.hasQuery() && !u.hasFragment();
    };
    for (auto i = values.begin(); i != values.end(); ++i) {
        QUrl from(i.key()), to(i.value().toString());
        if (!official(from) || !official(to))
            return;
        next.insert(i.key(), to);
    }
    ua = agent.isEmpty() ? defaultAgent : agent;
    endpoints = std::move(next);
}
QNetworkRequest Api::webRequest(const QUrl &url) const {
    QNetworkRequest req(url);
    req.setTransferTimeout(10000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    req.setRawHeader("Referer", "https://live.bilibili.com/");
    req.setRawHeader("Origin", "https://live.bilibili.com");
    req.setRawHeader("User-Agent", ua);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    auto c = cookie;
    if (!device.isEmpty() && cookieField(c, "buvid3").isEmpty())
        c += (c.isEmpty() ? "" : "; ") + QByteArray("buvid3=") + device;
    if (!c.isEmpty() && url.host().endsWith(".bilibili.com"))
        req.setRawHeader("Cookie", c);
    return req;
}
static QJsonObject readApiReply(QNetworkReply &r, QString &error) {
    auto obj = r.isReadable() ? QJsonDocument::fromJson(r.readAll()).object() : QJsonObject{};
    const int code = obj.value("code").toInt(-1);
    if (r.error())
        error = QString("网络请求失败（HTTP %1）").arg(r.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    else if (code)
        error = QString("%1（%2）").arg(obj.value("message").toString("接口未返回有效数据")).arg(code);
    return obj;
}

static void fetchRoomInfo(IoLane *lane, const QNetworkRequest &req, Reply deliver, bool retry) {
    auto finish = [lane, req, deliver = std::move(deliver), retry](QNetworkReply &r) {
        QString error;
        auto obj = readApiReply(r, error);
        const int http = r.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool invalid = !obj["code"].isDouble() ||
                             (obj["code"].toInt(-1) == 0 && obj["data"].toObject()["room_id"].toInteger() <= 0);
        // A valid API rejection, including rate limits and missing rooms, is final.
        if (http == 408 || http >= 500 || (http < 400 && (r.error() || invalid))) {
            lane->retire(IoLane::Pool::RoomInfo, r);
            if (retry)
                return fetchRoomInfo(lane, req, deliver, false);
            if (error.isEmpty())
                error = "未取得有效房间号";
        }
        deliver(std::move(obj), std::move(error));
    };
    lane->request(req, std::nullopt, std::move(finish), QDeadlineTimer::Forever, {}, IoLane::Pool::RoomInfo);
}

void Api::request(QObject *owner, QString path, QUrlQuery params, Reply cb, bool post, QDeadlineTimer deadline,
                  std::stop_token cancel) {
    QUrl url = endpoint(path);
    if (!post)
        url.setQuery(params);
    auto req = webRequest(url);
    if (post)
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    std::optional<QByteArray> body;
    if (post)
        body = params.query(QUrl::FullyEncoded).toUtf8();
    QPointer<QObject> guard(owner);
    const auto route = QUrl(path).path();
    auto lane = io.forHost(url.host());
    auto deliver = [this, guard, cb = std::move(cb)](QJsonObject obj, QString error) {
        QMetaObject::invokeMethod(this, [guard, cb, obj = std::move(obj), error = std::move(error)] {
            if (guard)
                cb(obj, error);
        }, Qt::QueuedConnection);
    };
    if (!post && route == "/room/v1/Room/get_info")
        return fetchRoomInfo(lane, req, std::move(deliver), true);
    const bool qrPoll = route == "/x/passport-login/web/qrcode/poll";
    const auto pool = post && route == "/msg/send" ? IoLane::Pool::Chat : IoLane::Pool::General;
    auto finish = [lane, pool, qrPoll, deliver = std::move(deliver)](QNetworkReply &r) {
        QString error;
        auto obj = readApiReply(r, error);
        const int http = r.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (pool == IoLane::Pool::Chat && (http == 408 || r.error() == QNetworkReply::TimeoutError ||
                                           r.error() == QNetworkReply::ProxyTimeoutError))
            lane->retire(pool, r);
        if (qrPoll && obj.value("code").toInt(-1) == 0) {
            QByteArrayList fields;
            for (auto h : r.rawHeaderPairs())
                if (h.first.toLower() == "set-cookie")
                    for (auto c : QNetworkCookie::parseCookies(h.second))
                        fields << c.name() + "=" + c.value();
            if (!fields.isEmpty())
                obj["_session"] = QString::fromUtf8(fields.join("; "));
        }
        deliver(std::move(obj), std::move(error));
    };
    lane->request(req, std::move(body), std::move(finish), deadline, cancel, pool);
}
static QString imageKey(const QUrl &url, QSize size) {
    return QString::number(size.width()) + 'x' + QString::number(size.height()) + ' ' + url.toString();
}
QUrl Api::stickerImageUrl(QString value) {
    QUrl url(value);
    if ((!url.scheme().isEmpty() && url.scheme() != "https" && url.scheme() != "http") ||
        !(url.host().endsWith(".hdslb.com") || url.host().endsWith(".biliimg.com")) ||
        !url.userInfo().isEmpty())
        return {};
    url.setScheme("https");
    return url;
}
const QImage *Api::cachedImage(const QUrl &url, QSize size) const {
    return images.object(imageKey(url, size));
}
void Api::image(const QObject *owner, const QUrl &url, QSize size, std::function<void(QImage)> ready, Qt::AspectRatioMode aspect) {
    auto key = imageKey(url, size);
    if (aspect == Qt::KeepAspectRatio)
        key.prepend("fit ");
    if (auto cached = images.object(key)) {
        QTimer::singleShot(0, owner, [ready = std::move(ready), image = *cached] { ready(image); });
        return;
    }
    auto &listeners = imageRequests[key];
    listeners.append({owner, std::move(ready)});
    if (listeners.size() > 1)
        return;
    QNetworkRequest request(url);
    request.setTransferTimeout(10000);
    io.forHost(url.host())->request(request, std::nullopt, [this, key, size, aspect](QNetworkReply &reply) {
        QImage image;
        if (!reply.error()) {
            QImageReader reader(&reply);
            if (size.isValid())
                reader.setScaledSize(aspect == Qt::KeepAspectRatio && reader.size().isValid()
                                     ? reader.size().scaled(size, aspect) : size);
            image = reader.read();
        }
        QMetaObject::invokeMethod(this, [this, key, size, image = std::move(image)] {
            if (size.isValid())
                images.insert(key, new QImage(image), std::max<qsizetype>(1, image.sizeInBytes() / 1024));
            auto listeners = imageRequests.take(key);
            for (auto &listener : listeners)
                if (listener.owner)
                    listener.ready(image);
        }, Qt::QueuedConnection);
    });
}
void Api::roomInfo(QObject *owner, const QString &room, Reply ready, bool allowCached) {
    if (allowCached) {
        if (const auto cached = roomInfos.object(room); cached && !cached->expires.hasExpired()) {
            ready(cached->reply, {});
            return;
        }
    }
    auto &listeners = roomInfoRequests[room];
    listeners.append([owner = QPointer<QObject>(owner), ready = std::move(ready)](QJsonObject reply, QString error) {
        if (owner)
            ready(reply, error);
    });
    if (listeners.size() == 1)
        get(this, live("/room/v1/Room/get_info"), QUrlQuery({{"room_id", room}}),
            [this, room](QJsonObject reply, QString error) {
                if (error.isEmpty())
                    roomInfos.insert(room, new CachedRoomInfo{reply});
                for (auto &listener : roomInfoRequests.take(room))
                    listener(reply, error);
            });
}
void Api::clearRoomEmotes(const QString &room) {
    // Release other open panels waiting on the same request as well.
    const auto keys = room.isEmpty() ? emoteCatalogs.keys() : QStringList{room};
    for (const auto &key : keys)
        for (auto &cb : emoteCatalogs.take(key).waiting)
            cb({}, "目录已更新");
}
void Api::roomEmotes(QObject *owner, const QString &room, Reply cb) {
    auto &catalog = emoteCatalogs[room];
    if (!catalog.reply.isEmpty() && !catalog.expires.hasExpired()) {
        cb(catalog.reply, {});
        return;
    }
    catalog.waiting.append([guard = QPointer<QObject>(owner), cb](QJsonObject j, QString e) {
        if (guard)
            cb(j, e);
    });
    if (catalog.waiting.size() != 1)
        return;
    const auto token = catalog.token = ++emoteToken;
    get(this, live("/xlive/web-ucenter/v2/emoticon/GetEmoticons"), QUrlQuery({{"room_id", room}, {"platform", "pc"}}),
        [this, room, token](QJsonObject j, QString error) {
            auto it = emoteCatalogs.find(room);
            if (it == emoteCatalogs.end() || it->token != token)
                return;
            auto waiting = std::exchange(it->waiting, {});
            if (error.isEmpty()) {
                it->reply = j;
                it->expires = QDeadlineTimer(300000);
                QTimer::singleShot(300000, Qt::PreciseTimer, this, [this, room, token] {
                    auto entry = emoteCatalogs.find(room);
                    if (entry != emoteCatalogs.end() && entry->token == token)
                        emoteCatalogs.erase(entry);
                });
            } else
                emoteCatalogs.erase(it);
            for (auto &cb : waiting)
                cb(j, error);
        });
}
void Api::stickerAnimation(QObject *owner, QUrl url, std::function<void(QByteArray)> ready) {
    QNetworkRequest req(stickerImageUrl(url.toString()));
    if (req.url().isEmpty())
        return;
    req.setTransferTimeout(10000);
    io.forHost(req.url().host())->request(req, std::nullopt,
        [this, guard = QPointer<QObject>(owner), ready](QNetworkReply &r) {
            auto bytes = !r.error() && r.bytesAvailable() <= 4 * 1024 * 1024 ? r.readAll() : QByteArray{};
            QMetaObject::invokeMethod(this, [guard, ready, bytes] { if (guard) ready(bytes); });
        });
}
void Api::roomThumbnail(QObject *owner, QString room, RoomImage kind, QString path, std::function<void(QImage)> ready) {
    const bool cover = kind == RoomImage::Cover;
    const auto key = (cover ? "cover/" : "face/") + room;
    auto cdnUrl = [](const QString &path) {
        QUrl url(path);
        if (!url.host().endsWith(".hdslb.com"))
            return QUrl{};
        url.setScheme("https");
        return url;
    };
    auto load = [this, owner = QPointer<QObject>(owner), cover, ready = std::move(ready)](QUrl url) {
        if (!owner || url.isEmpty())
            return;
        if (cover && !url.path().contains('@'))
            url.setPath(url.path() + "@480w_270h_1c.jpg");
        image(owner, url, cover ? QSize(480, 270) : QSize(48, 48), ready);
    };
    if (auto url = cdnUrl(path); !url.isEmpty()) {
        roomImageUrls.insert(key, new QUrl(url));
        load(url);
        return;
    }
    if (auto cached = roomImageUrls.object(key)) {
        load(*cached);
        return;
    }
    // A room can appear in several sections before its first metadata request completes.
    auto &listeners = roomImageLookups[key];
    listeners.append(std::move(load));
    if (listeners.size() > 1)
        return;
    auto resolved = [this, key, cover, cdnUrl](QJsonObject j, QString error) {
        const auto data = j["data"].toObject();
        auto path = cover ? data["user_cover"].toString() : data["info"].toObject()["face"].toString();
        if (cover && path.isEmpty())
            path = data["keyframe"].toString();
        auto url = cdnUrl(path);
        if (error.isEmpty() && !url.isEmpty())
            roomImageUrls.insert(key, new QUrl(url));
        for (auto &listener : roomImageLookups.take(key))
            listener(url);
    };
    if (cover)
        roomInfo(this, room, std::move(resolved), true);
    else
        get(this, live("/live_user/v1/UserInfo/get_anchor_in_room"), QUrlQuery({{"roomid", room}}), std::move(resolved));
}
void Api::get(QObject *o, QString p, QUrlQuery q, Reply cb) {
    request(o, p, q, std::move(cb), false);
}
void Api::post(QObject *o, QString p, QUrlQuery q, Reply cb, QDeadlineTimer deadline, std::stop_token cancel) {
    request(o, p, q, std::move(cb), true, deadline, cancel);
}
void Api::deviceId(QObject *o, std::function<void()> cb) {
    if (!device.isEmpty() || !cookieField(cookie, "buvid3").isEmpty()) {
        cb();
        return;
    }
    get(o, "https://api.bilibili.com/x/frontend/finger/spi", {}, [this, cb](auto j, auto) {
        device = j["data"].toObject()["b_3"].toString().toUtf8();
        cb();
    });
}
void Api::signedGet(QObject *owner, QString path, QUrlQuery q, Reply cb) {
    auto send = [this, owner, path, q, cb]() {
        if (mixin.isEmpty()) {
            cb({}, "无法取得接口签名参数");
            return;
        }
        QMap<QString, QString> items;
        for (auto pair : q.queryItems())
            items[pair.first] = pair.second;
        items["wts"] = QString::number(QDateTime::currentSecsSinceEpoch());
        QByteArrayList pieces;
        for (auto it = items.begin(); it != items.end(); ++it) {
            auto value = it.value();
            value.remove(QRegularExpression("[!'()*]"));
            pieces << QUrl::toPercentEncoding(it.key()) + "=" + QUrl::toPercentEncoding(value);
        }
        auto query = pieces.join('&');
        auto digest = QCryptographicHash::hash(query + mixin.toLatin1(), QCryptographicHash::Md5).toHex();
        get(owner, path, QUrlQuery(QString::fromLatin1(query + "&w_rid=" + digest)), cb);
    };
    if (!mixin.isEmpty()) {
        send();
        return;
    }
    get(owner, "https://api.bilibili.com/x/web-interface/nav", {}, [this, send](auto j, auto) {
        auto keys = j["data"].toObject()["wbi_img"].toObject();
        auto key = QFileInfo(QUrl(keys["img_url"].toString()).path()).baseName() +
                   QFileInfo(QUrl(keys["sub_url"].toString()).path()).baseName();
        static const int ix[] = {46, 47, 18, 2,  53, 8, 23, 32, 15, 50, 10, 31, 58, 3,  45, 35,
                                 27, 43, 5,  49, 33, 9, 42, 19, 29, 28, 14, 39, 12, 38, 41, 13};
        if (key.size() >= 64) {
            mixin.clear();
            for (auto i : ix)
                mixin += key[i];
        }
        send();
    });
}
void Api::play(QObject *o, QString room, int qn, bool hls, std::function<void(Plan, QString)> cb) {
    QUrlQuery q({{"room_id", room},
                 {"protocol", hls ? "1" : "0"},
                 {"format", hls ? "1,2" : "0"},
                 {"codec", "0,1"},
                 {"qn", QString::number(qn)},
                 {"platform", "web"},
                 {"ptype", "8"}});
    get(o, live("/xlive/web-room/v2/index/getRoomPlayInfo"), q, [cb, hls](auto obj, QString e) {
        Plan plan;
        plan.hls = hls;
        QList<Plan> candidates;
        auto streams =
            obj["data"].toObject()["playurl_info"].toObject()["playurl"].toObject()["stream"].toArray();
        for (auto s : streams) {
            const auto protocol = s.toObject()["protocol_name"].toString();
            if (!protocol.isEmpty() && protocol != (hls ? "http_hls" : "http_stream"))
                continue;
            for (auto f : s.toObject()["format"].toArray()) {
                const auto format = f.toObject()["format_name"].toString();
                if (!format.isEmpty() && (hls ? format != "ts" && format != "fmp4" : format != "flv"))
                    continue;
                for (auto cv : f.toObject()["codec"].toArray()) {
                    auto c = cv.toObject();
                    Plan p;
                    p.hls = hls;
                    p.codec = c["codec_name"].toString().toUpper();
                    if (p.codec != "AVC" && p.codec != "HEVC")
                        continue;
                    p.qn = c["current_qn"].toInt();
                    for (auto n : c["accept_qn"].toArray())
                        p.qualities << n.toInt();
                    for (auto u : c["url_info"].toArray()) {
                        auto host = u.toObject();
                        auto url = QUrl(host["host"].toString() + c["base_url"].toString() +
                                        host["extra"].toString());
                        if ((url.scheme() == "https" || url.scheme() == "http") && !url.host().isEmpty())
                            p.urls << url.toString(QUrl::FullyEncoded);
                    }
                    if (!p.urls.isEmpty()) {
                        if (p.codec == "AVC")
                            candidates.prepend(p);
                        else
                            candidates.append(p);
                    }
                }
            }
        }
        if (!candidates.isEmpty())
            plan = candidates.front();
        cb(plan, e);
    });
}
