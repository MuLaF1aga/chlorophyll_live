#pragma once
#include "stream_plan.h"
#include <QtCore>
#include <QtNetwork>
#include <atomic>
#include <memory>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <future>

QByteArray flvHeader();
int tagSize(const char *p);
qint64 stamp(const char *p);
void retime(QByteArray &tag, qint64 t);
bool keyTag(QByteArrayView tag);
bool configTag(QByteArrayView tag);

// The recorder may still need its snapshot after the tab's chat model is gone.
struct ChatPageFile {
    explicit ChatPageFile(QString name) : path(std::move(name)) {}
    ~ChatPageFile() { QFile::remove(path); }
    QString path;
};
struct ChatRange {
    QString path;
    qint64 begin = 0, end = 0;
    bool valid = true;
    std::shared_ptr<ChatPageFile> file;
};
using ChatSnapshot = std::shared_future<ChatRange>;
struct Slice {
    qint64 id = 0, time = 0, origin = 0, length = 0;
    int epoch = 0;
    QString path;
    QByteArray config;
    ~Slice() {
        QFile::remove(path);
    }
};
struct Cursor {
    qint64 id = 0, pos = 0, total = 0;
    int epoch = -1;
    qint64 time = 0;
};
struct RingReadFile {
    std::shared_ptr<Slice> slice;
    QFile file;
    bool failed = false;
};
struct Block {
    QByteArray bytes, config;
    qint64 time = 0;
    int epoch = 0;
    bool first = false;
};
class Ring {
  public:
    explicit Ring(QString directory);
    ~Ring();
    bool append(QByteArrayView tag, bool boundary, const QByteArray &config, int epoch, qint64 time);
    bool publish();
    Cursor locate(qint64 time);
    bool locateByte(qint64 offset, Cursor &cursor);
    bool next(Cursor &cursor, RingReadFile &reader, Block &out, const std::atomic_bool &cancel,
              const std::atomic<qint64> *end = nullptr);
    void wake();
    void finish();
    void retain(bool active);
    qint64 first(), last(), total();

  private:
    QString dir;
    QFile writer;
    std::deque<std::shared_ptr<Slice>> slices;
    std::mutex lock;
    std::condition_variable changed;
    qint64 edge = 0, count = 0, nextId = 1, written = 0, pendingTime = 0;
    bool stopped = false, keep = false;
};

class Ingest : public QObject {
    Q_OBJECT
  public:
    explicit Ingest(std::shared_ptr<Ring> buffer) : ring(std::move(buffer)) {}
    void start(QUrl url, QString room, Plan plan, quint64 source, QByteArray agent);
    void halt();
    void setDualLine(bool enabled);
  signals:
    void ready(quint64 source, Plan plan, QSize pixels, double fps, qint64 mediaTime);
    void interrupted(quint64 source);
    void failed(quint64 source, QString message, bool switching);
    void bitrate(double mbps);
    void frameRate(double fps);
    void routeStatus(QString status, bool bothStalled);
    void routeSwitched(quint64 source, qint64 previousEdge);

  private:
    struct Feed;
    using FeedPtr = std::shared_ptr<Feed>;
    std::shared_ptr<Ring> ring;
    QNetworkAccessManager *net = nullptr;
    FeedPtr current, pending, standby;
    QTimer *monitor = nullptr;
    QDeadlineTimer retryStandby;
    int nextStandby = 0, standbyFailures = 0;
    bool dualLine = false;
    QString status;
    int epoch = 0, lastQuality = 0;
    QByteArray lastConfig, lastVideo, previousVideo, lastAudio;
    quint64 writtenSource = 0;
    QSize pixels;
    qint64 lastSourceTime = -1, lastAudioDts = -1, lastTime = 0, base = 0, origin = 0;
    FeedPtr open(QUrl url, QString room, Plan plan, quint64 source, QByteArray agent);
    static void cancel(FeedPtr &feed);
    void finished(const FeedPtr &feed);
    void maintain();
    void activate(const FeedPtr &feed);
    bool takeBuffered(FeedPtr feed, int requiredLeadMs = 0);
    void consume(const FeedPtr &feed);
    bool writeMedia(const FeedPtr &feed, QByteArrayView tag);
    bool publish(const FeedPtr &feed);
};
