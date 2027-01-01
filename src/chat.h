#pragma once
#include "api.h"
#include "media.h"
#include "chat_pages.h"
#include "chat_list.h"
#include <QtWebSockets/QWebSocket>
#include <QtWidgets>
class ChatSocket : public QObject {
    Q_OBJECT
  public:
    void open(QNetworkRequest request, QByteArray credentials);
    void receive(QByteArrayView bytes);
  signals:
    void messages(QList<QJsonObject> batch);
    void authenticated();
    void disconnected();
  private:
    QWebSocket *ws = nullptr;
    QByteArray auth;
    void unpack(QByteArrayView packet, QList<QJsonObject> &batch, int depth = 0);
};
class ChatWire : public QObject {
    Q_OBJECT
  public:
    ChatWire(Api &api, QString room, QObject *parent = nullptr);
    ~ChatWire() override;
    static QJsonObject authentication(const Api &api, const QString &room, const QString &token);
    void begin();
    void acceptPacket(QByteArray bytes);
  signals:
    void arrived(QList<QJsonObject>);
    void status(QString);

  private:
    Api &api;
    QString room;
    ChatSocket *socket;
    QTimer retry;
    int attempts = 0;
};
bool isFilterableSticker(const QJsonObject &message, qint64 viewerUid);
class ChatModel : public QAbstractListModel {
    Q_OBJECT
  public:
    ChatModel(QString cache, DiskWorker &disk, QObject *parent, qint64 viewerUid = 0);
    ~ChatModel() override;
    int rowCount(const QModelIndex &p = {}) const override;
    QVariant data(const QModelIndex &i, int role) const override;
    void add(QList<QJsonObject> batch);
    void filter(int type, bool hideStickers = false);
    ChatSnapshot snapshot(qint64 from);
    QJsonObject at(int id) const;
    // Live keys are the sequence in the recording spool. Prefix keys count down from -2.
    int keyAtRow(int row) const;
    int rowForKey(int key) const;
    int liveCount() const { return counts.total; }
    void beginSession(qint64 viewerUid = 0);
    void addHistory(QList<QJsonObject> messages, QJsonObject firstWaiting = {});
    struct Source {
        SealedChatPages sealed;
        int first = 0, end = 0, tailStart = 0;
        QList<QJsonObject> tail;
        QList<QPair<int, QJsonObject>> prefix;
        bool incomplete = false, storageFailed = false;
        qint64 viewerUid = 0;
    };
    Source searchSource() const;
    int filterMode() const { return mode; }
    bool stickersHidden() const { return hideStickers; }
  signals:
    void storageError();
    void prefixChanging();
    void prefixChanged();
    void liveAdded(int first, QList<QJsonObject> messages);
    void pagesCommitted();
    void sessionReset();
  private:
    struct Counts { int total = 0, sc = 0, stickers = 0; };
    struct Group {
        Counts before;
        QBitArray sc, stickers;
    };
    struct Recent { QJsonObject message; qint64 arrival; };
    ChatPages *pages;
    QElapsedTimer elapsed;
    QList<Group> groups;
    QList<Recent> hot;
    Counts counts;
    Counts sessionStart;
    qint64 viewerUid;
    SealedChatPages sealed;
    QList<QPair<int, QJsonObject>> prefix;
    QList<int> visiblePrefix;
    int nextPrefixKey = -2;
    qint64 firstLiveTime = 0;
    bool firstLiveFine = false;
    struct Candidate {
        int key;
        QJsonObject message;
        bool exact = false, unique = true, scanning = false;
        int fine = 0;
    };
    QList<Candidate> history;
    std::shared_ptr<std::atomic_bool> historyScanSession;
    static bool observe(QList<Candidate> &items, const QJsonObject &m);
    void publishHistory();
    void rebuildPrefix();
    int prefixRows() const { return visiblePrefix.isEmpty() ? 0 : int(visiblePrefix.size()) + 1; }
    int mode = 0;
    bool hideStickers = false;
    bool pageError = false;
    mutable QCache<int, QList<QJsonObject>> cold{2};
    mutable QCache<int, QJsonObject> visible{128};
    mutable QHash<int, QSet<int>> requests;
    int visibleCount(Counts items) const;
    bool accepts(bool sc, bool sticker) const;
    int firstFilteredRow(int page) const;
    int idAtRow(int row) const;
};
QList<QJsonObject> recentChatMessages(const QJsonObject &data);
QList<QJsonObject> activeSuperChatMessages(const QJsonObject &data);
class ChatDelegate : public QStyledItemDelegate {
  public:
    ChatDelegate(Api &api, QAbstractItemView *view);
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &index) const override;
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &) const override;
    void setEditorData(QWidget *editor, const QModelIndex &index) const override;
    void setModelData(QWidget *, QAbstractItemModel *, const QModelIndex &) const override {}
    void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &opt, const QModelIndex &index) const override;

  private:
    Api &api;
    QAbstractItemView *view;
    mutable QLabel bodyMeasure;
    mutable QTimer animation;
    mutable QSet<QString> pending;
};
