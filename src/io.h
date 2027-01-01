#pragma once
#include <QtNetwork>
#include <array>
#include <functional>
#include <optional>
#include <mutex>
#include <stop_token>

bool atomicWrite(QString path, QByteArray bytes);

// A lane owns its connections, sockets and queued work on one event-loop thread.
class IoLane : public QObject {
  public:
    enum class Pool { General, Chat, RoomInfo };
    // Callers with their own timeout may discard queued work after its deadline.
    void request(QNetworkRequest request, std::optional<QByteArray> body,
                 std::function<void(QNetworkReply &)> finished, QDeadlineTimer deadline = QDeadlineTimer::Forever,
                 std::stop_token cancel = {}, Pool pool = Pool::General);
    // Called on this lane from a reply handler. Other active replies can still finish.
    void retire(Pool pool, QNetworkReply &reply);

  private:
    struct Network : QNetworkAccessManager {
        using QNetworkAccessManager::QNetworkAccessManager;
        int active = 0;
    };
    QHash<Pool, Network *> networks;
};

class IoPool {
  public:
    ~IoPool();
    IoLane *forHost(const QString &host);
    IoLane *next();

  private:
    std::array<QThread, 4> threads;
    std::array<IoLane *, 4> lanes{};
    unsigned cursor = 0;
    IoLane *lane(size_t index);
};

// Filesystem work that must observe earlier writes is queued on this one lane.
class DiskWorker : public QObject {
  public:
    ~DiskWorker() override;
    QObject *context();
    void writeFile(QString path, QByteArray bytes);
    bool writeFileSync(QString path, QByteArray bytes);
    void drain();
  private:
    QThread thread;
    QObject *worker = nullptr;
    std::mutex writeLock;
    QHash<QString, QByteArray> pending, written;
    bool writing = false;
};
