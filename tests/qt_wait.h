#pragma once
#include <QEventLoop>
#include <QTimer>
#include <functional>

inline bool waitFor(const std::function<bool()> &condition, int timeoutMs = 2000, int pollMs = 10) {
    if (condition())
        return true;
    QEventLoop loop;
    QTimer poll, timeout;
    poll.setTimerType(Qt::PreciseTimer);
    timeout.setSingleShot(true);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (condition())
            loop.quit();
    });
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start(pollMs);
    timeout.start(timeoutMs);
    loop.exec();
    return condition();
}
