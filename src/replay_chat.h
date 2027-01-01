#pragma once
#include "api.h"
#include <atomic>
#include <memory>

// Only messages up to the playback clock are visible. The rest of the window is prefetched.
class ReplayChatModel : public QAbstractListModel {
    Q_OBJECT
  public:
    ReplayChatModel(QString file, DiskWorker &disk, QObject *parent = nullptr);
    ~ReplayChatModel() override;
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    void setPosition(qint64 milliseconds, bool seek = false);
    bool containsPosition() const { return loadedFrom >= 0 && position >= loadedFrom && position <= loadedTo; }
    void filter(int type);
  signals:
    void advanced();
  private:
    QString file;
    DiskWorker &disk;
    QObject *lane;
    std::shared_ptr<std::atomic<quint64>> generation;
    QList<QJsonObject> window;
    QList<int> rows;
    int mode = 0, first = 0, end = 0;
    qint64 position = 0, loadedFrom = -1, loadedTo = -1, pendingFrom = -1, pendingTo = -1;
    void requestWindow(qint64 from, qint64 to);
    void rebuildRows();
    std::pair<int, int> range() const;
    void reveal();
};
