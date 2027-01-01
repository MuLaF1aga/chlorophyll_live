#pragma once
#include <QtNetwork>
#include <QtCore>
#include <functional>
#include <memory>
#include <QImage>
#include "io.h"
#include "stream_plan.h"
using Reply = std::function<void(QJsonObject, QString)>;
enum class RoomImage { Portrait, Cover };
struct RoomSearchResults {
    QVariantList anchors, titles;
    QString error;
};
struct FanMedal {
    QString name;
    int level = 0;
    qint64 id = 0;
    static FanMedal fromJson(const QJsonObject &m) {
        return {m["medal_name"].toString(), m["level"].toInt(m["medal_level"].toInt()),
                m["medal_id"].toVariant().toLongLong()};
    }
};
QString cookieField(const QByteArray &cookie, const QByteArray &name);
QByteArray parseCookie(QString source);
QString roomNumber(QString input);
class Api : public QObject {
  public:
    explicit Api(const QString &configRoot = {});
    Api &roomSession(bool anonymous);
    QUrl endpoint(const QString &original) const {
        return endpoints.value(original, QUrl(original));
    }
    QByteArray userAgent() const {
        return ua;
    }
    IoPool io;
    void roomInfo(QObject *owner, const QString &room, Reply ready, bool allowCached = false);
    void image(const QObject *owner, const QUrl &url, QSize size, std::function<void(QImage)> ready,
               Qt::AspectRatioMode aspect = Qt::IgnoreAspectRatio);
    void roomThumbnail(QObject *owner, QString room, RoomImage kind, QString path, std::function<void(QImage)> ready);
    const QImage *cachedImage(const QUrl &url, QSize size) const;
    static QUrl stickerImageUrl(QString url);
    QByteArray cookie;
    QString uid, uname;
    QString mixin;
    QByteArray device;
    virtual void get(QObject *owner, QString path, QUrlQuery params, Reply cb);
    // With a finite deadline the caller handles timeout; expired requests may never call cb.
    virtual void post(QObject *owner, QString path, QUrlQuery params, Reply cb,
                      QDeadlineTimer deadline = QDeadlineTimer::Forever, std::stop_token cancel = {});
    void roomEmotes(QObject *owner, const QString &room, Reply cb);
    void clearRoomEmotes(const QString &room = {});
    void stickerAnimation(QObject *owner, QUrl url, std::function<void(QByteArray)> ready);
    void signedGet(QObject *owner, QString path, QUrlQuery params, Reply cb);
    void searchRooms(QObject *owner, const QString &keyword, std::function<void(RoomSearchResults)> ready);
    void play(QObject *owner, QString room, int qn, bool hls, std::function<void(Plan, QString)> cb);
    void deviceId(QObject *owner, std::function<void()> cb);
    QNetworkRequest webRequest(const QUrl &url) const;
    static QString live(QString path) {
        return "https://api.live.bilibili.com" + path;
    }

  private:
    QString configRoot;
    std::unique_ptr<Api> guest;
    QByteArray ua;
    QHash<QString, QUrl> endpoints;
    QFileSystemWatcher watcher;
    QTimer reload;
    struct ImageRequest {
        QPointer<const QObject> owner;
        std::function<void(QImage)> ready;
    };
    QCache<QString, QImage> images{2048}; // KiB, shared by room tabs and chat viewports.
    QHash<QString, QList<ImageRequest>> imageRequests;
    QCache<QString, QUrl> roomImageUrls{512};
    QHash<QString, QList<std::function<void(const QUrl &)>>> roomImageLookups;
    struct CachedRoomInfo {
        QJsonObject reply;
        QDeadlineTimer expires{60000};
    };
    QCache<QString, CachedRoomInfo> roomInfos{256};
    QHash<QString, QList<Reply>> roomInfoRequests;
    struct EmoteCatalog {
        quint64 token = 0;
        QDeadlineTimer expires{0};
        QJsonObject reply;
        QList<Reply> waiting;
    };
    QHash<QString, EmoteCatalog> emoteCatalogs;
    quint64 emoteToken = 0;
    void loadProfile(const QString &file);
    void request(QObject *, QString, QUrlQuery, Reply, bool, QDeadlineTimer deadline = QDeadlineTimer::Forever,
                 std::stop_token cancel = {});
};
