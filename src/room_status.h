#pragma once
#include <QDateTime>
#include <QJsonObject>

struct RoomLiveStatus {
    int status = -1;
    qint64 startedAt = 0;
    static RoomLiveStatus fromInfo(const QJsonObject &data);
    QString text(qint64 now = QDateTime::currentSecsSinceEpoch()) const;
};
