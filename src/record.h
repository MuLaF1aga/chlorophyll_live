#pragma once
#include "media.h"
#include <thread>
struct RecordOptions {
    QString directory, base;
    qint64 maxBytes = 4096LL << 20, maxMs = 7200000;
};
class Recorder : public QObject {
    Q_OBJECT
  public:
    Recorder(std::shared_ptr<Ring> r, RecordOptions opt, QObject *parent = nullptr);
    ~Recorder();
    void start(bool history, QList<QJsonObject> messages, ChatSnapshot prior = {});
    void message(QJsonObject m);
    void stop();
    void join();
    std::atomic<qint64> bytes{0}, duration{0};
  signals:
    void opened(QString path, qint64 streamStart);
    void closed(QString path);
    void repairNeeded(QString path);
    void warning(QString message);
    void done(QString error);

  private:
    std::shared_ptr<Ring> ring;
    RecordOptions options;
    std::atomic_bool cancel{false};
    std::atomic_bool chatOverflow{false};
    std::atomic<qint64> end{INT64_MAX};
    std::thread thread;
    std::mutex mutex;
    std::deque<QJsonObject> queue;
    void run(Cursor cursor, ChatSnapshot prior);
};
bool repairRecording(QString path);
QList<QJsonObject> replayMessages(QString path, qint64 from, qint64 to,
                                 const std::function<bool()> &cancelled = {});
QString sideBase(QString path);
