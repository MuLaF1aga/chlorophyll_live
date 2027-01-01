#include "qt_wait.h"
#include "../src/ui.h"
#include <windows.h>
#include <psapi.h>
#include <algorithm>

namespace {
struct Counters {
    qint64 cpu100ns = 0, writeBytes = 0, memory = 0;
    int drops = 0, decoderDrops = 0;
    static Counters read(Player &player) {
        FILETIME created{}, exited{}, kernel{}, user{};
        GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
        auto ticks = [](FILETIME t) { return (qint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        IO_COUNTERS io{};
        GetProcessIoCounters(GetCurrentProcess(), &io);
        PROCESS_MEMORY_COUNTERS mem{};
        GetProcessMemoryInfo(GetCurrentProcess(), &mem, sizeof(mem));
        return {ticks(kernel) + ticks(user), qint64(io.WriteTransferCount), qint64(mem.WorkingSetSize),
                int(player.number("frame-drop-count")), int(player.number("decoder-frame-drop-count"))};
    }
};


}

int checkRecordPerformance(Shell &shell, bool fullWindow) {
    QElapsedTimer clock;
    clock.start();
    auto room = shell.openRoom("22908869");
    room->setMuted(true);
    auto player = room->player;
    if (!waitFor([&] { return room->qn && player->number("time-pos") >= 3; }, 30000))
        return 5;
    if (fullWindow && !waitFor([&] { return room->ring->last() > 610000 && room->ring->first() > 0; }, 720000))
        return 5;

    // Observe the real compositor submission path. No screen readback or GPU sync is added to the callback.
    QObject callbacks;
    qint64 previous = clock.nsecsElapsed(), first = 0;
    QList<double> frameIntervals;
    QObject::connect(player, &QRhiWidget::frameSubmitted, &callbacks, [&] {
        const auto now = clock.nsecsElapsed();
        frameIntervals.append((now - previous) / 1.0e6);
        if (!first)
            first = now;
        previous = now;
    });
    QJsonObject report;
    auto capture = [&](const QString &name, int ms, auto action) {
        auto before = Counters::read(*player);
        frameIntervals.clear();
        first = 0;
        auto started = clock.nsecsElapsed();
        action();
        auto actionMs = (clock.nsecsElapsed() - started) / 1.0e6;
        waitFor([&] { return (clock.nsecsElapsed() - started) / 1000000 >= ms; }, ms + 3000);
        const double windowMs = (clock.nsecsElapsed() - started) / 1.0e6;
        auto after = Counters::read(*player);
        auto frames = frameIntervals;
        std::sort(frames.begin(), frames.end());
        QJsonObject sample{{"window_ms", windowMs}, {"call_ms", actionMs}, {"frames", frames.size()},
                           {"first_submission_ms", first ? (first - started) / 1.0e6 : -1},
                           {"cpu_percent", (after.cpu100ns - before.cpu100ns) / (100.0 * windowMs * QThread::idealThreadCount())},
                           {"working_set", after.memory}, {"write_bytes", after.writeBytes - before.writeBytes},
                           {"vo_drops", after.drops - before.drops}, {"decoder_drops", after.decoderDrops - before.decoderDrops},
                           {"media_ms", room->ring->last()}, {"recorded_bytes", room->rec ? room->rec->bytes.load() : 0}};
        auto cache = QJsonDocument::fromJson(player->string("demuxer-cache-state").toUtf8()).object();
        if (cache.contains("total-bytes")) {
            sample["demux_cache_bytes"] = cache["total-bytes"];
            sample["demux_forward_bytes"] = cache["fw-bytes"];
        }
        sample["playback_speed"] = player->number("speed");
        if (!frames.isEmpty()) {
            sample["frame_interval_p50_ms"] = frames[frames.size() / 2];
            sample["frame_interval_p95_ms"] = frames[frames.size() * 95 / 100];
            sample["frame_interval_max_ms"] = frames.last();
        }
        report[name] = sample;
        return frames.size() > 1;
    };

    const auto idle = [] {};
    bool passed = capture("baseline", 8000, idle);
    qint64 startNs = 0, catchupNs = 0, requiredMs = 0;
    QTimer progress;
    progress.setTimerType(Qt::PreciseTimer);
    QObject::connect(&progress, &QTimer::timeout, &callbacks, [&] {
        if (room->rec && room->rec->bytes > 0 && room->rec->duration >= requiredMs) {
            catchupNs = clock.nsecsElapsed();
            progress.stop();
        }
    });
    passed &= capture("start", 2500, [&] {
        startNs = clock.nsecsElapsed();
        const auto edge = room->ring->last();
        requiredMs = edge - room->ring->locate(std::max<qint64>(room->ring->first(), edge - 600000)).time;
        room->record();
        progress.start(5);
    });
    passed &= capture("recording", 8000, idle);
    passed &= capture("detach", 1500, [&] { shell.detach(room); });
    passed &= room->window() != &shell;
    passed &= capture("merge", 1500, [&] { shell.merge(room); });
    passed &= room->window() == &shell && room->rec && room->rec->bytes > 0;
    passed &= capture("stop", 2500, [&] { room->stopRecord(); });
    passed &= waitFor([&] { return room->rec == nullptr; }, 8000);
    report["history_ms"] = requiredMs;
    report["backfill_ms"] = catchupNs ? (catchupNs - startNs) / 1.0e6 : -1;
    report["full_window"] = fullWindow;
    report["quality"] = room->qn;
    report["hwdec"] = player->string("hwdec-current");
    report["fps"] = room->fps;
    passed &= catchupNs > 0 && !shell.store.recorded().isEmpty();
    report["complete"] = passed;
    const bool saved = atomicWrite(shell.store.root + "/record-performance.json", QJsonDocument(report).toJson());
    shell.close();
    return saved && passed ? 0 : 5;
}
