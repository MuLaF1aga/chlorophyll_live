#include "../src/ui.h"
#include "qt_wait.h"
#include <windows.h>

static int failed(const char *step) {
    qWarning() << "Window snap check failed at" << step;
    return 5;
}

int checkWindowSnap(Shell &shell) {
    auto hwnd = reinterpret_cast<HWND>(shell.winId());
    const auto nativeHit = [&](QPoint pos) {
        POINT point{qRound(pos.x() * shell.devicePixelRatioF()), qRound(pos.y() * shell.devicePixelRatioF())};
        ClientToScreen(hwnd, &point);
        return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y));
    };
    const auto style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const auto required = WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX;
    if ((style & required) != required || nativeHit({100, 1}) != HTTOP)
        return failed("native sizing frame");
    const auto chrome = shell.findChild<QWidget *>("chrome");
    if (!chrome)
        return failed("tab strip");
    auto maximize = chrome->findChild<QPushButton *>("maximizeWindow");
    if (!maximize || maximize->icon().isNull() || !maximize->isVisible())
        return failed("maximize icon");
    for (auto b : chrome->findChildren<QPushButton *>()) {
        if (b->isVisible() && nativeHit(b->mapTo(&shell, b->rect().center())) !=
                                  (b == maximize ? HTMAXBUTTON : HTCLIENT))
            return failed(qPrintable(b->text()));
    }
    const auto room = shell.openRoom("1");
    QCoreApplication::processEvents();
    hwnd = reinterpret_cast<HWND>(shell.winId());
    const auto tab = shell.tabs->tabRect(0).center();
    if (nativeHit(shell.tabs->mapTo(&shell, tab)) != HTCLIENT)
        return failed("room tab hit test");
    // A quarter of a 1920x1080 desktop at 150% scaling, with room for the taskbar.
    const QSize quarter(640, 336);
    QRect placement(QPoint(), quarter);
    placement.moveCenter(shell.screen()->availableGeometry().center());
    shell.setGeometry(placement);
    if (!waitFor([&] { return shell.size() == quarter; })) {
        qWarning() << "Room minimum size" << shell.minimumSize();
        return failed("quarter size");
    }
    const auto caption = shell.libBtn->mapTo(&shell, QPoint(-12, shell.libBtn->height() / 2));
    if (nativeHit(caption) != HTCAPTION)
        return failed("caption hit test");
    auto *entry = room->findChild<QLineEdit *>("chatEntry");
    if (!entry)
        return failed("chat entry");
    entry->setEnabled(true);
    entry->setFocus(Qt::MouseFocusReason);
    if (shell.focusWidget() != entry)
        return failed("focus chat before caption click");
    const auto normal = shell.geometry();
    SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTCAPTION, 0);
    if (!waitFor([&] { return shell.isMaximized() && shell.geometry() == shell.screen()->availableGeometry(); }))
        return failed("native maximize");
    if (shell.focusWidget() == entry)
        return failed("native caption click kept chat focus");
    SendMessageW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
    if (!waitFor([&] { return !shell.isMaximized() && shell.geometry() == normal; })) {
        qWarning() << "Expected geometry" << normal << "restored geometry" << shell.geometry();
        return failed("native restore");
    }
    shell.showFullScreen();
    if (!waitFor([&] { return shell.geometry() == shell.screen()->geometry() && nativeHit(caption) == HTCLIENT; }))
        return failed("full screen");
    shell.showNormal();
    if (!waitFor([&] { return shell.geometry() == normal && nativeHit(caption) == HTCAPTION; }))
        return failed("leaving full screen");
    shell.closeRoom(room);
    shell.close();
    return 0;
}
