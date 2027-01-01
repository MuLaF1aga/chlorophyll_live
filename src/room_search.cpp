#include "api.h"
#include <QTextDocumentFragment>
#include <array>

namespace {
enum Source { Anchors, Users, Rooms };
const std::array<QString, 3> types{"live_user", "bili_user", "live_room"};

QString plainText(QString text) {
    static const QRegularExpression highlight("</?em\\b[^>]*>", QRegularExpression::CaseInsensitiveOption);
    text.remove(highlight);
    if (text.contains('&')) {
        text.replace('<', "&lt;").replace('>', "&gt;");
        text = QTextDocumentFragment::fromHtml(text).toPlainText();
    }
    return text.trimmed();
}

QString matchText(const QString &text) {
    return text.normalized(QString::NormalizationForm_KC).simplified().toCaseFolded();
}

struct Hit {
    QVariantMap room;
    int rank = 0;
    bool live = false;
};

RoomSearchResults collect(const std::array<QJsonArray, 3> &sources, const QString &keyword, QString error) {
    QList<Hit> hits;
    QHash<qint64, qsizetype> byRoom;
    for (auto source : {Anchors, Users, Rooms}) {
        for (const auto &item : sources[source]) {
            const auto row = item.toObject();
            const auto id = row[source == Users ? "room_id" : "roomid"].toVariant().toLongLong();
            if (id <= 0)
                continue;
            auto index = byRoom.value(id, -1);
            if (index < 0) {
                index = hits.size();
                byRoom.insert(id, index);
                hits.append(Hit{});
                hits.last().room.insert("id", QString::number(id));
            }
            auto &hit = hits[index];
            const auto name = plainText(row["uname"].toString());
            if (!name.isEmpty() && !hit.room.contains("uname"))
                hit.room.insert("uname", name);
            const auto face = row[source == Users ? "upic" : "uface"].toString();
            if (!face.isEmpty())
                hit.room.insert("face", face);
            if (source == Rooms) {
                hit.room.insert("title", plainText(row["title"].toString()));
                hit.room.insert("cover", row["user_cover"].toString(row["cover"].toString()));
            }
            if (row.contains("live_status") || row.contains("is_live")) {
                const int status = row["live_status"].toInt(row["is_live"].toVariant().toBool() ? 1 : 0);
                hit.room.insert("live_status", status);
                hit.live = status == 1;
            }
        }
    }
    const auto needle = matchText(keyword);
    enum { ExactName, NamePrefix, NamePart, Title, Unrelated };
    for (auto &hit : hits) {
        const auto name = matchText(hit.room.value("uname").toString());
        if (name == needle)
            hit.rank = ExactName;
        else if (name.startsWith(needle))
            hit.rank = NamePrefix;
        else if (name.contains(needle))
            hit.rank = NamePart;
        else if (matchText(hit.room.value("title").toString()).contains(needle))
            hit.rank = Title;
        else
            hit.rank = Unrelated;
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) {
        return a.rank != b.rank ? a.rank < b.rank : a.live > b.live;
    });
    RoomSearchResults result;
    result.error = std::move(error);
    for (const auto &hit : hits) {
        if (hit.rank < Title)
            result.anchors.append(hit.room);
        else if (hit.rank == Title)
            result.titles.append(hit.room);
    }
    return result;
}

class RoomSearch : public QObject {
  public:
    RoomSearch(Api &api, QObject *owner, QString keyword, std::function<void(RoomSearchResults)> ready)
        : QObject(owner), api(api), keyword(std::move(keyword)), ready(std::move(ready)) {}

    void start() {
        api.deviceId(this, [this] { fetch(Anchors); });
    }

  private:
    Api &api;
    QString keyword, error;
    std::function<void(RoomSearchResults)> ready;
    std::array<QJsonArray, 3> sources;
    int pending = int(sources.size());

    void fetch(Source source) {
        QUrlQuery query({{"keyword", keyword}, {"search_type", types[source]}, {"page", "1"}});
        api.signedGet(this, "https://api.bilibili.com/x/web-interface/wbi/search/type", query,
                      [this, source](QJsonObject reply, QString failure) {
            const auto data = reply["data"].toObject();
            auto items = data["result"];
            if (items.isObject())
                items = items.toObject().value(types[source]);
            if (items.isArray())
                sources[source] = items.toArray();
            else if (failure.isEmpty() && data["numResults"].toInt(-1) != 0)
                failure = "接口未返回搜索列表";
            if (error.isEmpty())
                error = failure;
            if (source == Anchors) {
                // Reuse the signing key obtained by the first search for both remaining requests.
                fetch(Users);
                fetch(Rooms);
            }
            if (--pending == 0) {
                deleteLater();
                ready(collect(sources, keyword, error));
            }
        });
    }
};
}

void Api::searchRooms(QObject *owner, const QString &keyword, std::function<void(RoomSearchResults)> ready) {
    (new RoomSearch(*this, owner, keyword, std::move(ready)))->start();
}
