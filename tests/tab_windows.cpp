#include "../src/ui.h"
#include "qt_wait.h"
#include <stdexcept>
#include <windows.h>

int checkTabWindows(Shell &initial, const QString &file) {
    auto check = [](bool ok, const char *message) {
        if (!ok)
            throw std::runtime_error(message);
    };
    auto mouse = [](QWidget *widget, QEvent::Type type, QPoint global) {
        const bool move = type == QEvent::MouseMove;
        QMouseEvent event(type, widget->mapFromGlobal(global), global, move ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &event);
    };
    auto point = [](TabPage *page) {
        auto tabs = page->shell->tabs;
        for (int i = 0; i < tabs->count(); ++i)
            if (tabs->page(i) == page)
                return tabs->mapToGlobal(tabs->tabRect(i).center());
        return QPoint();
    };
    auto press = [&](TabPage *page) { mouse(page->shell->tabs, QEvent::MouseButtonPress, point(page)); };
    auto move = [&](TabPage *page, QPoint p) { mouse(page->shell->tabs, QEvent::MouseMove, p); };
    auto release = [&](TabPage *page, QPoint p) { mouse(page->shell->tabs, QEvent::MouseButtonRelease, p); };
    auto tear = [&](TabPage *page) {
        press(page);
        auto p = point(page) + QPoint(0, 120);
        move(page, p);
        return p;
    };
    auto before = [](Shell *w) {
        return w->tabs->mapToGlobal(w->tabs->tabRect(0).topLeft() + QPoint(2, 12));
    };
    // Exercise native z-order hit testing even when a test runner owns foreground focus.
    auto expose = [](Shell *w) {
        SetWindowPos(reinterpret_cast<HWND>(w->winId()), HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    };
    auto group = initial.session;
    int result = 0;
    try {
        const auto screen = initial.screen()->availableGeometry();
        initial.setGeometry(QRect(screen.topLeft() + QPoint(20, 30), QSize(820, 440)));
        auto tabs = initial.tabs;
        check(tabs->isVisible() && tabs->count() == 1 && tabs->tabText(0) == "新页面" &&
                  initial.home && initial.home == initial.stack->currentWidget(), "start with selected home tab");
        const auto windowId = initial.winId();
        int pageChanges = 0;
        auto track = QObject::connect(initial.stack, &QStackedWidget::currentChanged, [&] { ++pageChanges; });
        auto a = initial.openRoom("A", file);
        QObject::disconnect(track);
        check(windowId == initial.winId() && pageChanges == 1, "switch directly without recreating the window");
        check(tabs->count() == 1 && initial.active() == a && !initial.home, "open a room in the current home tab");
        initial.discovery();
        auto home = initial.home;
        check(tabs->count() == 2 && tabs->currentIndex() == 1 && home && a->background,
              "new page backgrounds the previous room");
        auto query = home->findChild<QLineEdit *>("roomQuery");
        check(query, "new page search");
        query->setText("测试");
        expose(&initial);
        QCoreApplication::processEvents();
        const auto away = tear(home);
        release(home, away);
        auto peerHome = home->shell;
        check(peerHome != &initial && peerHome->home == home && initial.active() == a &&
                  query->text() == "测试", "tear off a home tab with its search state");
        auto peerClose = qobject_cast<QPushButton *>(peerHome->tabs->tabButton(0, QTabBar::RightSide));
        check(peerClose && peerClose->isVisible(), "close button on a single detached home tab");
        peerClose->click();
        check(group->windows.size() == 1 && tabs->count() == 1, "close a secondary home-only window");
        auto b = initial.openRoom("B", file, true);
        auto c = initial.openRoom("C", file, true);
        auto player = b->player;
        auto ring = b->ring;
        check(waitFor([&] { return c->player->submittedVideoFrames() > 0; }), "open replay");
        expose(&initial);
        auto bButton = tabs->tabButton(1, QTabBar::LeftSide);
        auto cButton = tabs->tabButton(2, QTabBar::LeftSide);
        const int bStart = bButton->x(), cStart = cButton->x();
        const int bWidth = tabs->tabRect(1).width(), cWidth = tabs->tabRect(2).width();
        const int bInset = bStart - tabs->tabRect(1).left(), cInset = cStart - tabs->tabRect(2).left();
        const QPoint grip = point(b) - QPoint(bWidth / 6, 0);
        const int smallMove = QApplication::startDragDistance() + 1;
        mouse(tabs, QEvent::MouseButtonPress, grip);
        move(b, grip + QPoint(smallMove, 0));
        check(tabs->currentIndex() == 1 && bButton->x() == bStart + smallMove,
              "tab follows its grab point before reordering");
        const QPoint drop = grip + QPoint(cWidth / 2 + 4, 0);
        move(b, drop);
        check(tabs->currentIndex() == 2 && initial.active() == b && group->windows.size() == 1,
              "crossing the neighbor midpoint reorders in place");
        check(waitFor([&] { return cButton->x() < cStart && cButton->x() > cStart - bWidth; }),
              "displaced neighbor slides through an intermediate position");
        release(b, drop);
        check(bButton->x() != tabs->tabRect(2).left() + bInset,
              "released tab starts settling from its dragged position");
        check(waitFor([&] {
            return bButton->x() == tabs->tabRect(2).left() + bInset && cButton->x() == tabs->tabRect(1).left() + cInset;
        }), "both tabs settle into their new slots");
        press(b);
        move(b, point(a));
        check(tabs->currentIndex() == 0, "fast reverse drag across two tabs");
        QKeyEvent cancelReorder(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(tabs, &cancelReorder);
        check(tabs->currentIndex() == 2 && initial.active() == b, "escape restores in-window order");
        tear(b);
        check(group->windows.size() == 2 && b->shell != &initial && b->shell->active() == b, "tear off tab");
        auto p = before(&initial);
        move(b, p);
        check(b->shell == &initial && initial.tabs->currentIndex() == 0, "reinsert during same gesture");
        p = point(a);
        move(b, p);
        check(initial.tabs->currentIndex() == 1 && initial.active() == b, "continue reordering after reinsertion");
        release(b, p);
        check(group->windows.size() == 1, "discard empty drag window");
        p = tear(b);
        release(b, p);
        auto peer = b->shell;
        check(peer != &initial && peer->findChild<QCheckBox *>("anonymousEntry"), "complete peer chrome");
        peer->move(screen.topLeft() + QPoint(40, screen.height() / 2));
        expose(peer);
        QCoreApplication::processEvents();
        auto toggle = peer->findChild<QCheckBox *>("anonymousEntry");
        toggle->click();
        check(initial.findChild<QCheckBox *>("anonymousEntry")->isChecked() == toggle->isChecked(),
              "shared entry setting");
        press(a);
        p = before(peer);
        move(a, p);
        release(a, p);
        check(a->shell == peer && peer->tabs->currentIndex() == 0 && initial.active() == c, "insert before peer tab");
        p = tear(b);
        release(b, p);
        auto third = b->shell;
        check(group->windows.size() == 3 && third != peer && third != &initial, "tear from a peer");
        third->move(screen.topLeft() + QPoint(70, screen.height() / 3));
        expose(third);
        QCoreApplication::processEvents();
        press(a);
        p = before(third);
        move(a, p);
        check(a->shell == third && !peer->isVisible(), "peer to peer");
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(third->tabs, &escape);
        check(a->shell == peer && peer->isVisible() && group->windows.size() == 3, "escape restores source");
        expose(third);
        press(c);
        p = before(third);
        move(c, p);
        release(c, p);
        check(!initial.isVisible() && group->windows.size() == 2 && c->shell == third, "merge last original tab");
        peer->close();
        check(group->windows.size() == 1 && third->isVisible() && group->rooms.size() == 2,
              "close only one peer");
        check(b->player == player && b->ring == ring && third->openRoom("B", file) == b, "preserve moved player");
        third->snapshot();
        third->store.disk.drain();
        QFile saved(third->store.root + "/session.state.json");
        check(saved.open(QIODevice::ReadOnly), "read snapshot");
        const auto state = QJsonDocument::fromJson(saved.readAll()).object();
        const auto window = state["windows"].toArray().first().toObject();
        check(window["selected"] == b->sessionKey && state["tabs"].toArray().at(0).toObject()["key"] == c->sessionKey,
              "save surviving window order and selection");
        saved.close();
        third->discovery();
        third->snapshot();
        third->store.disk.drain();
        check(saved.open(QIODevice::ReadOnly), "read snapshot on home tab");
        const auto atHome = QJsonDocument::fromJson(saved.readAll()).object();
        check(atHome["tabs"].toArray().size() == 2 &&
                  atHome["windows"].toArray().first().toObject()["selected"].toString().isEmpty(),
              "save only rooms when home is selected");
        third->restore(atHome);
        third->restore(atHome);
        check(third->home && third->tabs->count() == 3 && !third->active(), "restore the selected home once");
        auto close = qobject_cast<QPushButton *>(third->tabs->tabButton(third->tabs->currentIndex(), QTabBar::RightSide));
        check(close, "selected home close button");
        close->click();
        check(third->active() && third->tabs->count() == 2, "close home and return to playback");
        third->closeRoom(c);
        third->closeRoom(b);
        check(third->home && third->tabs->count() == 1 && third->tabs->tabText(0) == "新页面" &&
                  !third->active() && third->rooms.isEmpty(), "close final room back to a fresh home tab");
        auto lastHome = third->home;
        auto lastClose = qobject_cast<QPushButton *>(third->tabs->tabButton(0, QTabBar::RightSide));
        check(lastClose && lastClose->isVisible(), "close button on the last home tab");
        lastClose->click();
        check(third->isVisible() && third->tabs->count() == 1 && third->home && third->home != lastHome &&
                  third->stack->currentWidget() == third->home, "keep a fresh page in the last window");
    } catch (const std::exception &e) {
        qWarning() << "Tab window check failed:" << e.what();
        result = 5;
    }
    auto remaining = group->windows;
    for (auto w : remaining)
        w->close();
    return result;
}
