#include "chat_pages.h"
#include <algorithm>

ChatPages::~ChatPages() {
    delete file; // Close the native file before releasing our reference to its path.
}
void ChatPages::open(const QString &directory) {
    QDir().mkpath(directory);
    file = new QTemporaryFile(directory + "/dm-XXXXXX.dmpage", this);
    usable = file->open();
    if (usable) {
        backing = std::make_shared<ChatPageFile>(file->fileName());
        file->setAutoRemove(false);
    } else {
        emit failed();
    }
}
void ChatPages::append(const QList<QJsonObject> &messages) {
    if (!usable)
        return;
    QByteArray bytes;
    for (const auto &m : messages) {
        const auto time = m["stream_ms"].toInteger();
        if (count++ % pageSize == 0)
            pages.append({length + bytes.size(), time});
        pages.last().lastTime = time;
        bytes.append(QJsonDocument(m).toJson(QJsonDocument::Compact));
        bytes.append('\n');
        if (count % pageSize == 0)
            ends.append(length + bytes.size());
    }
    if (!file->seek(length) || file->write(bytes) != bytes.size()) {
        usable = false;
        emit failed();
        return;
    }
    length += bytes.size();
    if (count / pageSize != (count - messages.size()) / pageSize) {
        if (file->flush()) {
            published = int(ends.size());
            emit committed({backing, ends});
        } else {
            usable = false;
            emit failed();
        }
    }
}
void ChatPages::read(int page) {
    QList<QJsonObject> items;
    if (usable && page >= 0 && page < pages.size() && file->seek(pages[page].start)) {
        const int n = std::min(pageSize, count - page * pageSize);
        items.reserve(n);
        for (int i = 0; i < n; ++i)
            items.append(QJsonDocument::fromJson(file->readLine()).object());
    }
    emit ready(page, std::move(items));
}
ChatRange ChatPages::snapshot(qint64 from) {
    if (!usable || !file->flush())
        return {{}, 0, 0, false};
    auto it = std::lower_bound(pages.cbegin(), pages.cend(), from,
                               [](const Page &p, qint64 time) { return p.lastTime < time; });
    if (it == pages.cend())
        return {file->fileName(), length, length};
    if (!file->seek(it->start))
        return {{}, 0, 0, false};
    while (file->pos() < length) {
        const auto offset = file->pos();
        auto line = file->readLine();
        if (line.isEmpty())
            return {{}, 0, 0, false};
        if (QJsonDocument::fromJson(line).object()["stream_ms"].toInteger() >= from)
            return {file->fileName(), offset, length, true, backing};
    }
    return {file->fileName(), length, length};
}
