#pragma once
#include "chat.h"

enum class SearchField { Either, Name, Body };
struct ChatQuery {
    QByteArray word;
    SearchField field = SearchField::Either;
    int mode = 0;
    bool hideStickers = false;
    bool matches(QByteArrayView name, QByteArrayView body, int flags) const;
    bool matches(const QJsonObject &m, qint64 viewerUid) const;
};
QString foldChatText(QStringView text);
QString chatMatchHtml(const QString &text, const QString &word, bool highlight, int length);
using ChatHits = QList<QPair<int, QJsonObject>>;

// All file handles, normalized pages and per-query bitmaps belong to this room's worker.
class ChatSearchIndex : public QObject {
    Q_OBJECT
  public:
    std::atomic<int> generation{0};
    void scan(int token, ChatModel::Source source, ChatQuery query);
    void fetch(int token, int offset);
    void warm(int token, const ChatModel::Source &source);
    void clear();
  signals:
    void progress(int token, int count, bool done, bool incomplete);
    void results(int token, int offset, ChatHits hits);
  private:
    struct Block { qint64 start; int bytes; };
    struct Matches { QBitArray bits; int count = 0; };
    std::unique_ptr<QTemporaryFile> indexFile;
    QHash<int, Block> blocks;
    QHash<int, Matches> matches;
    ChatModel::Source source;
    ChatQuery current;
    QList<int> prefixHits;
    int total = 0;
    bool indexError = false;
    QByteArray normalizedPage(const ChatModel::Source &s, QFile &raw, int page, bool &ok, int token);
};
