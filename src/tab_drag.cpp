#include "ui.h"
#include <QtGui/private/qhighdpiscaling_p.h>
#include <windows.h>
#include <dwmapi.h>

bool Shell::acceptsTab(QPoint global) const {
    const QPoint p = chrome->mapFromGlobal(global);
    return chrome->rect().contains(p) && p.x() < libBtn->x();
}

int Shell::insertionIndex(QPoint global) const {
    const int x = tabs->mapFromGlobal(global).x();
    for (int i = 0; i < tabs->count(); ++i)
        if (x < tabs->tabRect(i).center().x())
            return i;
    return tabs->count();
}

// A drag survives reparenting the page and changing which top-level HWND owns
// mouse capture. Keep the initial window until release so Escape can undo the move.
class TabDrag final : public QObject {
  public:
    TabDrag(TabPage *p, QPoint offset)
        : QObject(p), page(p), origin(p->shell), originalIndex(origin->tabIndex(p)),
          originalGeometry(origin->saveGeometry()), offset(offset) {
        qApp->installEventFilter(this);
        origin->tabs->grabMouse();
    }
    void track(QPoint cursor) {
        if (updating || cursor == lastCursor)
            return;
        lastCursor = cursor;
        QScopedValueRollback guard(updating, true);
        auto host = page->shell;
        if (!movingWindow && host->tabs->count() > 1 && host->acceptsTab(cursor)) {
            moveInStrip(cursor);
            return;
        }

        // When a lone tab is moving, its own window covers the candidate strip.
        if (auto target = targetAt(cursor, movingWindow || host->tabs->count() == 1 ? host : nullptr);
            target && target != host) {
            if (!movingWindow)
                setStripPressed(false);
            target->takeTab(page, target->insertionIndex(cursor));
            target->raise();
            target->activateWindow();
            target->tabs->grabMouse();
            discardEmpty(host);
            movingWindow = false;
            setStripPressed(true);
            moveInStrip(cursor);
            return;
        }

        if (!movingWindow) {
            const QPoint local = host->chrome->mapFromGlobal(cursor);
            if (host->tabs->count() > 1 && host->chrome->rect().adjusted(-8, -12, 8, 12).contains(local)) {
                moveInStrip(cursor);
                return;
            }
            setStripPressed(false);
            if (host->tabs->count() > 1) {
                auto peer = host->newWindow();
                peer->takeTab(page, 0);
                peer->move(cursor - QPoint(80, 18));
                peer->show();
                peer->tabs->grabMouse();
                host = peer;
            } else if (host->isMaximized() || host->isFullScreen()) {
                host->showNormal();
            }
            movingWindow = true;
        }
        const QRect tab = host->tabs->tabRect(host->tabIndex(page));
        if (tab.isEmpty())
            return;
        host->move(host->pos() + cursor - host->tabs->mapToGlobal(anchor(tab)));
    }

  private:
    TabPage *page;
    QPointer<Shell> origin;
    int originalIndex;
    QByteArray originalGeometry;
    QPoint offset;
    std::optional<QPoint> lastCursor;
    bool movingWindow = false, updating = false;
    Shell *targetAt(QPoint cursor, Shell *skip) const {
        const QPoint native = QHighDpi::toNativePixels(cursor, QGuiApplication::screenAt(cursor));
        for (HWND hwnd = GetTopWindow(nullptr); hwnd; hwnd = GetWindow(hwnd, GW_HWNDNEXT)) {
            if ((skip && hwnd == reinterpret_cast<HWND>(skip->winId())) || !IsWindowVisible(hwnd) || IsIconic(hwnd))
                continue;
            RECT bounds;
            if (!GetWindowRect(hwnd, &bounds) || !PtInRect(&bounds, {native.x(), native.y()}))
                continue;
            DWORD cloaked = 0;
            DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            if (cloaked || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT))
                continue;
            auto w = qobject_cast<Shell *>(QWidget::find(reinterpret_cast<WId>(hwnd)));
            if (w && w->session == page->shell->session && w->acceptsTab(cursor))
                return w;
            break;
        }
        return nullptr;
    }
    QPoint anchor(const QRect &tab) const {
        return tab.topLeft() + QPoint(std::clamp(offset.x(), 0, tab.width() - 1),
                                      std::clamp(offset.y(), 0, tab.height() - 1));
    }
    // Pair the base tab bar's press and release even when capture changes windows.
    void setStripPressed(bool pressed) {
        auto host = page->shell;
        auto tabs = host->tabs;
        const QRect slot = tabs->tabRect(host->tabIndex(page));
        if (slot.isEmpty())
            return;
        const QPoint pos = anchor(slot);
        QMouseEvent event(pressed ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease, pos, tabs->mapToGlobal(pos),
                          Qt::LeftButton, pressed ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        if (pressed) {
            QSignalBlocker quiet(tabs); // takeTab already selected the page.
            tabs->QTabBar::mousePressEvent(&event);
        } else
            tabs->QTabBar::mouseReleaseEvent(&event);
    }
    void moveInStrip(QPoint cursor) {
        auto host = page->shell;
        auto tabs = host->tabs;
        int index = host->tabIndex(page);
        const QRect slot = tabs->tabRect(index);
        if (slot.isEmpty())
            return;
        const QPoint grip = anchor(slot);
        const QRect span = tabs->tabRect(0).united(tabs->tabRect(tabs->count() - 1));
        const int left = std::clamp(tabs->mapFromGlobal(cursor).x() - (grip.x() - slot.left()),
                                    span.left(), span.right() - slot.width() + 1);
        const int distance = left - slot.left();
        auto moveTo = [&](int x) {
            const QPoint pos(x, grip.y());
            QMouseEvent event(QEvent::MouseMove, pos, tabs->mapToGlobal(pos), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            tabs->QTabBar::mouseMoveEvent(&event);
        };
        // Qt hit-tests the leading edge. Visit the midpoints of fully crossed
        // neighbors so a coalesced mouse move cannot skip a slot.
        const int direction = distance < 0 ? -1 : 1;
        const int step = tabs->isRightToLeft() ? -direction : direction;
        int traveled = 0;
        for (int next = index + step; next >= 0 && next < tabs->count(); next += step) {
            const int width = tabs->tabRect(next).width();
            if (std::abs(distance) <= traveled + width)
                break;
            moveTo(grip.x() + direction * (traveled + width / 2 + 1));
            traveled += width;
        }
        moveTo(grip.x() + distance);
    }
    void discardEmpty(Shell *w) {
        if (w->tabs->count())
            return;
        if (w == origin)
            w->hide();
        else
            w->close();
    }
    void finish(bool cancel) {
        qApp->removeEventFilter(this);
        if (!movingWindow)
            setStripPressed(false);
        if (auto grab = QWidget::mouseGrabber())
            grab->releaseMouse();
        auto host = page->shell;
        if (cancel && origin && host->session->windows.contains(origin)) {
            origin->takeTab(page, originalIndex);
            origin->restoreGeometry(originalGeometry);
            origin->show();
            origin->raise();
            origin->activateWindow();
            if (host != origin)
                discardEmpty(host);
        } else if (origin && !origin->tabs->count() && origin != host) {
            origin->close();
        }
        deleteLater();
    }
    bool eventFilter(QObject *, QEvent *e) override {
        if (updating)
            return false;
        if (e->type() == QEvent::MouseMove || e->type() == QEvent::MouseButtonRelease) {
            auto mouse = static_cast<QMouseEvent *>(e);
            if (mouse->type() == QEvent::MouseButtonRelease && mouse->button() == Qt::LeftButton) {
                track(mouse->globalPosition().toPoint());
                finish(false);
            } else if (mouse->buttons().testFlag(Qt::LeftButton)) {
                track(mouse->globalPosition().toPoint());
            } else {
                finish(false);
            }
            return true;
        }
        if (e->type() == QEvent::ShortcutOverride && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
            e->accept();
            return true;
        }
        if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape) {
            finish(true);
            return true;
        }
        if (e->type() == QEvent::ApplicationDeactivate)
            finish(false);
        return false;
    }
};

void Shell::beginTabDrag(TabPage *p, QPoint cursor, QPoint offset) {
    if (tabIndex(p) >= 0)
        (new TabDrag(p, offset))->track(cursor);
}
