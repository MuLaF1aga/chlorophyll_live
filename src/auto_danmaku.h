#pragma once
#include <QStringList>

class Store;

inline constexpr int defaultDanmakuLimit = 20;
inline constexpr int maxDanmakuLimit = 500;
qsizetype danmakuLength(QStringView text);

struct DanmakuItem {
    // Stored mode 2 used Unicode scalar counts. Its checkpoints refer to different chunks.
    enum Mode { Repeat = 0, Lines = 1, LegacySplit = 2, Split = 3 };
    qint64 id = 0;
    Mode mode = Repeat;
    QString title, body;
    int chars = defaultDanmakuLimit, seconds = 10, sent = 0;

    bool story() const { return mode != Repeat; }
    bool operator==(const DanmakuItem &) const = default;
    QStringList messages(QString &error) const;
    static QList<DanmakuItem> library(Store &store, bool stories);
    bool save(Store &store);
    bool setProgress(Store &store, int count);
    bool remove(Store &store) const;
};
