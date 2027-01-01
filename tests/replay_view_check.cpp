#include "qt_wait.h"
#include "../src/ui.h"
#include <QScopeGuard>
#include <windows.h>
#include <psapi.h>
#include <stdexcept>
#include <algorithm>

void checkChatSelection(Store &store) {
    Api api;
    ChatModel model(store.cache + "/dm", store.disk, nullptr);
    const QString normal = QStringLiteral("今天一起看直播 😀");
    const QString sc = QStringLiteral("这是一条会自动换行的醒目留言。").repeated(3);
    model.add({QJsonObject{{"type", "normal"}, {"name", "观众"}, {"text", normal}},
               QJsonObject{{"type", "sc"}, {"price", 50}, {"text", sc}}});
    ChatListView view;
    view.setModel(&model);
    view.setItemDelegate(new ChatDelegate(api, &view));
    view.resize(240, 360);
    view.show();
    if (!waitFor([&] { return view.indexWidget(model.index(1)) != nullptr; }))
        throw std::runtime_error("missing visible chat body");
    auto openMenu = [](QWidget *target, QPoint pos) {
        QContextMenuEvent event(QContextMenuEvent::Mouse, pos, target->mapToGlobal(pos));
        QApplication::sendEvent(target, &event);
        return qobject_cast<QMenu *>(QApplication::activePopupWidget());
    };
    auto copyMessage = [](QMenu *menu, const QString &expected) {
        if (!menu || menu->actions().size() != 1 || menu->actions().first()->text() != "Copy")
            throw std::runtime_error("expected only Copy on an unselected chat item");
        menu->actions().first()->trigger();
        menu->close();
        if (QApplication::clipboard()->text() != expected)
            throw std::runtime_error("Copy did not copy the full chat body");
    };
    copyMessage(openMenu(view.indexWidget(model.index(0)), {5, 5}), normal);
    copyMessage(openMenu(view.viewport(), view.visualRect(model.index(1)).topLeft() + QPoint(12, 12)), sc);
    if (openMenu(view.viewport(), view.viewport()->rect().bottomRight()))
        throw std::runtime_error("chat menu opened outside a message");
    auto mouse = [&](QLabel *label, QEvent::Type type, QPoint pos) {
        const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(type, pos, label->mapToGlobal(pos), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(label, &event);
    };
    for (int row : {0, 1}) {
        auto *body = qobject_cast<QLabel *>(view.indexWidget(model.index(row)));
        if (!body || view.viewport()->childAt(body->geometry().center()) != body)
            throw std::runtime_error("chat text does not receive mouse input");
        const auto text = body->text();
        const auto metrics = body->fontMetrics();
        const QPoint start(metrics.horizontalAdvance(text.left(1)), metrics.height() / 2);
        const QPoint end = row == 0 ? QPoint(metrics.horizontalAdvance(text.left(4)), start.y())
                                    : body->rect().bottomRight();
        if (row == 1 && body->height() < metrics.height() * 2)
            throw std::runtime_error("SC body did not wrap");
        mouse(body, QEvent::MouseButtonPress, row == 0 ? start : end);
        mouse(body, QEvent::MouseMove, row == 0 ? end : start);
        model.add({QJsonObject{{"type", "normal"}, {"text", "新弹幕"}}});
        view.viewport()->repaint();
        mouse(body, QEvent::MouseButtonRelease, row == 0 ? end : start);
        const auto selected = row == 0 ? normal.mid(1, 3) : sc.mid(1);
        if (body->selectedText() != selected)
            throw std::runtime_error("incorrect mouse-selected chat text");
        auto *menu = openMenu(body, start);
        auto *copy = menu ? menu->findChild<QAction *>("edit-copy") : nullptr;
        if (!copy)
            throw std::runtime_error("missing native Copy for selected chat text");
        copy->trigger();
        menu->close();
        if (QApplication::clipboard()->text() != selected)
            throw std::runtime_error("Copy ignored the chat text selection");
    }
    model.filter(2);
    if (!waitFor([&] { return view.indexWidget(model.index(0)) != nullptr; }))
        throw std::runtime_error("missing chat body after filtering");
    auto *filtered = qobject_cast<QLabel *>(view.indexWidget(model.index(0)));
    if (!filtered || filtered->text() != sc || filtered->hasSelectedText())
        throw std::runtime_error("stale chat selection after filtering");
    QPointer<QMenu> pendingCopy = openMenu(filtered, {5, 5});
    model.filter(0);
    model.add(QList<QJsonObject>(2100, QJsonObject{{"type", "normal"}, {"text", "最新消息"}}));
    view.scrollToBottom();
    if (!waitFor([&] { return view.indexWidget(model.index(model.rowCount() - 1)) != nullptr; }) ||
        view.indexWidget(model.index(0)))
        throw std::runtime_error("chat labels did not follow the viewport");
    copyMessage(pendingCopy, sc);
    view.scrollTo(model.index(0), QAbstractItemView::PositionAtTop);
    if (!waitFor([&] {
            auto *first = qobject_cast<QLabel *>(view.indexWidget(model.index(0)));
            return first && first->text() == normal && !first->hasSelectedText();
        }))
        throw std::runtime_error("historical chat text did not reload");
}

class ScrollProbe : public ChatListView {
  public:
    bool sample = false;
    QList<double> paintTimes;
    void paintEvent(QPaintEvent *event) override {
        QElapsedTimer timer;
        timer.start();
        ChatListView::paintEvent(event);
        if (sample)
            paintTimes.append(timer.nsecsElapsed() / 1.0e6);
    }
};
QJsonObject checkChatScroll(Store &store, ChatModel &model) {
    Api api;
    ScrollProbe view;
    model.filter(0);
    view.setModel(&model);
    view.setItemDelegate(new ChatDelegate(api, &view));
    view.resize(355, 590);
    view.show();
    // A hidden console launch can suppress the process's first ShowWindow call.
    // Expose the test viewport before timing actual Windows paint events.
    ShowWindow(reinterpret_cast<HWND>(view.winId()), SW_SHOWNOACTIVATE);
    QCoreApplication::processEvents();
    view.sample = true;
    int steps = 0, inserted = 0;
    qint64 lastInsertion = 0;
    QList<double> scrollCost, insertCost, intervals;
    qint64 previous = 0;
    QElapsedTimer elapsed;
    QEventLoop loop;
    QTimer tick;
    tick.setTimerType(Qt::PreciseTimer);
    tick.setInterval(8);
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
        auto now = elapsed.nsecsElapsed();
        if (previous)
            intervals.append((now - previous) / 1e6);
        previous = now;
        QElapsedTimer step;
        step.start();
        auto *bar = view.verticalScrollBar();
        if (!(steps % 15))
            bar->setValue(int((qint64(steps / 15 + 1) * 7919 % 90000) * bar->maximum() / 100000));
        else
            bar->setValue(bar->value() + 42);
        scrollCost.append(step.nsecsElapsed() / 1e6);
        const auto wallMs = elapsed.elapsed();
        if (wallMs - lastInsertion >= 50) {
            step.restart();
            QList<QJsonObject> incoming;
            while (inserted < wallMs * 30 / 1000) {
                incoming.append(QJsonObject{{"type", "normal"}, {"name", "测试观众"}, {"text", "同步插入"},
                                            {"stream_ms", 100001 + inserted++}});
            }
            model.add(std::move(incoming));
            lastInsertion = wallMs;
            insertCost.append(step.nsecsElapsed() / 1e6);
        }
        if (++steps == 150)
            loop.quit();
    });
    elapsed.start();
    tick.start();
    loop.exec();
    tick.stop();
    view.sample = false;
    const auto totalMs = elapsed.elapsed();
    auto paints = view.paintTimes;
    if (paints.size() < 10) {
        qWarning() << "Scroll probe" << totalMs << steps << paints.size() << view.isVisible()
                   << view.windowHandle()->isExposed() << view.verticalScrollBar()->value()
                   << view.verticalScrollBar()->maximum() << view.model()->rowCount();
        throw std::runtime_error("scroll did not paint through the native viewport");
    }
    std::sort(paints.begin(), paints.end());
    auto p95 = [](QList<double> values) {
        std::sort(values.begin(), values.end());
        return values[values.size() * 95 / 100];
    };
    view.verticalScrollBar()->setValue(0);
    QEventLoop settle;
    QTimer::singleShot(100, &settle, &QEventLoop::quit);
    settle.exec();
    view.grab().save(store.root + "/chat-viewport.png");
    return {{"scroll_steps", steps}, {"rows_added", inserted}, {"elapsed_ms", totalMs}, {"paints", paints.size()},
            {"paint_p95_ms", p95(paints)}, {"paint_max_ms", paints.last()}, {"interval_p95_ms", p95(intervals)},
            {"scroll_call_p95_ms", p95(scrollCost)}, {"insert_call_p95_ms", p95(insertCost)}};
}

class PaintProbe : public ChatDelegate {
  public:
    QElapsedTimer timer;
    qint64 target = -1;
    mutable qint64 painted = -1;
    PaintProbe(Api &api, QAbstractItemView *view) : ChatDelegate(api, view) {}
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        ChatDelegate::paint(p, option, index);
        if (target < 0 || painted >= 0 || index.row() + 1 != index.model()->rowCount())
            return;
        const auto message = index.data(Qt::UserRole).toJsonObject();
        const auto offset = message["offset_ms"].toInteger(-1000);
        if (offset <= target && target - offset < 81)
            painted = timer.elapsed();
    }
};

QJsonArray checkReplayView(Store &store, const QString &media, const QString &sidecarMedia) {
    const auto link = QDir::toNativeSeparators(sidecarMedia).toStdWString();
    const auto original = QDir::toNativeSeparators(QFileInfo(media).absoluteFilePath()).toStdWString();
    if (!CreateHardLinkW(link.c_str(), original.c_str(), nullptr) &&
        !CreateSymbolicLinkW(link.c_str(), original.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))
        return {QJsonObject{{"skipped", "Windows could not link the external fixture beside the test sidecars"}}};
    auto removeLink = qScopeGuard([&] { QFile::remove(sidecarMedia); });
    Api api(store.root);
    store.settings["hotkey"] = false;
    store.settings["volume"] = 0;
    Shell shell(store, api);
    shell.resize(1150, 670);
    shell.show();
    auto room = shell.openRoom("回放", sidecarMedia);

    if (!waitFor([&] { return room->player->number("duration") > 16000 && room->player->number("time-pos") > 0.1; }, 10000))
        throw std::runtime_error("could not open long fixture in normal replay window");
    room->player->property("pause", "yes");
    auto view = room->findChild<QAbstractItemView *>();
    if (!view || view->model() != room->model)
        throw std::runtime_error("missing replay chat view");
    auto probe = new PaintProbe(api, view);
    view->setItemDelegate(probe);
    QJsonArray result;
    for (qint64 target : {11920000, 11923500, 5000000, 14800000, 61000}) {
        probe->target = target;
        probe->painted = -1;
        probe->timer.restart();
        room->seek(target);
        auto callTime = probe->timer.elapsed();
        if (!waitFor([&] { return probe->painted >= 0; }, 4000)) {
            auto last = room->model->index(room->model->rowCount() - 1);
            qWarning() << "Seek without observed row" << target << room->model->rowCount()
                       << last.data(Qt::UserRole).toJsonObject()["offset_ms"].toInteger()
                       << view->visualRect(last) << view->viewport()->rect()
                       << view->verticalScrollBar()->value() << view->verticalScrollBar()->maximum()
                       << room->player->number("time-pos");
            throw std::runtime_error("chat view did not paint the sought timeline position");
        }
        result.append(QJsonObject{{"target_ms", target}, {"painted_ms", probe->painted},
                                  {"seek_call_ms", callTime}, {"visible_history_rows", room->model->rowCount()}});
    }
    // Two in-flight seeks must leave the last requested slice on screen.
    room->seek(10000000);
    probe->target = 2000000;
    probe->painted = -1;
    probe->timer.restart();
    room->seek(probe->target);
    if (!waitFor([&] { return probe->painted >= 0; }, 4000))
        throw std::runtime_error("superseded chat seek replaced current result");
    result.append(QJsonObject{{"target_ms", probe->target}, {"painted_ms", probe->painted}, {"rapid_seek", true}});
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        result.append(QJsonObject{{"room_working_set", qint64(memory.WorkingSetSize)}});
    shell.close();
    return result;
}
