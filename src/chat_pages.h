#pragma once
#include "media.h"

struct SealedChatPages {
    std::shared_ptr<ChatPageFile> file;
    QList<qint64> ends; // Exclusive byte offsets of flushed, complete pages.
};

class ChatPages : public QObject {
    Q_OBJECT
  public:
    ~ChatPages() override;
    static constexpr int pageSize = 500;
    void open(const QString &directory);
    void append(const QList<QJsonObject> &messages);
    void read(int page);
    ChatRange snapshot(qint64 from);
    SealedChatPages committedPages() const { return {backing, ends.mid(0, published)}; }
  signals:
    void ready(int page, QList<QJsonObject> items);
    void failed();
    void committed(SealedChatPages pages);
  private:
    struct Page { qint64 start, lastTime; };
    QTemporaryFile *file = nullptr;
    std::shared_ptr<ChatPageFile> backing;
    QList<Page> pages;
    QList<qint64> ends;
    qint64 length = 0;
    int count = 0;
    int published = 0;
    bool usable = false;
};
