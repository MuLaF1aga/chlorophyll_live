#pragma once
#include <QtGlobal>

namespace liveCatchUp {
constexpr qint64 startMs = 1500;

// HLS needs enough headroom for the next segment to arrive as a batch.
constexpr qint64 bufferMs(bool hls) { return hls ? 3500 : 850; }

constexpr double automaticSpeed(qint64 delayMs, double currentSpeed, bool hls) {
    if (delayMs <= bufferMs(hls))
        return 1.0;
    // Once started, keep the fastest tier reached until the buffer target.
    if (delayMs >= 3000 || currentSpeed == 1.5)
        return 1.5;
    if (delayMs >= startMs || currentSpeed > 1.0)
        return 1.12;
    return 1.0;
}
}
