#pragma once
#include <QString>
#include <QJsonObject>

struct SendFeedback {
    QString error;
    qint64 retryAt = 0, unblockAt = 0;
    bool blocked = false;
    bool apply(const QJsonObject &response, const QString &requestError, qint64 now);
    void roomState(const QJsonObject &block, qint64 now);
};
