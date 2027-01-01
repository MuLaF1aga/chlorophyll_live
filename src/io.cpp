#include "io.h"
#include "brand.h"

bool atomicWrite(QString path, QByteArray bytes) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

void IoLane::retire(Pool pool, QNetworkReply &reply) {
    // Concurrent failures on an old connection must not evict its replacement.
    if (networks.value(pool) == reply.manager())
        networks.remove(pool);
}

void IoLane::request(QNetworkRequest request, std::optional<QByteArray> body,
                     std::function<void(QNetworkReply &)> finished, QDeadlineTimer deadline, std::stop_token cancel,
                     Pool pool) {
    QMetaObject::invokeMethod(this, [this, pool, deadline, cancel, request = std::move(request), body = std::move(body),
                                     finished = std::move(finished)] {
        auto &network = networks[pool];
        if (!network)
            network = new Network(this);
        if (deadline.hasExpired() || cancel.stop_requested())
            return;
        ++network->active;
        auto reply = body ? network->post(request, *body) : network->get(request);
        using Abort = std::stop_callback<std::function<void()>>;
        std::shared_ptr<Abort> abort;
        if (cancel.stop_possible()) {
            // QNetworkAccessManager may still have the POST queued behind other requests.
            abort = std::make_shared<Abort>(cancel, [this, reply = QPointer<QNetworkReply>(reply)] {
                QMetaObject::invokeMethod(this, [reply] {
                    if (reply && reply->isRunning())
                        reply->abort();
                }, Qt::QueuedConnection);
            });
        }
        // On Windows the timer can fire just before hasExpired() changes. Never
        // report our own timeout abort as an HTTP 0 error to the caller.
        auto timedOut = deadline.isForever() ? nullptr : std::make_shared<bool>(false);
        connect(reply, &QNetworkReply::finished, reply, [this, pool, network, reply, finished, deadline, abort, timedOut] {
            if (deadline.hasExpired() || (timedOut && *timedOut))
                retire(pool, *reply);
            else
                finished(*reply);
            reply->deleteLater();
            if (--network->active == 0 && networks.value(pool) != network)
                network->deleteLater();
        });
        if (timedOut)
            QTimer::singleShot(deadline.remainingTimeAsDuration(), Qt::PreciseTimer, reply, [reply, timedOut] {
                if (reply->isRunning()) {
                    *timedOut = true;
                    reply->abort();
                }
            });
    }, Qt::QueuedConnection);
}

IoLane *IoPool::lane(size_t index) {
    if (!lanes[index]) {
        auto &thread = threads[index];
        thread.setObjectName(productName + QStringLiteral(" IO %1").arg(index + 1));
        auto *worker = new IoLane;
        worker->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        lanes[index] = worker;
        thread.start();
    }
    return lanes[index];
}

IoLane *IoPool::forHost(const QString &host) {
    // Reuse the same TLS connection pool for consecutive requests to an API host.
    return lane(qHash(host) % lanes.size());
}

IoLane *IoPool::next() {
    return lane(cursor++ % lanes.size());
}

IoPool::~IoPool() {
    for (auto &thread : threads)
        thread.quit();
    for (auto &thread : threads)
        thread.wait();
}
QObject *DiskWorker::context() {
    if (!worker) {
        worker = new QObject;
        worker->moveToThread(&thread);
        thread.setObjectName(productName + " storage");
        connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        thread.start();
    }
    return worker;
}
void DiskWorker::writeFile(QString path, QByteArray bytes) {
    {
        std::lock_guard lock(writeLock);
        pending.insert(std::move(path), std::move(bytes));
        if (writing)
            return;
        writing = true;
    }
    QMetaObject::invokeMethod(context(), [this] {
        for (;;) {
            QHash<QString, QByteArray> batch;
            {
                std::lock_guard lock(writeLock);
                if (pending.isEmpty()) {
                    writing = false;
                    return;
                }
                batch.swap(pending);
            }
            for (auto it = batch.cbegin(); it != batch.cend(); ++it)
                if ((!written.contains(it.key()) || written.value(it.key()) != it.value()) &&
                    atomicWrite(it.key(), it.value()))
                    written.insert(it.key(), it.value());
        }
    }, Qt::QueuedConnection);
}
void DiskWorker::drain() {
    if (worker)
        QMetaObject::invokeMethod(worker, [] {}, Qt::BlockingQueuedConnection);
}
bool DiskWorker::writeFileSync(QString path, QByteArray bytes) {
    bool ok = false;
    QMetaObject::invokeMethod(context(), [&] {
        ok = atomicWrite(path, bytes);
        if (ok)
            written.insert(path, bytes);
    }, Qt::BlockingQueuedConnection);
    return ok;
}
DiskWorker::~DiskWorker() {
    if (worker) {
        drain();
        thread.quit();
        thread.wait();
    }
}
