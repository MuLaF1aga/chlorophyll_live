#include "ui.h"
#include "brand.h"
#include "room_menu.h"
#include "theme.h"
#include <windows.h>
#include <windowsx.h>
QPushButton *button(QString text, QString tip, bool accent) {
    auto b = new QPushButton(text);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::TabFocus);
    b->setToolTip(tip);
    if (accent)
        b->setObjectName("accent");
    return b;
}
// Keep the full label available to accessibility, even in a four-way snapped window.
QPushButton *compactButton(std::optional<Icon> mark, QString text, QString tip, ink::Color color) {
    class Compact final : public QPushButton {
      public:
        using QPushButton::QPushButton;
        QSize minimumSizeHint() const override { return {34, sizeHint().height()}; }
        void paintEvent(QPaintEvent *) override {
            QStylePainter p(this);
            QStyleOptionButton opt;
            initStyleOption(&opt);
            const int span = width() - (sizeHint().width() - fontMetrics().horizontalAdvance(text()));
            if (width() < sizeHint().width()) {
                if (opt.icon.isNull())
                    opt.text = fontMetrics().elidedText(text(), Qt::ElideRight, span);
                else
                    opt.text = span < 44 ? QString() : fontMetrics().elidedText(text(), Qt::ElideMiddle, span);
            }
            p.drawControl(QStyle::CE_PushButton, opt);
        }
    };
    auto b = new Compact(text);
    if (mark)
        b->setIcon(icon(*mark, color));
    b->setToolTip(tip);
    b->setCursor(Qt::PointingHandCursor);
    b->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    b->setFocusPolicy(Qt::TabFocus);
    return b;
}
QLabel *label(QString text, QString style) {
    auto l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setObjectName(style);
    return l;
}
void clearLayout(QLayout *l) {
    while (auto item = l->takeAt(0)) {
        if (auto w = item->widget())
            w->deleteLater();
        if (auto child = item->layout())
            clearLayout(child);
        delete item;
    }
}
QSize Tabs::minimumTabSizeHint(int index) const {
    // Let a single long title elide before scroll arrows crowd out its close button.
    auto size = QTabBar::minimumTabSizeHint(index);
    if (count() == 1)
        size.setWidth(std::min(size.width(), 110));
    return size;
}
void Tabs::mousePressEvent(QMouseEvent *e) {
    pressed = e->position().toPoint();
    const int index = tabAt(pressed);
    pressedPage = e->button() == Qt::LeftButton ? page(index) : nullptr;
    tabOffset = pressed - tabRect(index).topLeft();
    QTabBar::mousePressEvent(e);
}
void Tabs::mouseMoveEvent(QMouseEvent *e) {
    if (pressedPage && e->buttons().testFlag(Qt::LeftButton) &&
        (e->position().toPoint() - pressed).manhattanLength() >= QApplication::startDragDistance()) {
        auto page = pressedPage.data();
        pressedPage.clear();
        emit dragTab(page, e->globalPosition().toPoint(), tabOffset);
        return;
    }
    QTabBar::mouseMoveEvent(e);
}
Shell::Shell(Store &s, Api &a) : Shell(s, a, std::make_shared<WindowSession>()) {
    createHome();
}
Shell::Shell(Store &s, Api &a, std::shared_ptr<WindowSession> coordinator)
    : session(std::move(coordinator)), store(s), api(a), rooms(session->rooms) {
    session->windows.append(this);
    setWindowTitle(productName);
    auto host = new QWidget;
    setCentralWidget(host);
    auto col = new QVBoxLayout(host);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    chrome = new QWidget;
    chrome->setObjectName("chrome");
    chrome->setFixedHeight(46);
    auto top = new QHBoxLayout(chrome);
    top->setContentsMargins(10, 3, 6, 3);
    top->setSpacing(3);
    col->addWidget(chrome);
    auto roomMenu = iconButton(Icon::Down, "主播列表");
    roomMenu->setObjectName("roomMenuButton");
    top->addWidget(roomMenu);
    connect(roomMenu, &QPushButton::clicked, this, [this, roomMenu] { showRoomMenu(this, roomMenu); });
    tabs = new Tabs;
    tabs->setObjectName("roomTabs");
    tabs->setIconSize({14, 14});
    tabs->setUsesScrollButtons(true);
    tabs->hide();
    tabs->setMovable(true);
    tabs->setDrawBase(false);
    tabs->setElideMode(Qt::ElideRight);
    tabs->setContextMenuPolicy(Qt::CustomContextMenu);
    top->addWidget(tabs);
    auto plus = iconButton(Icon::Add, "新页面 · Ctrl+T");
    plus->setObjectName("newRoom");
    top->addWidget(plus);
    connect(plus, &QPushButton::clicked, this, &Shell::discovery);
    top->addSpacerItem(new QSpacerItem(32, 0, QSizePolicy::MinimumExpanding, QSizePolicy::Minimum));
    libBtn = button({}, "录制与回放");
    libBtn->setObjectName("library");
    libBtn->setMinimumWidth(38);
    libBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    libBtn->setIcon(icon(Icon::Library));
    libBtn->setAccessibleName("录制与回放");
    libBtn->setIconSize({20, 20});
    top->addWidget(libBtn);
    connect(libBtn, &QPushButton::clicked, this, &Shell::library);
    auto mode = iconButton(Icon::Sun, "切换到深色模式");
    mode->setObjectName("themeToggle");
    auto updateMode = [mode] {
        // The glyph shows the current mode, the tooltip describes the action.
        if (ink::isDark())
            setButtonIcon(mode, Icon::Moon, "切换到浅色模式");
        else
            setButtonIcon(mode, Icon::Sun, "切换到深色模式", ink::yellow);
    };
    updateMode();
    connect(session.get(), &WindowSession::themeChanged, mode, updateMode);
    connect(mode, &QPushButton::clicked, this, [this] {
        const bool dark = !ink::isDark();
        store.settings["darkMode"] = dark;
        setDarkMode(dark);
        emit session->themeChanged();
        if (!store.save())
            QMessageBox::warning(this, "设置保存失败", "主题已切换，重启后可能需要重新选择。");
    });
    top->addWidget(mode);
    auto prefs = iconButton(Icon::Settings, "设置");
    prefs->setObjectName("settings");
    top->addWidget(prefs);
    connect(prefs, &QPushButton::clicked, this, [this] { showSettings(this); });
    top->addSpacing(8);
    auto anonymousEntry = toggleSwitch("匿名进房");
    anonymousEntry->setObjectName("anonymousEntry");
    anonymousEntry->setToolTip("开启后，新打开的直播间使用游客身份。已打开的标签保留各自的身份。");
    anonymousEntry->setChecked(store.settings["anonymousEntry"].toBool());
    top->addWidget(anonymousEntry);
    connect(anonymousEntry, &QCheckBox::toggled, this, [this](bool enabled) {
        store.settings["anonymousEntry"] = enabled;
        emit session->anonymousEntryChanged(enabled);
        if (!store.save())
            QMessageBox::warning(this, "设置保存失败", "本次进房设置已生效，重启后请重新确认匿名开关。");
    });
    connect(session.get(), &WindowSession::anonymousEntryChanged, anonymousEntry, [anonymousEntry](bool enabled) {
        QSignalBlocker quiet(anonymousEntry);
        anonymousEntry->setChecked(enabled);
    });
    top->addSpacing(8);
    accountBtn = button("登录");
    accountBtn->setObjectName("account");
    accountBtn->setMinimumWidth(44);
    accountBtn->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    accountBtn->setIconSize({19, 19});
    top->addWidget(accountBtn);
    connect(accountBtn, &QPushButton::clicked, this, [this] { showAuth(this); });
    top->addSpacing(8);
    auto minimize = iconButton(Icon::Minimize, "最小化", 32, 16);
    maximizeButton = iconButton(Icon::Maximize, "最大化", 32, 16);
    maximizeButton->setObjectName("maximizeWindow");
    auto closeWindow = iconButton(Icon::Close, "关闭窗口", 32, 16);
    closeWindow->setObjectName("closeWindow");
    for (auto b : {minimize, maximizeButton, closeWindow})
        top->addWidget(b);
    connect(minimize, &QPushButton::clicked, this, &Shell::showMinimized);
    connect(maximizeButton, &QPushButton::clicked, this, &Shell::toggleMax);
    connect(closeWindow, &QPushButton::clicked, this, &Shell::close);
    stack = new QStackedWidget;
    col->addWidget(stack, 1);
    connect(tabs, &QTabBar::currentChanged, this, &Shell::selectTab);
    connect(tabs, &Tabs::dragTab, this, &Shell::beginTabDrag);
    connect(tabs, &QWidget::customContextMenuRequested, this,
            [this](QPoint pos) { menu(tabs->tabAt(pos), pos); });
    auto shortcut = [this](QKeySequence key, auto f) {
        auto k = new QShortcut(key, this);
        connect(k, &QShortcut::activated, this, f);
    };
    shortcut(QKeySequence("Ctrl+T"), [this] { discovery(); });
    shortcut(QKeySequence::Find, [this] {
        if (auto r = active(); r && !QApplication::activeModalWidget())
            r->openChatSearch();
    });
    shortcut(QKeySequence(Qt::Key_F12), [this] { hotkey(); });
    for (auto pair :
         QList<QPair<QString, int>>{{"Left", -5}, {"Right", 5}, {"Shift+Left", -30}, {"Shift+Right", 30}})
        shortcut(QKeySequence(pair.first), [this, pair] {
            if (auto r = active(); r && !qobject_cast<QLineEdit *>(qApp->focusWidget()))
                r->jump(pair.second * 1000);
        });
    shortcut(QKeySequence(Qt::Key_Space), [this] {
        if (auto r = active(); r && !qobject_cast<QLineEdit *>(qApp->focusWidget()))
            r->togglePause();
    });
    shortcut(QKeySequence(Qt::Key_Escape), [this] {
        if (auto r = active(); r && r->closeChatSearch())
            return;
        if (auto r = active(); r && r->window()->isFullScreen())
            r->window()->showNormal();
    });
    if (session->windows.size() == 1) {
        auto group = session.get();
        connect(&group->saver, &QTimer::timeout, group, [group] { group->windows.first()->snapshot(); });
        connect(&group->governor, &QTimer::timeout, group, [group] { group->windows.first()->govern(); });
        group->saver.start(5000);
        group->governor.start(500);
    }
    // Match Player's surface before winId() creates the HWND. Otherwise Qt replaces
    // the visible window when the first QRhiWidget is added to the stack.
    setAttribute(Qt::WA_NativeWindow);
    windowHandle()->setSurfaceType(QSurface::Direct3DSurface);
    // Qt creates the HWND with a standard caption. Recalculate it with our tab strip in place.
    SetWindowPos(reinterpret_cast<HWND>(winId()), nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    // Replacing the caption changes the client height. Apply the initial bounds after that conversion.
    resize(QSize(1220, 750).boundedTo(screen()->availableGeometry().size() - QSize(24, 24)));
    if (session->windows.first() == this)
        applyHotkey();
    accountFace();
}
void Shell::toggleMax() {
    isMaximized() || isFullScreen() ? showNormal() : showMaximized();
}
bool Shell::isRoomFavorite(const QString &id) {
    return !store.rows("SELECT 1 FROM rooms WHERE id=? AND favorite=1", {id}).isEmpty();
}
void Shell::setRoomFavorite(const QString &id, bool favorite, const QString &title, const QString &name) {
    const bool saved = favorite
        ? store.exec("INSERT INTO rooms(id,title,uname,favorite) VALUES(?,?,?,1) ON CONFLICT(id) DO UPDATE SET "
                     "favorite=1,title=COALESCE(NULLIF(rooms.title,''),excluded.title),"
                     "uname=COALESCE(NULLIF(rooms.uname,''),excluded.uname)", {id, title, name})
        : store.exec("UPDATE rooms SET favorite=0 WHERE id=?", {id});
    if (saved)
        emit session->roomFavoriteChanged(id, favorite);
    else
        QMessageBox::warning(this, "收藏", "无法保存收藏更改，请检查数据目录后重试。");
}
void Shell::discovery() {
    show();
    raise();
    createHome();
}
Room *Shell::active() {
    return qobject_cast<Room *>(stack->currentWidget());
}
void Shell::hotkey() {
    auto r = active();
    if (!r)
        r = focused;
    if (!r || !r->player) {
        r = nullptr;
        for (auto room : rooms)
            if (room->player && (!r || room->lastViewed > r->lastViewed))
                r = room;
    }
    if (r)
        r->screenshot();
}
void Shell::applyHotkey() {
    if (session->windows.first() != this) {
        session->windows.first()->applyHotkey();
        return;
    }
    if (hotRegistered)
        UnregisterHotKey(reinterpret_cast<HWND>(winId()), 17);
    hotRegistered = false;
    if (!store.settings["hotkey"].toBool(true))
        return;
    auto key = QKeySequence(store.settings["shotKey"].toString("Ctrl+Shift+S"));
    if (key.isEmpty())
        return;
    auto c = key[0];
    auto k = int(c.key());
    UINT vk = (k >= Qt::Key_F1 && k <= Qt::Key_F24) ? VK_F1 + k - Qt::Key_F1 : k;
    UINT mods = MOD_NOREPEAT;
    if (c.keyboardModifiers() & Qt::ControlModifier)
        mods |= MOD_CONTROL;
    if (c.keyboardModifiers() & Qt::ShiftModifier)
        mods |= MOD_SHIFT;
    if (c.keyboardModifiers() & Qt::AltModifier)
        mods |= MOD_ALT;
    if (c.keyboardModifiers() & Qt::MetaModifier)
        mods |= MOD_WIN;
    hotRegistered = RegisterHotKey(reinterpret_cast<HWND>(winId()), 17, mods, vk);
    if (!hotRegistered)
        accountBtn->setToolTip("全局截图快捷键被占用，窗口内可用 F12");
}
bool Shell::nativeEvent(const QByteArray &t, void *message, qintptr *result) {
    auto m = static_cast<MSG *>(message);
    if (m->message == WM_HOTKEY && m->wParam == 17) {
        currentWindow()->hotkey();
        *result = 0;
        return true;
    }
    if (m->message == WM_NCCALCSIZE && m->wParam && (GetWindowLongPtrW(m->hwnd, GWL_STYLE) & WS_CAPTION)) {
        // Keep the native resize frame and working-area insets, replacing only the caption.
        auto &client = reinterpret_cast<NCCALCSIZE_PARAMS *>(m->lParam)->rgrc[0];
        const RECT frame = client;
        DefWindowProcW(m->hwnd, m->message, m->wParam, m->lParam);
        client.top = frame.top + (IsZoomed(m->hwnd) ? client.left - frame.left : 0);
        *result = 0;
        return true;
    }
    auto clientPoint = [m] {
        POINT point{GET_X_LPARAM(m->lParam), GET_Y_LPARAM(m->lParam)};
        ScreenToClient(m->hwnd, &point);
        return point;
    };
    if ((m->message == WM_NCLBUTTONDOWN || m->message == WM_NCLBUTTONDBLCLK) && m->wParam == HTMAXBUTTON) {
        // Windows owns the snap flyout. Let the Qt button track an ordinary press, drag-out and release.
        const auto point = clientPoint();
        SendMessageW(m->hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(point.x, point.y));
        *result = 0;
        return true;
    }
    if (m->message == WM_NCHITTEST && chrome && !isFullScreen()) {
        const auto point = clientPoint();
        const qreal scale = devicePixelRatioF();
        const QPoint pos(qFloor(point.x / scale), qFloor(point.y / scale));
        if (rect().contains(pos)) {
            *result = HTCLIENT;
            if (!IsZoomed(m->hwnd) && pos.y() < 5)
                *result = pos.x() < 5 ? HTTOPLEFT : pos.x() >= width() - 5 ? HTTOPRIGHT : HTTOP;
            else if (auto hit = childAt(pos); hit && hit == maximizeButton)
                *result = HTMAXBUTTON;
            else if (hit == chrome)
                *result = HTCAPTION;
            return true;
        }
    }
    return QMainWindow::nativeEvent(t, message, result);
}
void Shell::selectTab(int index) {
    auto page = tabs->page(index);
    auto room = qobject_cast<Room *>(page);
    home = room ? nullptr : page;
    if (page)
        stack->setCurrentWidget(page);
    if (room) {
        focused = room;
        room->lastViewed = ++session->visitOrder;
    } else if (home) {
        home->setFocus();
    }
    syncVisibility();
}
void Shell::addTab(TabPage *page, int index) {
    QSignalBlocker quiet(tabs);
    auto room = qobject_cast<Room *>(page);
    // A drag supplies an insertion point. Navigation reuses the selected home tab.
    auto previous = index < 0 && room ? home : nullptr;
    stack->addWidget(page);
    if (previous) {
        index = tabs->currentIndex();
    } else {
        index = tabs->insertTab(index, room ? room->title : QStringLiteral("新页面"));
        auto close = iconButton(Icon::Close, "关闭标签", 22, 14, ink::muted);
        tabs->setTabButton(index, QTabBar::RightSide, close);
        connect(close, &QPushButton::clicked, this, [this, close] {
            for (int i = 0; i < tabs->count(); ++i)
                if (tabs->tabButton(i, QTabBar::RightSide) == close)
                    return closeTab(tabs->page(i));
        });
    }
    tabs->setTabData(index, QVariant::fromValue(page));
    tabs->setCurrentIndex(index);
    tabs->show();
    selectTab(index);
    if (previous) {
        stack->removeWidget(previous);
        previous->deleteLater();
    }
    updateTabs();
}
void Shell::activate(Room *r) {
    if (r->silent) {
        r->setSilentRecording(false);
        r->shell = this;
        addTab(r);
        r->seek(r->ring->last());
        return;
    }
    if (r->shell != this) {
        r->shell->activate(r);
        if (r->shell->isMinimized())
            r->shell->showNormal();
        r->shell->raise();
        r->shell->activateWindow();
        return;
    }
    QSignalBlocker change(tabs);
    tabs->setCurrentIndex(tabIndex(r));
    selectTab(tabs->currentIndex());
}
void Shell::syncVisibility() {
    for (int i = 0; i < tabs->count(); ++i)
        if (auto r = tabs->tabData(i).value<Room *>())
            r->visibility(r == stack->currentWidget());
}
void Shell::govern() {
    int active = 0, hidden = 0, visible = 0;
    Room *oldest = nullptr;
    for (auto r : rooms) {
        if (!r->file.isEmpty() || r->frozen || !r->online || !r->qn)
            continue;
        ++active;
        if (r->background || r->silent) {
            ++hidden;
            if (r->muted && !r->rec && !r->silent && (!oldest || r->lastViewed < oldest->lastViewed))
                oldest = r;
        } else {
            ++visible;
        }
    }
    auto &gpuMeter = session->gpuMeter;
    if (visible > 1 && !gpuMeter)
        gpuMeter = std::make_unique<GpuMeter>();
    if (gpuMeter)
        gpuMeter->setEnabled(visible > 1);
    const bool gpuBusy = gpuMeter && gpuMeter->percent() > 85;
    for (auto r : rooms) {
        if (r->online && !r->frozen && r->file.isEmpty())
            r->govern(active > 4 || hidden > 2 ? 5000 : 10000, visible > 4, gpuBusy,
                      active > 8 && r == oldest);
    }
}
Room *Shell::openRoom(QString id, QString file, bool duplicate, bool keepAnonymous) {
    const bool anonymous = file.isEmpty() && (keepAnonymous || store.settings["anonymousEntry"].toBool());
    if (!duplicate)
        for (auto r : rooms)
            if (r->id == id && r->file == file && r->anonymous == anonymous) {
                activate(r);
                return r;
            }
    if (!file.isEmpty() && !QFileInfo::exists(file)) {
        QMessageBox::information(this, "回放", "本地文件已被移动或删除");
        return nullptr;
    }
    auto r = new Room(this, id, file, anonymous);
    rooms << r;
    connect(r, &Room::changed, r, [r] { r->shell->updateTabs(); });
    addTab(r);
    return r;
}
static void loadPortrait(Api &api, QObject *owner, const QString &path, std::function<void(QIcon)> ready) {
    QUrl url(path);
    if (!url.host().endsWith(".hdslb.com"))
        return;
    url.setScheme("https");
    api.image(owner, url, {48, 48}, [ready = std::move(ready)](QImage image) {
        if (image.isNull())
            return;
        QPixmap face(48, 48);
        face.fill(Qt::transparent);
        QPainter painter(&face);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        QPainterPath mask;
        mask.addEllipse(face.rect());
        painter.setClipPath(mask);
        painter.drawImage(face.rect(), image);
        painter.end();
        ready(QIcon(face));
    });
}
void Shell::updateTabs() {
    int count = 0;
    for (auto r : rooms)
        if (r->rec)
            ++count;
    for (auto window : session->windows) {
        window->libBtn->setIcon(icon(Icon::Library, count ? ink::coral : ink::text));
        window->libBtn->setProperty("tasks", count);
        window->resizeChrome();
        window->libBtn->setToolTip(count ? QString("%1 个录制任务").arg(count) : "录制与回放");
    }
    for (int i = 0; i < tabs->count(); ++i) {
        auto r = tabs->tabData(i).value<Room *>();
        if (!r)
            continue;
        tabs->tabButton(i, QTabBar::RightSide)->setVisible(!r->pinned);
        if (r->pinned && !r->portraitRequested && !r->portraitUrl.isEmpty()) {
            r->portraitRequested = true;
            loadPortrait(r->api, r, r->portraitUrl, [r](QIcon face) {
                r->portrait = face;
                r->shell->updateTabs();
            });
        }
        auto t = r->pinned ? (r->name.isEmpty() ? r->id : r->name).left(2)
                           : QFontMetrics(font()).elidedText(r->title, Qt::ElideRight, 190);
        const auto identity = r->anonymous ? QStringLiteral("匿名 · ") : QString();
        tabs->setTabText(i, r->pinned && !r->portrait.isNull() ? QString() : identity + t);
        tabs->setTabToolTip(i, identity + r->title + (r->frozen ? "（已冻结）" : ""));
        const auto state = r->frozen ? Icon::Snow : r->rec ? Icon::Record : !r->file.isEmpty() ? Icon::Video
                                                  : r->online ? Icon::Live : Icon::Dot;
        tabs->setTabIcon(i, icon(state, r->rec ? ink::coral : r->online ? ink::accent : ink::muted));
        if (!tabs->tabButton(i, QTabBar::LeftSide)) {
            auto mute = iconButton(Icon::Sound, "静音", 22, 16);
            tabs->setTabButton(i, QTabBar::LeftSide, mute);
            connect(mute, &QPushButton::clicked, r, [r] { r->setMuted(!r->muted); });
        }
        auto indicator = static_cast<QPushButton *>(tabs->tabButton(i, QTabBar::LeftSide));
        const bool picture = r->pinned && !r->portrait.isNull();
        indicator->setIconSize(picture ? QSize(20, 20) : QSize(16, 16));
        setButtonIcon(indicator, r->muted ? Icon::Muted : Icon::Sound, r->muted ? "取消静音" : "静音",
                      r->muted ? ink::yellow : ink::text);
        if (picture && !r->muted)
            indicator->setIcon(r->portrait);
    }
}
void Shell::menu(int i, QPoint pos) {
    auto page = tabs->page(i);
    if (!page)
        return;
    auto r = qobject_cast<Room *>(page);
    QMenu m;
    if (r) {
        m.addAction(icon(r->muted ? Icon::Sound : Icon::Muted), r->muted ? "取消静音" : "静音",
                    r, [r] { r->setMuted(!r->muted); });
        m.addAction(icon(Icon::Copy), "复制标签", r, [this, r] { openRoom(r->id, r->file, true, r->anonymous); });
        m.addAction(icon(Icon::Pin), r->pinned ? "取消固定" : "固定", r, [this, r] {
            r->pinned = !r->pinned;
            updateTabs();
        });
    }
    m.addAction(icon(Icon::Close), "关闭其它标签", page, [this, page] {
        for (int i = tabs->count() - 1; i >= 0; --i) {
            auto other = tabs->page(i);
            auto room = qobject_cast<Room *>(other);
            if (other != page && (!room || !room->pinned))
                closeTab(other);
        }
    });
    m.exec(tabs->mapToGlobal(pos));
}
Shell::~Shell() {
    session->windows.removeOne(this);
}
Shell *Shell::newWindow() {
    auto w = new Shell(store, api, session);
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->resize(normalGeometry().isValid() ? normalGeometry().size() : size());
    return w;
}
Shell *Shell::currentWindow() const {
    if (session->windows.contains(session->lastWindow))
        return session->lastWindow;
    return session->windows.value(0);
}
void Shell::resizeChrome() {
    const bool compact = width() < 930;
    const auto name = accountBtn->accessibleName();
    accountBtn->setText(width() < 760 ? QString() : accountBtn->fontMetrics().elidedText(name, Qt::ElideRight, 86));
    const auto count = libBtn->property("tasks").toInt();
    libBtn->setText(count ? QString::number(count) : compact ? QString() : QStringLiteral("录制库"));
}
void Shell::resizeEvent(QResizeEvent *e) {
    QMainWindow::resizeEvent(e);
    if (accountBtn)
        resizeChrome();
}
bool Shell::event(QEvent *e) {
    // Unhandled clicks bubble up here. The draggable title bar sends non-client presses.
    if ((e->type() == QEvent::MouseButtonPress || e->type() == QEvent::NonClientAreaMouseButtonPress) &&
        static_cast<QMouseEvent *>(e)->button() == Qt::LeftButton) {
        if (auto *widget = focusWidget())
            widget->clearFocus();
    }
    if (e->type() == QEvent::WindowStateChange && maximizeButton) {
        const bool restore = isMaximized() || isFullScreen();
        setButtonIcon(maximizeButton, restore ? Icon::Restore : Icon::Maximize, restore ? "还原" : "最大化");
    }
    if (e->type() == QEvent::WindowActivate && session && session->windows.contains(this))
        session->lastWindow = this;
    return QMainWindow::event(e);
}
int Shell::tabIndex(TabPage *page) const {
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->page(i) == page)
            return i;
    return -1;
}
void Shell::closeTab(TabPage *page, std::optional<bool> continueInBackground) {
    if (auto room = qobject_cast<Room *>(page)) {
        closeRoom(room, continueInBackground);
    } else {
        removeTab(page);
        page->deleteLater();
        handleEmptyWindow();
    }
}
void Shell::removeTab(TabPage *page) {
    tabs->removeTab(tabIndex(page));
    stack->removeWidget(page);
    if (focused == page)
        focused = active();
    syncVisibility();
    updateTabs();
}
void Shell::takeTab(TabPage *page, int index) {
    auto source = page->shell;
    if (source != this) {
        source->removeTab(page);
        page->shell = this;
        addTab(page, index < 0 ? tabs->count() : index);
        return;
    }
    if (index >= 0)
        tabs->moveTab(tabIndex(page), std::min(index, tabs->count() - 1));
    tabs->setCurrentIndex(tabIndex(page));
}
void Shell::detach(Room *r, QPoint pos) {
    if (tabIndex(r) < 0)
        return;
    auto w = newWindow();
    w->takeTab(r, -1);
    if (!tabs->count())
        createHome();
    if (!pos.isNull())
        w->move(pos - QPoint(80, 18));
    w->show();
}
void Shell::merge(Room *r, int index) {
    auto source = r->shell;
    takeTab(r, index);
    if (source != this && !source->tabs->count())
        source->close();
}
std::optional<bool> Shell::recordingCloseChoice(const QString &prompt) {
    const int saved = store.settings["closeRecord"].toInt(-1);
    if (saved >= 0)
        return saved == 1;
    QMessageBox box(QMessageBox::Question, "正在录制", prompt, QMessageBox::NoButton, this);
    auto bg = box.addButton("转后台继续录制", QMessageBox::AcceptRole);
    auto stop = box.addButton("停止录制并关闭", QMessageBox::DestructiveRole);
    box.addButton(QMessageBox::Cancel);
    auto remember = new QCheckBox("记住本次选择");
    box.setCheckBox(remember);
    box.exec();
    if (box.clickedButton() != bg && box.clickedButton() != stop)
        return {};
    bool keep = box.clickedButton() == bg;
    if (remember->isChecked())
        store.set("closeRecord", int(keep));
    return keep;
}
void Shell::closeRoom(Room *r, std::optional<bool> continueInBackground) {
    if (!rooms.contains(r))
        return;
    if (r->shell != this) {
        r->shell->closeRoom(r, continueInBackground);
        return;
    }
    bool keep = false;
    if (r->rec && !r->silent) {
        if (!continueInBackground.has_value())
            continueInBackground = recordingCloseChoice("关闭这个标签后如何处理录制？");
        if (!continueInBackground.has_value())
            return;
        keep = *continueInBackground;
        if (!keep)
            r->stopRecord();
    }
    if (r->silent && r->rec) {
        r->stopRecord();
        return;
    }
    r->stopAutoDanmaku();
    removeTab(r);
    r->hide();
    if (keep) {
        r->setParent(this);
        r->setSilentRecording(true);
    } else {
        rooms.removeOne(r);
        r->deleteLater();
    }
    handleEmptyWindow();
    updateTabs();
}
void Shell::handleEmptyWindow() {
    if (closingWindow || tabs->count())
        return;
    if (session->windows.size() > 1)
        close();
    else
        createHome();
}
void Shell::accountFace() {
    accountBtn->setIcon(icon(Icon::Account, ink::accent));
    const auto name = api.cookie.isEmpty() ? QStringLiteral("登录")
                                           : api.uname.isEmpty() ? QStringLiteral("账号") : api.uname;
    accountBtn->setToolTip(name);
    accountBtn->setAccessibleName(name);
    resizeChrome();
    auto uid = api.uid;
    if (uid.isEmpty())
        return;
    loadPortrait(api, this, store.accounts[uid].toObject()["face"].toString(), [this, uid](QIcon face) {
        if (api.uid == uid) {
            accountBtn->setIcon(face);
            accountBtn->setIconSize({22, 22});
        }
    });
}
void Shell::accountsChanged() {
    api.clearRoomEmotes();
    for (auto w : session->windows)
        w->accountFace();
    emit session->accountsChanged();
    for (auto r : rooms)
        r->sessionChanged();
}
void Shell::library() {
    if (libraryDialog) {
        libraryDialog->raise();
        return;
    }
    auto d = new QDialog(this);
    libraryDialog = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("录制与回放");
    d->resize(760, 490);
    auto l = new QVBoxLayout(d);
    l->setContentsMargins(20, 16, 20, 20);
    l->setSpacing(12);
    l->addWidget(dialogHeading(Icon::Library, "录制与回放"));
    auto table = new QTreeWidget;
    table->setHeaderLabels({"房间 / 文件", "状态", "大小"});
    table->setRootIsDecorated(false);
    table->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    l->addWidget(table);
    table->header()->setStretchLastSection(false);
    table->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    table->header()->setSectionResizeMode(2, QHeaderView::Fixed);
    table->setColumnWidth(1, 148);
    table->setColumnWidth(2, 104);
    table->setTextElideMode(Qt::ElideMiddle);
    auto placeholder = new QVBoxLayout(table->viewport());
    placeholder->addStretch();
    auto mark = new QLabel;
    mark->setPixmap(icon(Icon::Library, 0x9aa0c8).pixmap({60, 60}, d->devicePixelRatioF()));
    auto heading = label("暂无录制", "emptyTitle");
    auto hint = label("在直播间开始录制，或打开本地视频回放。", "muted");
    const QList<QLabel *> empty{mark, heading, hint};
    for (auto item : empty)
        placeholder->addWidget(item, 0, Qt::AlignCenter);
    placeholder->addStretch();
    auto load = [this, table, empty] {
        const int scroll = table->verticalScrollBar()->value();
        auto sel = table->currentItem() ? table->currentItem()->data(0, Qt::UserRole) : QVariant();
        table->clear();
        for (auto r : rooms)
            if (r->rec) {
                auto item = new QTreeWidgetItem(table, {r->title, r->recordingState(),
                                                        QString::number(r->rec->bytes.load() >> 20) + " MB"});
                item->setIcon(0, icon(Icon::Record, ink::coral));
                item->setData(0, Qt::UserRole, QVariant::fromValue(r));
            }
        for (auto v : store.rows("SELECT * FROM recordings WHERE state!='recording' ORDER BY started DESC")) {
            auto row = v.toMap();
            QFileInfo f(row["path"].toString());
            auto item = new QTreeWidgetItem(table, {f.fileName(),
                                                    !f.exists()                   ? "文件缺失"
                                                    : row["state"] == "recovered" ? "已恢复"
                                                    : row["state"] == "failed"    ? "修复失败"
                                                    : row["state"] == "needs_repair" ? "等待修复"
                                                                                  : "可回放",
                                                    QString::number(f.size() >> 20) + " MB"});
            item->setIcon(0, icon(Icon::Video, f.exists() ? ink::accent : ink::muted));
            item->setData(0, Qt::UserRole, f.absoluteFilePath());
            item->setToolTip(0, f.absoluteFilePath());
        }
        for (int i = 0; i < table->topLevelItemCount(); ++i)
            if (table->topLevelItem(i)->data(0, Qt::UserRole) == sel)
                table->setCurrentItem(table->topLevelItem(i));
        table->verticalScrollBar()->setValue(scroll);
        for (auto item : empty)
            item->setVisible(table->topLevelItemCount() == 0);
    };
    load();
    auto timer = new QTimer(d);
    connect(timer, &QTimer::timeout, d, load);
    timer->start(2000);
    auto open = [this, d, table] {
        auto item = table->currentItem();
        if (!item)
            return;
        auto v = item->data(0, Qt::UserRole);
        if (v.canConvert<Room *>()) {
            auto r = v.value<Room *>();
            if (rooms.contains(r))
                activate(r);
        } else if (QFileInfo::exists(v.toString()))
            openRoom("回放", v.toString());
        else {
            if (QMessageBox::question(d, "文件缺失", "从录制库移除这条记录？") == QMessageBox::Yes)
                store.exec("DELETE FROM recordings WHERE path=?", {v.toString()});
            return;
        }
        d->accept();
    };
    connect(table, &QTreeWidget::itemDoubleClicked, d, [open] { open(); });
    auto row = new QHBoxLayout;
    l->addLayout(row);
    auto add = [row, d](Icon mark, QString t, auto cb, bool accent = false) {
        auto b = button(t, {}, accent);
        b->setIcon(icon(mark, accent ? ink::navy : ink::text));
        row->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, d, cb);
        return b;
    };
    auto play = add(Icon::Play, "打开选中项", open, true);
    auto stop = add(Icon::Stop, "停止选中录制", [this, table] {
        if (auto i = table->currentItem()) {
            auto r = i->data(0, Qt::UserRole).value<Room *>();
            if (rooms.contains(r))
                r->stopRecord();
        }
    });
    auto sync = [table, play, stop] {
        const auto selected = table->currentItem();
        play->setEnabled(selected);
        stop->setEnabled(selected && selected->data(0, Qt::UserRole).canConvert<Room *>());
    };
    connect(table, &QTreeWidget::currentItemChanged, d, sync);
    sync();
    row->addStretch();
    add(Icon::Video, "打开本地文件", [this, d] {
        auto p = QFileDialog::getOpenFileName(d, "打开录制", store.recDir, "视频 (*.flv *.mkv *.mp4 *.ts)");
        if (!p.isEmpty()) {
            openRoom("回放", p);
            d->accept();
        }
    });
    add(Icon::Folder, "录制目录", [this] {
        QDir().mkpath(store.recDir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(store.recDir));
    });
    d->show();
}
void Shell::snapshot() {
    QJsonArray items;
    QJsonArray windows;
    QList<Room *> ordered;
    for (auto w : session->windows) {
        if (!w->isVisible() && !w->tabs->count() && session->windows.size() > 1)
            continue;
        auto selected = w->active();
        windows.append(QJsonObject{{"key", w->windowKey},
                                   {"geometry", QString::fromLatin1(w->saveGeometry().toBase64())},
                                   {"selected", selected ? selected->sessionKey : QString()}});
        for (int i = 0; i < w->tabs->count(); ++i)
            if (auto room = w->tabs->tabData(i).value<Room *>())
                ordered << room;
    }
    for (auto r : rooms)
        if (!ordered.contains(r))
            ordered << r;
    for (auto r : ordered) {
        QJsonObject item{{"key", r->sessionKey}, {"room", r->id}, {"title", r->title},
                         {"muted", r->muted}, {"pinned", r->pinned}, {"target", r->target}, {"anonymous", r->anonymous},
                         {"recording", r->rec != nullptr || r->resumeRecording},
                         {"silent", r->silent || r->resumeSilently}, {"window", r->shell->windowKey}};
        const auto path = r->recordingPath();
        if (!path.isEmpty())
            item["record_path"] = path;
        if (!r->file.isEmpty()) {
            item["file"] = r->file;
            item["position_ms"] = qRound64(r->player->number("time-pos") * 1000);
            item["paused"] = r->player->paused();
        }
        items.append(item);
    }
    store.disk.writeFile(store.root + "/session.state.json",
                         QJsonDocument(QJsonObject{{"schema_version", 3}, {"windows", windows},
                                                   {"active_window", currentWindow()->windowKey}, {"tabs", items}})
                             .toJson());
}
void Shell::restore(const QJsonObject &d, bool recordingsOnly) {
    // Older sessions stored separate geometry on each detached room.
    QJsonArray windows = d["windows"].toArray();
    if (windows.isEmpty())
        windows.append(QJsonObject{{"key", "legacy"}, {"geometry", d["geometry"]}, {"selected", d["selected"]}});
    const QString firstKey = windows.first().toObject()["key"].toString();
    QHash<QString, Shell *> restored;
    QHash<QString, QJsonObject> placements;
    for (auto value : windows) {
        auto placement = value.toObject();
        placements.insert(placement["key"].toString(), placement);
    }
    auto windowFor = [&](QString key) -> Shell * {
        if (auto w = restored.value(key))
            return w;
        Shell *w = nullptr;
        for (auto candidate : session->windows)
            if (candidate->windowKey == key)
                w = candidate;
        if (!w)
            w = key == firstKey ? this : newWindow();
        w->windowKey = key;
        restored.insert(key, w);
        auto geometry = placements.value(key)["geometry"].toString();
        if (!geometry.isEmpty() && (!recordingsOnly || w != this))
            w->restoreGeometry(QByteArray::fromBase64(geometry.toLatin1()));
        w->show();
        return w;
    };
    if (!recordingsOnly)
        for (auto value : windows)
            windowFor(value.toObject()["key"].toString());
    QHash<QString, Room *> byKey;
    for (auto r : rooms)
        byKey.insert(r->sessionKey, r);
    int index = 0;
    for (auto v : d["tabs"].toArray()) {
        auto p = v.toObject();
        const QString key = p["key"].toString("legacy-" + QString::number(++index));
        const bool resume = p["recording"].toBool() && store.settings["resumeRecord"].toBool();
        if ((recordingsOnly || p["silent"].toBool()) && !resume)
            continue;
        auto id = roomNumber(p["room"].toString());
        auto file = p["file"].toString();
        if ((!file.isEmpty() && !QFileInfo(file).isFile()) || (file.isEmpty() && id.isEmpty()))
            continue;
        QString group = p["window"].toString(firstKey);
        if (p["detached"].toBool() && !p["silent"].toBool()) {
            group = "legacy-window-" + key;
            placements.insert(group, QJsonObject{{"geometry", p["window_geometry"]}, {"selected", key}});
        }
        auto w = windowFor(group);
        if (auto existing = byKey.value(key)) {
            if (!recordingsOnly && !existing->silent && !existing->resumeSilently)
                w->takeTab(existing, w->tabs->count());
            continue;
        }
        auto r = w->openRoom(file.isEmpty() ? id : "回放", file, true, p["anonymous"].toBool());
        byKey.insert(key, r);
        r->sessionKey = key;
        r->setMuted(p["muted"].toBool());
        r->pinned = p["pinned"].toBool();
        r->resumeRecording = resume;
        r->resumeSilently = resume && p["silent"].toBool();
        if (auto qn = p["target"].toInt(); qn > 0)
            r->target = r->api.cookie.isEmpty() ? std::min(qn, 250) : qn;
        if (!file.isEmpty()) {
            connect(r->player, &Player::loaded, r, [r, at = p["position_ms"].toInteger(), paused = p["paused"].toBool()] {
                if (at > 0)
                    r->seek(at);
                if (paused)
                    r->player->property("pause", "yes");
            }, Qt::SingleShotConnection);
        }
    }
    for (auto it = restored.begin(); it != restored.end(); ++it) {
        auto w = it.value();
        if (!recordingsOnly && placements[it.key()].contains("selected")) {
            auto r = byKey.value(placements[it.key()]["selected"].toString());
            if (r && r->shell == w && !r->silent && !r->resumeSilently)
                w->activate(r);
            else if (!w->home) {
                // A blank selection denotes the home page, not another recording.
                int index = 0;
                while (index < w->tabs->count() && w->tabs->tabData(index).value<Room *>())
                    ++index;
                if (index == w->tabs->count())
                    w->createHome();
                else
                    w->tabs->setCurrentIndex(index);
            }
        }
        if (!w->tabs->count())
            w->createHome();
        w->updateTabs();
    }
    if (!recordingsOnly) {
        auto w = restored.value(d["active_window"].toString(), this);
        w->raise();
        w->activateWindow();
    }
}
void Shell::retireWindow() {
    bool registered = hotRegistered;
    if (registered) {
        UnregisterHotKey(reinterpret_cast<HWND>(winId()), 17);
        hotRegistered = false;
    }
    session->windows.removeOne(this);
    auto next = currentWindow();
    for (auto r : rooms) {
        if (r->shell == this && r->silent) {
            r->shell = next;
            r->setParent(next);
        }
    }
    if (registered)
        next->applyHotkey();
}
void Shell::closeEvent(QCloseEvent *e) {
    if (!session->windows.contains(this)) {
        e->accept();
        return;
    }
    if (session->windows.size() > 1) {
        std::optional<bool> keep;
        if (std::any_of(rooms.begin(), rooms.end(), [this](Room *r) {
                return r->shell == this && r->rec && !r->silent;
            })) {
            keep = recordingCloseChoice("关闭这个窗口后如何处理窗口内正在进行的录制？");
            if (!keep.has_value()) {
                e->ignore();
                return;
            }
        }
        closingWindow = true;
        while (tabs->count())
            closeTab(tabs->page(tabs->count() - 1), keep);
        retireWindow();
        e->accept();
        return;
    }
    bool recording = std::any_of(rooms.begin(), rooms.end(), [](auto r) { return r->rec != nullptr; });
    if (recording && QMessageBox::question(this, "仍有录制任务", "停止全部录制并退出？",
                                           QMessageBox::Yes | QMessageBox::Cancel,
                                           QMessageBox::Cancel) != QMessageBox::Yes) {
        e->ignore();
        return;
    }
    closingWindow = true;
    session->saver.stop();
    session->governor.stop();
    for (auto r : rooms)
        r->stopAutoDanmaku();
    snapshot();
    for (auto r : rooms)
        r->stopRecord();
    for (auto r : rooms)
        if (r->rec)
            r->rec->join();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    auto copy = rooms;
    rooms.clear();
    for (auto r : copy)
        delete r;
    e->accept();
    qApp->quit();
}
