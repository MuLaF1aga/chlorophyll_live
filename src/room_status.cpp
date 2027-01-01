#include "room_status.h"
#include "store.h"

RoomLiveStatus RoomLiveStatus::fromInfo(const QJsonObject &data) {
    RoomLiveStatus result{data["live_status"].toInt(-1)};
    if (result.status == 1) {
        const auto value = data["live_time"];
        result.startedAt = value.toVariant().toLongLong();
        if (value.isString() && !result.startedAt) {
            // get_info returns Beijing wall time without a timezone.
            const auto start = QDateTime::fromString(value.toString() + "+08:00", "yyyy-MM-dd HH:mm:ssttt");
            if (start.isValid())
                result.startedAt = start.toSecsSinceEpoch();
        }
    }
    return result;
}

QString RoomLiveStatus::text(qint64 now) const {
    switch (status) {
    case 0: return QStringLiteral("未开播");
    case 1:
        if (startedAt > 0 && startedAt <= now)
            return QStringLiteral("已直播 ") + clockText(now - startedAt);
        return QStringLiteral("直播中");
    case 2: return QStringLiteral("轮播中");
    default: return {};
    }
}
