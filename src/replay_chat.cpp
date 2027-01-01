#include "replay_chat.h"
#include "record.h"
#include <algorithm>

static constexpr qint64 radius = 120000;
ReplayChatModel::ReplayChatModel(QString path, DiskWorker &worker, QObject *p)
    : QAbstractListModel(p), file(std::move(path)), disk(worker), lane(worker.context()),
      generation(std::make_shared<std::atomic<quint64>>(0)) {}
ReplayChatModel::~ReplayChatModel() {
    ++*generation;
}
int ReplayChatModel::rowCount(const QModelIndex &p) const {
    return p.isValid() ? 0 : end - first;
}
QVariant ReplayChatModel::data(const QModelIndex &i, int role) const {
    if (!i.isValid() || i.row() < 0 || i.row() >= rowCount())
        return {};
    if (role == Qt::UserRole)
        return window[rows[first + i.row()]];
    if (role == Qt::UserRole + 1)
        return 180; // Seeked history is already fully visible.
    return {};
}
void ReplayChatModel::setPosition(qint64 milliseconds, bool seek) {
    position = std::max<qint64>(0, milliseconds);
    reveal();
    const qint64 from = std::max<qint64>(0, position - radius);
    const auto covers = [&](qint64 start, qint64 finish) {
        return start >= 0 && position >= start && position <= finish && (!seek || from >= start);
    };
    if (covers(pendingFrom, pendingTo))
        return;
    if (covers(loadedFrom, loadedTo) && loadedTo - position > 30000) {
        if (pendingFrom >= 0) {
            ++*generation;
            pendingFrom = pendingTo = -1;
        }
        return;
    }
    requestWindow(from, position + radius);
}
void ReplayChatModel::requestWindow(qint64 from, qint64 to) {
    pendingFrom = from;
    pendingTo = to;
    const auto serial = ++*generation;
    QPointer<ReplayChatModel> guard(this);
    QMetaObject::invokeMethod(lane, [guard, dispatch = &disk, path = file, generation = generation,
                                     serial, from, to] {
        auto cancelled = [&] { return generation->load() != serial; };
        if (cancelled())
            return;
        auto items = replayMessages(path, from, to, cancelled);
        if (cancelled())
            return;
        QMetaObject::invokeMethod(dispatch, [guard, serial, from, to, items = std::move(items)]() mutable {
            if (!guard || guard->generation->load() != serial)
                return;
            guard->pendingFrom = guard->pendingTo = -1;
            guard->loadedFrom = from;
            guard->loadedTo = to;
            guard->beginResetModel();
            guard->window = std::move(items);
            guard->rebuildRows();
            guard->endResetModel();
            emit guard->advanced();
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}
std::pair<int, int> ReplayChatModel::range() const {
    auto start = std::lower_bound(rows.cbegin(), rows.cend(), position - radius, [this](int id, qint64 time) {
        return window[id]["offset_ms"].toInteger() < time;
    });
    auto stop = std::upper_bound(start, rows.cend(), position, [this](qint64 time, int id) {
        return time < window[id]["offset_ms"].toInteger();
    });
    return {int(start - rows.cbegin()), int(stop - rows.cbegin())};
}
void ReplayChatModel::rebuildRows() {
    rows.clear();
    rows.reserve(window.size());
    for (int i = 0; i < window.size(); ++i)
        if (!mode || mode == (window[i]["type"] == "sc" ? 2 : 1))
            rows.append(i);
    std::tie(first, end) = range();
}
void ReplayChatModel::filter(int type) {
    if (mode == type)
        return;
    beginResetModel();
    mode = type;
    rebuildRows();
    endResetModel();
    emit advanced();
}
void ReplayChatModel::reveal() {
    auto [start, stop] = range();
    if (first == start && end == stop)
        return;
    if (start < first || stop < end || start > end) {
        beginResetModel();
        first = start;
        end = stop;
        endResetModel();
    } else {
        if (start > first) {
            beginRemoveRows({}, 0, start - first - 1);
            first = start;
            endRemoveRows();
        }
        if (stop > end) {
            beginInsertRows({}, end - first, stop - first - 1);
            end = stop;
            endInsertRows();
        }
    }
    emit advanced();
}
