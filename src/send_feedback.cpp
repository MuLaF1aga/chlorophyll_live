#include "send_feedback.h"
#include <QVariant>

static qint64 endTime(const QJsonObject &block, qint64 now) {
    for (auto key : {"unblock_time", "block_end_time", "end_time", "block_time"}) {
        const auto value = block.value(key);
        const auto seconds = value.isString() ? value.toString().toLongLong() : value.toInteger();
        if (seconds > now / 1000 && seconds <= 32503680000LL)
            return seconds * 1000;
    }
    return 0;
}
void SendFeedback::roomState(const QJsonObject &block, qint64 now) {
    const auto flag = block.value("block_user");
    const auto end = endTime(block, now);
    if (!flag.isBool() && !flag.isDouble() && !end)
        return;
    const bool wasBlocked = blocked;
    blocked = (flag.isBool() || flag.isDouble()) ? flag.toVariant().toBool() : end > 0;
    unblockAt = blocked ? end : 0;
    if (wasBlocked && !blocked)
        error.clear();
}
bool SendFeedback::apply(const QJsonObject &response, const QString &requestError, qint64 now) {
    const auto server = response["message"].toString().trimmed();
    if (requestError.isEmpty() && response["code"].toInt(-1) == 0 &&
        (server.isEmpty() || server == "0" || server.compare("success", Qt::CaseInsensitive) == 0)) {
        error.clear();
        return true;
    }
    const auto reason = server.isEmpty() ? requestError : server;
    if (reason.contains("禁言") || reason.contains("封禁")) {
        blocked = true;
        const auto data = response["data"].toObject();
        unblockAt = endTime(data, now);
        if (!unblockAt)
            unblockAt = endTime(data["block_info"].toObject(), now);
        error = reason;
    } else if (reason.contains("太快") || reason.contains("过快") || reason.contains("频繁") ||
               reason.contains("频率") || reason.contains("冷却")) {
        retryAt = now + 3000;
        error.clear();
    } else if (reason == "f" || reason.contains("敏感") || reason.contains("违规") ||
               reason.contains("审核") || reason.contains("屏蔽")) {
        error = "内容包含敏感词或未通过审核，未发出";
    } else {
        error = reason.isEmpty() ? QStringLiteral("发送失败，请稍后重试") : reason;
    }
    return false;
}
