#pragma once
#include <QtNetwork/QNetworkReply>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

// Adapt the remuxed HLS bytes to the same streaming device consumed by the FLV ingest.
class HlsReply final : public QNetworkReply {
  public:
    HlsReply(QUrl url, QString room, QByteArray agent, QObject *owner);
    ~HlsReply() override;
    void abort() override;
    qint64 bytesAvailable() const override;
    bool isSequential() const override {
        return true;
    }

  protected:
    qint64 readData(char *buffer, qint64 size) override;

  private:
    std::atomic_bool canceled{false};
    mutable std::mutex mutex;
    std::condition_variable writable;
    QByteArray pending;
    bool notified = false;
    std::thread thread;
    int push(const uint8_t *bytes, int size);
    int remux(QByteArray url, QByteArray referer, const QByteArray &agent);
};
