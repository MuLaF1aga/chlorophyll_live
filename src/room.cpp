#include "ui.h"
#include "live_catchup.h"
#include <algorithm>
namespace {
constexpr int waitingRoomPollMs = 3000;
constexpr int liveRoomInfoMs = 60000;

class VolumeSlider final : public QSlider {
  public:
    VolumeSlider() : QSlider(Qt::Horizontal) {}

  protected:
    void mousePressEvent(QMouseEvent *e) override {
        if (e->buttons() == Qt::LeftButton) {
            QStyleOptionSlider option;
            initStyleOption(&option);
            const auto groove = style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderGroove, this);
            const auto handle = style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
            const auto pos = e->position().toPoint();
            if (pos.y() >= handle.top() && pos.y() <= handle.bottom() && !handle.contains(pos)) {
                const int offset = pos.x() - groove.left() - (handle.width() - 1) / 2;
                setSliderPosition(QStyle::sliderValueFromPosition(minimum(), maximum(), offset,
                                                                  groove.width() - handle.width(), option.upsideDown));
            }
        }
        // The handle now covers the click, so Qt can start its normal drag there.
        QSlider::mousePressEvent(e);
    }
};

// Keep the complete metadata accessible while capping the overlay at one line.
class RoomTitle final : public QLabel {
  public:
    explicit RoomTitle(const QString &text) : QLabel(text) {
        setObjectName("overlay");
        setTextFormat(Qt::PlainText);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    void paintEvent(QPaintEvent *event) override {
        QFrame::paintEvent(event);
        QPainter p(this);
        p.setPen(palette().windowText().color());
        const auto area = contentsRect();
        p.drawText(area, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(text(), Qt::ElideMiddle, area.width()));
    }
};

// The waiting scene is a sibling of the video surface. Hide it completely during playback.
class WaitingCover final : public QLabel {
  public:
    WaitingCover() {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const qreal w = width(), h = height();
        QLinearGradient wash(0, 0, w, h);
        wash.setColorAt(0, ink::washStart.get());
        wash.setColorAt(.54, ink::washMiddle.get());
        wash.setColorAt(1, ink::washEnd.get());
        p.fillRect(rect(), wash);
        const auto image = pixmap();
        if (!image.isNull()) {
            p.setOpacity(.27);
            const auto size = image.size().scaled(this->size(), Qt::KeepAspectRatioByExpanding);
            p.drawPixmap(QRectF((w - size.width()) / 2, (h - size.height()) / 2, size.width(), size.height()),
                         image, image.rect());
            p.setOpacity(1);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(133, 132, 228, 21));
        p.drawPolygon(QPolygonF{{0, h}, {0, h * .64}, {w * .39, h}});
        p.drawPolygon(QPolygonF{{w * .61, 0}, {w * .74, 0}, {w, h * .57}, {w, h * .79}});
        p.setBrush(QColor(93, 232, 214, 24));
        p.drawPolygon(QPolygonF{{0, h}, {0, h * .81}, {w * .25, h}});
        p.drawPolygon(QPolygonF{{w * .86, 0}, {w, 0}, {w, h * .3}});
        if (h < 260)
            return;
        const QPointF at(w / 2, h / 2 - 60);
        p.save();
        p.translate(at);
        p.rotate(45);
        p.setBrush(QColor(53, 57, 88, 184));
        p.setPen(QPen(QColor(154, 172, 231, 110), 1.5));
        p.drawRoundedRect(QRectF(-24, -24, 48, 48), 8, 8);
        p.setPen(QPen(QColor(112, 241, 214, 155), 3, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QLineF(-7, 29, 15, 29));
        p.drawLine(QLineF(29, -7, 29, 15));
        p.restore();
        paintIcon(p, Icon::Live, QRectF(at - QPointF(16, 16), QSizeF(32, 32)), ink::mint);
    }
};

class Timeline final : public QSlider {
  public:
    Timeline() : QSlider(Qt::Horizontal) {
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setMinimumSize(54, 26);
        setAccessibleName("播放进度");
    }

  protected:
    static constexpr int inset = 9;
    int valueAt(QMouseEvent *e) const {
        return QStyle::sliderValueFromPosition(minimum(), maximum(), qRound(e->position().x()) - inset,
                                               std::max(1, width() - inset * 2));
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const int span = std::max(1, width() - inset * 2);
        const int played = QStyle::sliderPositionFromValue(minimum(), maximum(), sliderPosition(), span);
        const qreal center = height() / 2.;
        const auto track = QRectF(inset, center - 2.5, span, 5);
        p.setPen(Qt::NoPen);
        p.setBrush(ink::track.get());
        p.drawRoundedRect(track, 2.5, 2.5);
        if (!isEnabled())
            return;
        QLinearGradient progress(track.topLeft(), track.topRight());
        progress.setColorAt(0, ink::Color{0x6871cf, 0x8894ff}.get());
        progress.setColorAt(.55, ink::Color{0x139cab, 0x4ddded}.get());
        progress.setColorAt(1, ink::focus.get());
        p.setBrush(progress);
        p.drawRoundedRect(QRectF(inset, track.y(), played, track.height()), 2.5, 2.5);
        if (underMouse() || isSliderDown() || hasFocus()) {
            p.setPen(QPen(QColor("#7d83a7"), 1));
            for (int i = 1; i < 10; ++i) {
                const auto x = inset + span * i / 10.;
                p.drawLine(QLineF(x, center + 5, x, center + 8));
            }
        }
        p.translate(inset + played, center);
        p.rotate(45);
        p.setPen(QPen(QColor(ink::navy), 1.5));
        p.setBrush(isSliderDown() || underMouse() ? QColor(ink::mint) : Qt::white);
        p.drawRoundedRect(QRectF(-6, -6, 12, 12), 2, 2);
        p.fillRect(QRectF(-2, -2, 4, 4), QColor(ink::teal));
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton) {
            QSlider::mousePressEvent(e);
            return;
        }
        setSliderDown(true);
        setSliderPosition(valueAt(e));
        e->accept();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        auto v = valueAt(e);
        if (isSliderDown())
            setSliderPosition(v);
        QToolTip::showText(e->globalPosition().toPoint(), clockText(v), this);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (isSliderDown() && e->button() == Qt::LeftButton) {
            setSliderPosition(valueAt(e));
            setSliderDown(false);
            e->accept();
        } else
            QSlider::mouseReleaseEvent(e);
    }
};
} // namespace

Room::Room(Shell *s, QString room, QString path, bool anonymousEntry)
    : TabPage(s), anonymous(anonymousEntry), api(s->api.roomSession(anonymous)), id(std::move(room)), file(std::move(path)) {
    target = api.cookie.isEmpty() ? 250 : s->store.settings["quality"].toInt(10000);
    // Metadata and the preferred stream can be fetched while Qt initializes
    // the first player. Start ingest only after the room confirms it is live.
    if (file.isEmpty()) {
        opening = OpeningStream{id, target, {}};
        refresh();
        api.play(this, id, target, false, [this](Plan result, QString error) {
            if (opening) {
                opening->failed = !error.isEmpty();
                opening->result = std::move(result);
                startWhenOnline();
            }
        });
    }
    auto dir = shell->store.cache + "/timeshift/" + sessionKey;
    ring = std::make_shared<Ring>(dir);
    title = file.isEmpty() ? id : QFileInfo(file).fileName();
    if (!file.isEmpty())
        name = "本地回放";
    auto policyRows = s->store.rows("SELECT policy FROM rooms WHERE id=?", {id});
    if (!policyRows.isEmpty())
        policy = policyRows.first().toMap()["policy"].toInt();
    auto host = new QVBoxLayout(this);
    host->setContentsMargins(0, 0, 0, 0);
    fade.setSingleShot(true);
    layoutUi();
    tick.setInterval(500);
    connect(&tick, &QTimer::timeout, this, &Room::updateUi);
    tick.start();
    if (!file.isEmpty()) {
        connect(&flush, &QTimer::timeout, this, [this] {
            if (playing && !background && side->isVisible())
                replayChat->setPosition(replayPosition());
        });
        flush.start(50);
        player->open(file);
        return;
    }
    ingest = new Ingest(ring);
    ingest->moveToThread(&worker);
    connect(&worker, &QThread::finished, ingest, &QObject::deleteLater);
    worker.start();
    connect(s->session.get(), &WindowSession::dualLineChanged, ingest, &Ingest::setDualLine);
    connect(s->session.get(), &WindowSession::dualLineChanged, this, [this](bool enabled) {
        if (!enabled)
            lastRouteSwitch = lastJointStall = {};
    });
    QMetaObject::invokeMethod(ingest, [i = ingest, enabled = s->store.settings["dualLine"].toBool()] {
        i->setDualLine(enabled);
    });
    connect(ingest, &Ingest::routeStatus, this, [this](QString state, bool stalled) {
        routeStatus = std::move(state);
        bothRoutesStalled = stalled;
        if (stalled) {
            lastJointStall = QTime::currentTime();
            resetCatchUp();
        }
    });
    connect(ingest, &Ingest::routeSwitched, this, [this](quint64 source) {
        if (source != latestNode || !shell->store.settings["dualLine"].toBool())
            return;
        lastRouteSwitch = QTime::currentTime();
    });
    connect(ingest, &Ingest::frameRate, this, [this](double value) { fps = value; });
    connect(ingest, &Ingest::ready, this, &Room::accepted);
    connect(ingest, &Ingest::bitrate, this, [this](double b) { rate = b; });
    recordGrace.setSingleShot(true);
    recordGrace.setTimerType(Qt::PreciseTimer);
    connect(&recordGrace, &QTimer::timeout, this, &Room::stopRecord);
    reconnect.setSingleShot(true);
    connect(&reconnect, &QTimer::timeout, this, [this] {
        if (!frozen)
            resolve(failedFlvRounds >= 3);
    });
    connect(ingest, &Ingest::interrupted, this, [this](quint64 source) {
        if (closing || frozen || !online || source <= retiredThrough)
            return;
        hasSource = false;
        resetCatchUp();
        if (rec && !recordGrace.isActive())
            recordGrace.start(60000);
        notice("直播流中断，正在重连");
    });
    connect(ingest, &Ingest::failed, this, [this](quint64 source, QString m, bool switching) {
        if (closing || frozen || !online || source != latestNode)
            return;
        if (++node < pendingPlan.urls.size()) {
            notice("正在切换备用节点");
            startNode();
            return;
        }
        if (!pendingPlan.hls)
            ++failedFlvRounds;
        notice((switching ? "切档失败，保留当前播放 · " : "正在重连 · ") + m);
        retryStream();
    });
    flush.setInterval(50);
    connect(&flush, &QTimer::timeout, this, &Room::messages);
    flush.start();
    info.setTimerType(Qt::PreciseTimer);
    info.setInterval(waitingRoomPollMs);
    connect(&info, &QTimer::timeout, this, &Room::refresh);
    info.start();
}
Room::~Room() {
    closing = true;
    stopAutoDanmaku();
    ring->finish();
    if (ingest && worker.isRunning()) {
        QMetaObject::invokeMethod(
            ingest, [i = ingest] { i->halt(); }, Qt::BlockingQueuedConnection);
        worker.quit();
        worker.wait();
    }
    if (rec) {
        rec->stop();
        rec->join();
    }
    delete player;
    player = nullptr;
}
void Room::layoutUi() {
    view = new QWidget(this);
    layout()->addWidget(view);
    auto root = new QHBoxLayout(view);
    root->setContentsMargins(8, 4, 8, 8);
    root->setSpacing(8);
    auto main = new QFrame;
    main->setObjectName("panel");
    auto column = new QVBoxLayout(main);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    root->addWidget(main, 72);
    auto video = new QWidget;
    video->setObjectName("video");
    auto grid = new QGridLayout(video);
    grid->setContentsMargins(0, 0, 0, 0);
    player = new Player(ring);
    grid->addWidget(player, 0, 0);
    offlineCover = new WaitingCover;
    grid->addWidget(offlineCover, 0, 0);
    coverUrl.clear();
    offlineCover->setVisible(file.isEmpty() && !online);
    shotToast = button("截图已保存", "打开截图目录");
    shotToast->setObjectName("shotToast");
    grid->addWidget(shotToast, 0, 0, Qt::AlignRight | Qt::AlignBottom);
    shotToast->hide();
    connect(shotToast, &QPushButton::clicked, this,
            [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(lastShot).absolutePath())); });
    roomLabel = new RoomTitle(title);
    grid->addWidget(roomLabel, 0, 0, Qt::AlignTop | Qt::AlignLeft);
    status = label(file.isEmpty() ? "正在连接直播间…" : "", "overlay");
    status->setWordWrap(true);
    status->setAttribute(Qt::WA_TransparentForMouseEvents);
    grid->addWidget(status, 0, 0, Qt::AlignCenter);
    column->addWidget(video, 1);
    auto seekbar = new QHBoxLayout;
    seekbar->setContentsMargins(12, 9, 12, 2);
    seekbar->setSpacing(10);
    column->addLayout(seekbar);
    playBtn = iconButton(Icon::Play, "播放 · 空格", 36, 19, ink::navy);
    playBtn->setProperty("paused", true);
    playBtn->setEnabled(false);
    playBtn->setObjectName("playPause");
    connect(playBtn, &QPushButton::clicked, this, &Room::togglePause);
    seekbar->addWidget(playBtn);
    clock = label("00:00", "clock");
    seekbar->addWidget(clock);
    timeline = new Timeline;
    timeline->setTracking(false);
    seekbar->addWidget(timeline, 1);
    connect(timeline, &QSlider::sliderReleased, this, [this] { seek(timeline->sliderPosition() * 1000LL); });
    edge = button(file.isEmpty() ? "实时" : "1.0×", file.isEmpty() ? "回到实时" : "回放倍速");
    edge->setIcon(file.isEmpty() ? icon(Icon::Live, ink::accent) : icon(Icon::Forward));
    seekbar->addWidget(edge);
    if (file.isEmpty()) {
        edge->setObjectName("liveEdge");
        catchUpButton = button("加速", "从当前位置以 1.5 倍速追到实时");
        catchUpButton->setIcon(icon(Icon::Forward, ink::accent));
        catchUpButton->setParent(main);
        catchUpButton->setObjectName("catchUp");
        catchUpButton->setEnabled(false);
        catchUpButton->hide();
        catchUpHide.setSingleShot(true);
        catchUpHide.setInterval(180);
        connect(&catchUpHide, &QTimer::timeout, catchUpButton, &QWidget::hide);
        main->setAttribute(Qt::WA_Hover);
        main->installEventFilter(this);
        edge->installEventFilter(this);
        connect(catchUpButton, &QPushButton::clicked, this, [this] {
            if (!playing || !online || !hasSource || bothRoutesStalled)
                return;
            manualCatchUp = true;
            player->property("pause", "no");
            catchUpButton->hide();
            updateUi();
        });
        connect(timeline, &QSlider::sliderPressed, this, &Room::resetCatchUp);
    }
    connect(edge, &QPushButton::clicked, this, [this] {
        if (file.isEmpty()) {
            seek(ring->last());
            return;
        }
        QMenu m;
        for (double n : {0.5, 0.75, 1., 1.25, 1.5, 2.})
            m.addAction(QString::number(n) + "×", this, [this, n] {
                player->property("speed", QString::number(n));
                edge->setText(QString::number(n) + "×");
            });
        m.exec(edge->mapToGlobal(QPoint(0, 0)));
    });
    auto bar = new QHBoxLayout;
    bar->setContentsMargins(10, 2, 10, 9);
    bar->setSpacing(3);
    column->addLayout(bar);
    sound = iconButton(Icon::Sound, "静音");
    sound->setObjectName("sound");
    bar->addWidget(sound);
    connect(sound, &QPushButton::clicked, this, [this] { setMuted(!muted); });
    auto volume = new VolumeSlider;
    volume->setObjectName("volume");
    volume->setMinimumWidth(40);
    volume->setMaximumWidth(72);
    volume->setAccessibleName("音量");
    volume->setCursor(Qt::PointingHandCursor);
    volume->setRange(0, 100);
    volume->setValue(shell->store.settings["volume"].toInt(75));
    bar->addWidget(volume);
    player->property("volume", QString::number(volume->value()));
    connect(volume, &QSlider::valueChanged, this,
            [this](int v) { player->property("volume", QString::number(v)); });
    connect(volume, &QSlider::sliderReleased, this,
            [this, volume] { shell->store.set("volume", volume->value()); });
    quality = compactButton(Icon::Signal, "画质", "选择实际可用档位", ink::accent);
    quality->setObjectName("quality");
    quality->setAccessibleName("画质");
    bar->addWidget(quality);
    connect(quality, &QPushButton::clicked, this, &Room::qualityMenu);
    auto shot = iconButton(Icon::Camera, "截图 · F12");
    bar->addWidget(shot);
    connect(shot, &QPushButton::clicked, this, &Room::screenshot);
    recBtn = compactButton(Icon::Record, "录制", "开始录制，包含现有回看缓存", ink::coral);
    recBtn->setObjectName("record");
    bar->addWidget(recBtn);
    connect(recBtn, &QPushButton::clicked, this, [this] {
        if (rec)
            stopRecord();
        else
            record();
    });
    auto rules = iconButton(Icon::Down, "本房自动录制策略", 26, 17);
    bar->addWidget(rules);
    connect(rules, &QPushButton::clicked, this, [this, rules] {
        QMenu m;
        int n = 0;
        for (auto text : {"跟随全局", "本房自动录制", "本房不自动录制"}) {
            int p = n++;
            auto a = m.addAction(text, this, [this, p] {
                policy = p;
                shell->store.exec("INSERT INTO rooms(id,policy) VALUES(?,?) ON CONFLICT(id) DO UPDATE SET "
                                  "policy=excluded.policy",
                                  {id, p});
            });
            a->setCheckable(true);
            a->setChecked(p == policy);
        }
        m.exec(rules->mapToGlobal(QPoint(0, 0)));
    });
    for (auto w : {quality, recBtn, rules})
        w->setVisible(file.isEmpty());
    bar->addStretch();
    retryBtn = iconButton(Icon::Refresh, "刷新房间或切换节点");
    bar->addWidget(retryBtn);
    retryBtn->setVisible(file.isEmpty());
    connect(retryBtn, &QPushButton::clicked, this, [this] {
        if (online)
            resolve();
        else
            refresh();
    });
    favoriteButton = iconButton(Icon::Star, "添加收藏");
    favoriteButton->setObjectName("favorite");
    favoriteButton->setCheckable(true);
    favoriteButton->setVisible(file.isEmpty());
    bar->addWidget(favoriteButton);
    updateFavoriteButton(shell->isRoomFavorite(id));
    connect(shell->session.get(), &WindowSession::roomFavoriteChanged, favoriteButton, [this](const QString &roomId, bool favorite) {
        if (roomId == id)
            updateFavoriteButton(favorite);
    });
    connect(favoriteButton, &QPushButton::clicked, this, [this] {
        shell->setRoomFavorite(id, !shell->isRoomFavorite(id), title, name);
        updateFavoriteButton(shell->isRoomFavorite(id));
    });
    chatButton = iconButton(Icon::Chat, "折叠弹幕");
    chatButton->setObjectName("toggleChat");
    chatButton->setCheckable(true);
    bar->addWidget(chatButton);
    connect(chatButton, &QPushButton::clicked, this, &Room::toggleChat);
    fullButton = iconButton(Icon::Fullscreen, "全屏");
    fullButton->setObjectName("fullscreen");
    bar->addWidget(fullButton);
    connect(fullButton, &QPushButton::clicked, this, [this] {
        auto w = window();
        w->isFullScreen() ? w->showNormal() : w->showFullScreen();
        updateViewButtons();
    });
    side = new QFrame;
    side->setObjectName("chatPanel");
    side->setMinimumWidth(190);
    side->setMaximumWidth(450);
    root->addWidget(side, 28);
    auto chatCol = new QVBoxLayout(side);
    chatCol->setContentsMargins(9, 8, 9, 8);
    chatCol->setSpacing(7);
    auto filters = new QHBoxLayout;
    chatCol->addLayout(filters);
    auto group = new QButtonGroup(view);
    allChatButton = button("全部");
    auto scButton = button("SC");
    group->addButton(allChatButton, 0);
    group->addButton(scButton, 2); // Both chat models use filter 2 for Super Chats.
    for (auto b : {allChatButton.data(), scButton}) {
        b->setObjectName("filter");
        b->setCheckable(true);
        filters->addWidget(b);
    }
    allChatButton->setChecked(true);
    setViewerCount(viewerCount);
    dmState = label(file.isEmpty() ? "正在连接弹幕…" : "同步历史弹幕", "muted");
    dmState->setWordWrap(true);
    chatCol->addWidget(dmState);
    if (file.isEmpty())
        model = liveChat = new ChatModel(shell->store.cache + "/dm", shell->store.disk, view,
                                         api.cookie.isEmpty() ? 0 : api.uid.toLongLong());
    else
        model = replayChat = new ReplayChatModel(file, shell->store.disk, view);
    list = new ChatListView;
    list->setModel(model);
    list->setItemDelegate(new ChatDelegate(api, list));
    if (liveChat)
        setupSearch(chatCol, filters, group);
    chatCol->addWidget(list, 1);
    unread = button("", "回到最新弹幕");
    unread->setObjectName("unread");
    unread->setIcon(icon(Icon::Down, ink::navy));
    unread->hide();
    chatCol->addWidget(unread);
    if (replayChat) {
        connect(replayChat, &ReplayChatModel::advanced, this, [this] {
            if (follow)
                list->scrollToBottom();
            if (paintSoughtChat && replayChat->containsPosition()) {
                paintSoughtChat = false;
                if (list->isVisible())
                    list->viewport()->repaint();
            }
        });
    } else {
        connect(liveChat, &QAbstractItemModel::rowsInserted, list, [this](const QModelIndex &, int first, int last) {
            if (chatError.isEmpty())
                dmState->hide();
            if (follow) {
                list->scrollToBottom();
            } else {
                unseen += last - first + 1;
                unread->setText(QString("有 %1 条新弹幕").arg(unseen));
                unread->setVisible(!searchPanel->isVisible());
            }
        });
        connect(liveChat, &ChatModel::storageError, this, [this] {
            notice("弹幕缓存写入失败，当前仍可观看最近的弹幕");
        });
    }
    auto applyFilter = [this, group] {
        const int i = group->checkedId();
        if (replayChat)
            replayChat->filter(i);
        else
            liveChat->filter(i, shell->store.settings.value("hideChatStickers").toBool());
        if (searchPanel)
            searchPanel->filterChanged();
        list->scrollToBottom();
        follow = true;
        unseen = 0;
        unread->hide();
        if (liveChat && wire && chatError.isEmpty()) {
            dmState->setText(liveChat->rowCount() ? QString() : QStringLiteral("暂无弹幕"));
            dmState->setVisible(!dmState->text().isEmpty());
        }
    };
    connect(group, &QButtonGroup::idClicked, view, applyFilter);
    if (liveChat) {
        applyFilter();
        connect(shell->session.get(), &WindowSession::chatStickerFilterChanged, view, applyFilter);
    }
    connect(unread, &QPushButton::clicked, this, [this] {
        follow = true;
        unseen = 0;
        list->scrollToBottom();
        unread->hide();
    });
    connect(list, &ChatListView::pauseFollowRequested, this, [this] { follow = false; });
    auto scrollBar = list->verticalScrollBar();
    auto userScrolled = [this, scrollBar] {
        // actionTriggered exposes the new slider position before value() changes.
        follow = scrollBar->sliderPosition() >= scrollBar->maximum() - 3;
        if (follow) {
            unseen = 0;
            unread->hide();
        }
    };
    connect(scrollBar, &QScrollBar::actionTriggered, this, userScrolled);
    connect(scrollBar, &QScrollBar::sliderReleased, this, userScrolled);
    setupComposer(chatCol);
    side->setVisible(shell->store.settings["chat"].toBool(true));
    updateViewButtons();
    syncAccount();
    connect(player, &Player::error, this, [this](QString m) { notice(m); });
    connect(player, &Player::loaded, this, [this] {
        playing = true;
        offlineCover->hide();
        playBtn->setEnabled(true);
        emit changed();
    });
    connect(player, &Player::captured, this, [this](QString path) {
        lastShot = path;
        QImageReader reader(path);
        reader.setScaledSize(QSize(66, 37));
        shotToast->setIcon(QPixmap::fromImage(reader.read()));
        shotToast->setIconSize({66, 37});
        shotToast->show();
        QTimer::singleShot(1500, view, [this, path] {
            if (lastShot == path)
                shotToast->hide();
        });
    });
    connect(player, &Player::moved, this, [this] {
        if (!roomLabel->isVisible())
            refreshRoomLabel();
        roomLabel->show();
        fade.start(3000);
    });
    connect(&fade, &QTimer::timeout, roomLabel, &QWidget::hide);
    if (muted) {
        player->property("mute", "yes");
        setButtonIcon(sound, Icon::Muted, "取消静音", ink::yellow);
    }
    refreshRoomLabel();
}
bool Room::eventFilter(QObject *watched, QEvent *event) {
    const auto type = event->type();
    if (watched == composerBox && type == QEvent::Resize && narrowComposer != (composerBox->width() < composerBreakpoint))
        layoutComposer();
    if (!catchUpButton)
        return QWidget::eventFilter(watched, event);
    if (watched == edge) {
        if (type == QEvent::Enter)
            catchUpHide.stop();
        if (type == QEvent::Enter || ((type == QEvent::Move || type == QEvent::Resize) && catchUpButton->isVisible())) {
            const int height = catchUpButton->sizeHint().height();
            catchUpButton->setGeometry(edge->x(), edge->y() - height, edge->width(), height);
            catchUpButton->raise();
            catchUpButton->show();
        } else if (type == QEvent::Hide) {
            catchUpHide.stop();
            catchUpButton->hide();
        }
    } else if (watched == catchUpButton->parentWidget() && catchUpButton->isVisible()) {
        if (type == QEvent::HoverMove || type == QEvent::HoverEnter) {
            const auto pos = static_cast<QHoverEvent *>(event)->position().toPoint();
            const auto area = edge->geometry().united(catchUpButton->geometry()).adjusted(-6, -3, 6, 3);
            if (area.contains(pos))
                catchUpHide.stop();
            else if (!catchUpHide.isActive())
                catchUpHide.start();
        } else if (type == QEvent::Leave) {
            catchUpHide.start();
        }
    }
    return QWidget::eventFilter(watched, event);
}
void Room::notice(QString m) {
    condition = m;
    if (view) {
        status->setText(m);
        status->setVisible(!m.isEmpty());
    }
    emit changed();
}
void Room::refreshRoomLabel() {
    if (!view || !file.isEmpty())
        return;
    QStringList parts;
    if (!name.isEmpty())
        parts << name;
    if (!title.isEmpty())
        parts << title;
    if (parts.isEmpty())
        parts << id;
    const auto state = liveStatus.text();
    if (!state.isEmpty())
        parts << state;
    roomLabel->setText(parts.join(QStringLiteral("   ·   ")));
}
void Room::updateFavoriteButton(bool favorite) {
    if (favoriteButton) {
        favoriteButton->setChecked(favorite);
        setButtonIcon(favoriteButton, favorite ? Icon::StarFilled : Icon::Star,
                      favorite ? "取消收藏" : "添加收藏", favorite ? ink::yellow : ink::text);
    }
}
void Room::setViewerCount(qint64 count) {
    viewerCount = count;
    if (allChatButton)
        allChatButton->setText(count >= 0 ? QString("全部(%1)").arg(count) : QStringLiteral("全部"));
}
void Room::refresh() {
    if (roomLoading || frozen || !file.isEmpty())
        return;
    roomLoading = true;
    api.roomInfo(
        this, id, [this](auto j, QString e) {
            roomLoading = false;
            if (frozen)
                return;
            const auto d = j["data"].toObject();
            const auto roomId = d["room_id"].toInteger();
            if (e.isEmpty() && roomId <= 0)
                e = "未取得有效房间号";
            if (!e.isEmpty()) {
                liveStatus = {};
                refreshRoomLabel();
                opening.reset();
                setViewerCount(-1);
                if (!playing)
                    notice("房间信息获取失败 · " + e);
                return;
            }
            const auto nextId = QString::number(roomId);
            const auto nextTitle = d["title"].toString();
            const bool metadataChanged = nextId != id || nextTitle != title;
            if (id != nextId) {
                id = nextId;
                updateFavoriteButton(shell->isRoomFavorite(id));
            }
            title = nextTitle;
            liveStatus = RoomLiveStatus::fromInfo(d);
            const bool live = liveStatus.status == 1;
            const bool roomChanged = chatRoom != id;
            const bool newChatSession = !chatRoom.isEmpty() && (roomChanged || chatLive != live ||
                (chatStartedAt && liveStatus.startedAt && chatStartedAt != liveStatus.startedAt));
            if (newChatSession) {
                api.clearRoomEmotes(chatRoom);
                resetChatSession();
            }
            if (roomChanged) {
                delete wire;
                wire = nullptr;
                chatStartedAt = 0;
            }
            if (!live || liveStatus.startedAt)
                chatStartedAt = liveStatus.startedAt;
            chatRoom = id;
            chatLive = live;
            if (live || !silent) {
                if (!wire || newChatSession || feedback.blocked)
                    refreshUserInfo();
                startChat();
            }
            const int interval = live ? liveRoomInfoMs : waitingRoomPollMs;
            if (info.interval() != interval)
                info.setInterval(interval);
            emit liveStatusChecked(live);
            refreshRoomLabel();
            // Keep visited in Unix seconds, with sub-second precision for quick tab switches.
            // A background metadata refresh must not move the room up in recent history.
            if (roomChanged) {
                shell->store.exec("INSERT INTO rooms(id,title,uname,visited) VALUES(?,?,?,?) ON CONFLICT(id) DO "
                                  "UPDATE SET title=excluded.title,visited=MAX(rooms.visited,excluded.visited)",
                                  {id, title, name, viewedAt / 1000.0});
            } else if (metadataChanged) {
                shell->store.exec("UPDATE rooms SET title=? WHERE id=?", {title, id});
            }
            if (name.isEmpty() && (!lastAnchorRequest.isValid() || lastAnchorRequest.elapsed() >= liveRoomInfoMs)) {
                lastAnchorRequest.start();
                api.get(this, Api::live("/live_user/v1/UserInfo/get_anchor_in_room"),
                               QUrlQuery({{"roomid", id}}), [this](auto j, auto) {
                                   const auto anchor = j["data"].toObject()["info"].toObject();
                                   name = anchor["uname"].toString();
                                   portraitUrl = anchor["face"].toString();
                                   if (!name.isEmpty()) {
                                       shell->store.exec("UPDATE rooms SET uname=? WHERE id=?", {name, id});
                                       refreshRoomLabel();
                                   }
                                   emit changed();
                               });
            }
            if (!live) {
                opening.reset();
                setViewerCount(-1);
                auto cover = d["user_cover"].toString();
                if (cover.isEmpty())
                    cover = d["keyframe"].toString();
                if (view) {
                    offlineCover->show();
                    if (coverUrl != cover) {
                        offlineCover->clear();
                        coverUrl.clear();
                    }
                }
                if (view && !cover.isEmpty() && coverUrl != cover && QUrl(cover).host().endsWith(".hdslb.com")) {
                    coverUrl = cover;
                    QUrl u(cover);
                    u.setScheme("https");
                    api.image(view, u, {}, [this, cover](QImage image) {
                        if (online || coverUrl != cover || image.isNull())
                            return;
                        // Only the low-frequency colours are needed for the backdrop.
                        offlineCover->setPixmap(QPixmap::fromImage(image.scaled(32, 18, Qt::KeepAspectRatio,
                                                                                Qt::SmoothTransformation)));
                        offlineCover->show();
                    });
                }
                if (online) {
                    ++request;
                    resetCatchUp();
                    retiredThrough = ++latestNode;
                    hasSource = false;
                    attempt = failedFlvRounds = 0;
                    reconnect.stop();
                    QMetaObject::invokeMethod(ingest, [i = ingest] { i->halt(); });
                    if (player)
                        player->command({"stop"});
                    stopRecord();
                }
                if (silent) {
                    delete wire;
                    wire = nullptr;
                }
                online = playing = false;
                updateComposer();
                qn = 0;
                incomingPixels = {};
                fps = rate = 0;
                autoStarted = false;
                resumeRecording = resumeSilently = false;
                requestHistory();
                notice("主播当前未开播");
                return;
            }
            if (view)
                offlineCover->hide();
            if (!online) {
                online = true;
                updateComposer();
                notice("已开播，正在连接直播流");
                startWhenOnline();
            }
            requestHistory();
            // The room audience tab uses the online rank count. Room metadata and heartbeats report popularity.
            api.get(wire, Api::live("/xlive/general-interface/v1/rank/queryContributionRank"),
                    QUrlQuery({{"room_id", id}, {"ruid", QString::number(d["uid"].toInteger())},
                               {"type", "online_rank"}, {"switch", "contribution_rank"}, {"platform", "web"},
                               {"page", "1"}, {"page_size", "1"}, {"web_location", "444.8"}}),
                    [this, revision = accountRevision](auto j, QString error) {
                        if (online && revision == accountRevision)
                            setViewerCount(error.isEmpty() ? j["data"].toObject()["count"].toInteger(-1) : -1);
                    });
            emit changed();
        });
}
void Room::startChat() {
    if (wire)
        return;
    wire = new ChatWire(api, chatRoom, this);
    connect(wire, &ChatWire::arrived, this, [this](QList<QJsonObject> items) {
        const auto time = ring->last();
        for (auto &m : items) {
            m["stream_ms"] = time;
            // Keep the chat page timestamps ordered, but omit offline messages from recording backfill.
            if (!online)
                m["outside_broadcast"] = true;
            else if (rec)
                rec->message(m);
        }
        if (!silent)
            batch.append(std::move(items));
    });
    connect(wire, &ChatWire::status, this, [this](QString m) {
        chatError = m;
        if (!view)
            return;
        dmState->setText(m.isEmpty() ? (model->rowCount() ? QString() : "暂无弹幕") : m);
        dmState->setVisible(!dmState->text().isEmpty());
    });
    wire->begin();
}
void Room::startWhenOnline() {
    if (!online || closing || frozen)
        return;
    if (opening && opening->room == id && opening->quality == target) {
        if (!opening->result)
            return;
        if (!opening->failed) {
            auto next = std::move(*opening->result);
            opening.reset();
            usePlan(std::move(next));
            return;
        }
    }
    resolve();
}
void Room::usePlan(Plan next) {
    if (!online || frozen || closing)
        return;
    if (next.urls.isEmpty()) {
        if (!next.hls)
            ++failedFlvRounds;
        notice("当前房间没有返回可用直播节点，正在重试");
        retryStream();
        return;
    }
    pendingPlan = std::move(next);
    node = 0;
    startNode();
}
void Room::resolve(bool alternate) {
    if (!online || frozen)
        return;
    opening.reset();
    reconnect.stop();
    ++latestNode; // The API request owns the next attempt, even while the previous source still plays.
    int serial = ++request;
    api.play(this, id, target, alternate, [this, serial](Plan p, QString e) {
        if (serial != request || closing || frozen)
            return;
        if (!e.isEmpty()) {
            notice(e);
            retryStream();
            return;
        }
        usePlan(std::move(p));
    });
}
void Room::retryStream() {
    reconnect.start(1000 << std::min(3, attempt));
    attempt = std::min(3, attempt + 1);
}
void Room::startNode() {
    auto url = pendingPlan.urls.value(node);
    if (url.isEmpty())
        return;
    resetCatchUp();
    QMetaObject::invokeMethod(
        ingest, [i = ingest, url, id = id, next = pendingPlan, source = ++latestNode,
                 agent = api.userAgent()] { i->start(QUrl(url), id, next, source, agent); });
}
void Room::accepted(quint64 source, Plan incoming, QSize pixels, double frameRate, qint64 mediaTime) {
    if (!online || frozen || closing || source <= retiredThrough)
        return;
    hasSource = true;
    recordGrace.stop();
    auto old = qn;
    plan = std::move(incoming);
    qualityAge.restart();
    qn = plan.qn;
    hls = plan.hls;
    incomingPixels = pixels;
    qualityStart = mediaTime;
    fps = frameRate;
    rate = 0;
    if (source == latestNode) {
        attempt = failedFlvRounds = 0;
        reconnect.stop();
        notice({});
    }
    if (!autoStarted) {
        autoStarted = true;
        if (resumeRecording || policy == 1 || (policy == 0 && shell->store.settings["autoRecord"].toBool()))
            record(true);
        if (resumeSilently && rec)
            shell->closeRoom(this, true);
        resumeRecording = resumeSilently = false;
    }
    if (player && (!playing || old == 0)) {
        player->live(ring->last());
        streamStart = player->startTime;
    }
    if (view)
        fade.start(3000);
    emit changed();
}
void Room::choose(int n) {
    target = n;
    attempt = failedFlvRounds = 0;
    resolve();
}
void Room::qualityMenu() {
    QMenu menu;
    for (int n : plan.qualities) {
        bool locked = api.cookie.isEmpty() && n > 250;
        QString t = QString::number(n);
        t += "   " + measured.value(n, plan.codec + " · 待测");
        if (locked)
            t += anonymous ? "   匿名观看不可选" : "   需登录";
        auto a = menu.addAction(t, this, [this, n] { choose(n); });
        a->setEnabled(!locked);
        a->setCheckable(true);
        a->setChecked(n == qn);
    }
    menu.exec(quality->mapToGlobal(QPoint(0, 0)));
}
void Room::record(bool autoMode) {
    if (rec || !view || !online || !hasSource)
        return;
    auto &s = shell->store;
    auto now = QDateTime::currentDateTime();
    QString base = s.settings["template"].toString("{yyyyMMdd}_{HHmmss}_{room_id}_{uname}_{title}");
    base.replace("{yyyyMMdd}", now.toString("yyyyMMdd"))
        .replace("{HHmmss}", now.toString("HHmmss"))
        .replace("{room_id}", id)
        .replace("{uname}", name)
        .replace("{title}", title);
    RecordOptions opt{s.recDir, safeName(base), qint64(s.settings["splitMb"].toInt(4096)) << 20,
                      qint64(s.settings["splitMin"].toInt(120)) * 60000};
    if (opt.base.isEmpty())
        opt.base = now.toString("yyyyMMdd_HHmmss") + "_" + id;
    recSegments.clear();
    rec = new Recorder(ring, opt, this);
    connect(rec, &Recorder::warning, this, &Room::notice);
    connect(rec, &Recorder::opened, this, [this](QString path, qint64 start) {
        recSegments.append({start, path});
    });
    connect(rec, &Recorder::opened, shell->session.get(), [s = &s, id = id, title = title](QString path) {
        s->exec("INSERT OR REPLACE INTO recordings VALUES(?,?,?,?,?)",
                {path, id, title, QDateTime::currentSecsSinceEpoch(), "recording"});
    });
    connect(rec, &Recorder::closed, shell->session.get(), [s = &s](QString path) {
        s->exec("UPDATE recordings SET state='complete' WHERE path=?", {path});
    });
    connect(rec, &Recorder::repairNeeded, shell->session.get(), [s = &s](QString path) {
        s->exec("UPDATE recordings SET state='needs_repair' WHERE path=?", {path});
    });
    connect(rec, &Recorder::done, this, [this](QString err) {
        recordGrace.stop();
        rec->deleteLater();
        rec = nullptr;
        if (archiveIndex >= 0)
            seek(ring->first());
        recSegments.clear();
        if (!err.isEmpty()) {
            notice(err);
            if (silent) {
                auto warning = new QMessageBox(QMessageBox::Warning, "后台录制已停止",
                                               QString("%1（%2）\n%3").arg(title, id, err), QMessageBox::Ok, shell);
                warning->setAttribute(Qt::WA_DeleteOnClose);
                warning->show();
            }
        }
        emit changed();
        if (silent)
            shell->closeRoom(this);
    });
    while (!batch.isEmpty())
        messages();
    rec->start(!autoMode, {},
               autoMode ? ChatSnapshot{}
                        : liveChat->snapshot(std::max<qint64>(ring->first(), ring->last() - 600000)));
    emit changed();
}
void Room::stopRecord() {
    if (rec)
        rec->stop();
}
QString Room::recordingState() const {
    if (recordGrace.isActive())
        return QString("等待重连 · %1 秒").arg((recordGrace.remainingTime() + 999) / 1000);
    return silent ? QStringLiteral("后台录制") : QStringLiteral("正在录制");
}
QString Room::recordingPath() const {
    return rec && !recSegments.isEmpty() ? recSegments.last().second : QString();
}
void Room::setMuted(bool b) {
    muted = b;
    if (view) {
        player->property("mute", b ? "yes" : "no");
        setButtonIcon(sound, b ? Icon::Muted : Icon::Sound, b ? "取消静音" : "静音",
                      b ? ink::yellow : ink::text);
    }
    emit changed();
}
void Room::visibility(bool active) {
    if (silent)
        return;
    if (background == !active && !frozen)
        return;
    if (active && file.isEmpty()) {
        viewedAt = QDateTime::currentMSecsSinceEpoch();
        if (!chatRoom.isEmpty())
            shell->store.exec("UPDATE rooms SET visited=? WHERE id=?", {viewedAt / 1000.0, id});
    }
    background = !active;
    if (searchPanel)
        searchPanel->setForeground(active);
    if (background && file.isEmpty())
        resetCatchUp();
    if (file.isEmpty())
        player->prepareAudioOnly(!active && !audioOnly && !silent);
    if (!active)
        backgroundAge.start();
    if (active) {
        audioOnly = false;
        if (frozen) {
            frozen = false;
            online = false;
            refresh();
        }
        player->setVideoEnabled(true);
    }
}
void Room::setSilentRecording(bool enabled) {
    if (silent == enabled)
        return;
    silent = enabled;
    if (enabled) {
        stopAutoDanmaku();
        danmakuHistory = scHistory = {};
        ++accountRevision;
        clearPendingEmote();
        tick.stop();
        flush.stop();
        fade.stop();
        background = true;
        playing = false;
        resetCatchUp();
        userShift = posting = audioOnly = false;
        archiveIndex = -1;
        unseen = 0;
        follow = true;
        batch.clear();
        delete view;
        view = nullptr;
        player = nullptr;
        model = liveChat = nullptr;
        searchPanel = nullptr;
        emotePanel = nullptr;
        composerBox = nullptr;
        status = nullptr;
        timeline = nullptr;
    } else {
        layoutUi();
        requestHistory();
        dmState->setText(chatError.isEmpty() ? QStringLiteral("暂无弹幕") : chatError);
        status->setText(condition);
        status->setVisible(!condition.isEmpty());
        tick.start();
        flush.start();
    }
}
void Room::syncAccount() {
    if (!view || !file.isEmpty())
        return;
    bool ok = !api.cookie.isEmpty();
    entry->setEnabled(ok);
    entry->setPlaceholderText(anonymous ? "匿名观看中" : ok ? "发条弹幕…" : "登录后可发送弹幕");
    medal->setVisible(ok);
    QString text = chatMedal.name.isEmpty() ? "粉丝牌" : chatMedal.name;
    if (!chatMedal.name.isEmpty() && chatMedal.level > 0)
        text.prepend(QString::number(chatMedal.level) + " ");
    medal->setText(text);
    medal->setToolTip(chatMedal.name.isEmpty() ? "选择粉丝牌" : "选择粉丝牌 · " + text);
    updateComposer();
}
void Room::refreshUserInfo() {
    if (api.cookie.isEmpty() || chatRoom.isEmpty())
        return;
    api.get(this, Api::live("/xlive/web-room/v1/index/getInfoByUser"), QUrlQuery({{"room_id", id}}),
            [this, revision = accountRevision, serial = ++userInfoRequest](auto j, QString err) {
        if (!err.isEmpty() || revision != accountRevision || serial != userInfoRequest)
            return;
        const auto data = j["data"].toObject();
        const QJsonValue length = data["property"].toObject()["danmu"].toObject()["length"];
        const int units = length.isString() ? length.toString().toInt() : length.toInt();
        danmakuLimit = units > 0 ? std::min(units, maxDanmakuLimit) : defaultDanmakuLimit;
        feedback.roomState(data["block_info"].toObject(), QDateTime::currentMSecsSinceEpoch());
        // curr_weared already reflects this room's restrictions, including any forced medal.
        chatMedal = FanMedal::fromJson(data["medal"].toObject()["curr_weared"].toObject());
        syncAccount();
    });
}
void Room::sessionChanged() {
    if (anonymous)
        return;
    resetChatSession();
    chatMedal = {};
    feedback = {};
    posting = false;
    refreshUserInfo();
    syncAccount();
    if (!file.isEmpty())
        return;
    if (wire) {
        delete wire;
        wire = nullptr;
    }
    if (!chatRoom.isEmpty() && !frozen && (online || !silent)) {
        startChat();
        requestHistory();
    }
    if (!qn) {
        opening.reset();
        target = api.cookie.isEmpty() ? 250 : shell->store.settings["quality"].toInt(10000);
        if (online)
            resolve();
        return;
    }
    if (api.cookie.isEmpty() && qn > 250)
        choose(250);
}
void Room::updateViewButtons() {
    const bool expanded = !side->isHidden(), full = window()->isFullScreen();
    chatButton->setChecked(expanded);
    setButtonIcon(chatButton, expanded ? Icon::Chat : Icon::ChatOff,
                  expanded ? "折叠弹幕" : "展开弹幕", expanded ? ink::accent : ink::text);
    setButtonIcon(fullButton, full ? Icon::ExitFullscreen : Icon::Fullscreen, full ? "退出全屏 · Esc" : "全屏");
    fullButton->setProperty("full", full);
}
void Room::toggleChat() {
    side->setVisible(side->isHidden());
    updateViewButtons();
    if (!side->isHidden())
        requestHistory();
}
void Room::govern(int audioDelay, bool crowded, bool gpuBusy, bool freeze) {
    if (silent)
        return;
    if (freeze) {
        frozen = true;
        online = playing = false;
        stopAutoDanmaku();
        setViewerCount(-1);
        qn = 0;
        ++request;
        retiredThrough = ++latestNode;
        hasSource = false;
        attempt = failedFlvRounds = 0;
        reconnect.stop();
        QMetaObject::invokeMethod(ingest, [i = ingest] { i->halt(); });
        player->command({"stop"});
        delete wire;
        wire = nullptr;
        notice("后台标签已冻结");
        emit changed();
        return;
    }
    if (background && !audioOnly && backgroundAge.isValid() && backgroundAge.elapsed() >= audioDelay) {
        audioOnly = true;
        player->setVideoEnabled(false);
    }
    if ((!crowded && !gpuBusy) || background || rec || qn <= 250 || target <= 250 || window()->isActiveWindow()) {
        pressureTicks = 0;
        prevFrames = -1;
        return;
    }
    const double drops = player->number("frame-drop-count");
    const double frames = player->number("estimated-frame-number");
    if (crowded && prevFrames >= 0 && frames > prevFrames && (drops - prevDrops) / (frames - prevFrames) > 0.05)
        ++pressureTicks;
    else
        pressureTicks = 0;
    prevDrops = drops;
    prevFrames = frames;
    if (pressureTicks >= 6 || gpuBusy) {
        pressureTicks = 0;
        notice("多窗口解码负载较高，正在降至 250 档");
        choose(250);
    }
}
void Room::messages() {
    if (silent) {
        batch.clear();
        return;
    }
    if (batch.isEmpty())
        return;
    auto n = std::min<qsizetype>(100, batch.size());
    auto slice = batch.mid(0, n);
    batch.remove(0, n);
    liveChat->add(slice);
}
void Room::screenshot() {
    if (!player)
        return;
    auto &s = shell->store;
    QDir().mkpath(s.shotDir);
    auto stem = s.shotDir + "/" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz") + "_" +
                safeName(id + "_" + name);
    auto ext = s.settings["jpg"].toBool() ? ".jpg" : ".png";
    player->screenshot(stem + ext);
}
void Room::seek(qint64 t) {
    if (!file.isEmpty()) {
        const auto duration = qRound64(player->number("duration") * 1000);
        t = std::max<qint64>(0, t);
        if (duration > 0)
            t = std::min(t, duration);
        seekTarget = t;
        seekAge.start();
        follow = true;
        paintSoughtChat = true;
        replayChat->setPosition(t, true);
        player->command({"seek", QByteArray::number(t / 1000.), "absolute+exact"});
        return;
    }
    if (!qn)
        return;
    resetCatchUp();
    playLiveFrom(t);
}
void Room::playLiveFrom(qint64 t) {
    auto oldest = rec && !recSegments.isEmpty() ? recSegments.first().first : ring->first();
    const auto last = ring->last();
    t = std::clamp(t, oldest, last);
    userShift = last - t >= liveCatchUp::startMs;
    archiveIndex = -1;
    if (t < ring->first() && rec && !recSegments.isEmpty()) {
        int i = 0;
        while (i + 1 < recSegments.size() && recSegments[i + 1].first <= t)
            ++i;
        archiveIndex = i;
        playing = false;
        streamStart = recSegments[i].first;
        player->command({"loadfile", recSegments[i].second.toUtf8(), "replace", "-1",
                         "start=" + QByteArray::number((t - streamStart) / 1000.)});
        player->property("pause", "no");
        return;
    }
    player->live(t);
    streamStart = player->startTime;
}
void Room::jump(qint64 diff) {
    seek((file.isEmpty() ? streamStart : 0) + qint64(player->number("time-pos") * 1000) + diff);
}
void Room::togglePause() {
    if (!player)
        return;
    if (file.isEmpty()) {
        userShift = true;
        resetCatchUp();
    }
    player->property("pause", player->paused() ? "no" : "yes");
}
bool Room::followingLive() const {
    return playing && online && hasSource && !background && player && !player->paused() &&
           !userShift && archiveIndex < 0 && !timeline->isSliderDown();
}
void Room::setLiveSpeed(double speed) {
    if (liveSpeed != speed) {
        liveSpeed = speed;
        player->property("speed", QString::number(speed));
    }
}
void Room::resetCatchUp() {
    manualCatchUp = false;
    setLiveSpeed(1.0);
}
qint64 Room::replayPosition() {
    auto pos = qRound64(player->number("time-pos") * 1000);
    if (seekTarget >= 0 && std::abs(pos - seekTarget) > 500 && seekAge.elapsed() < 3000)
        return seekTarget;
    seekTarget = -1;
    return pos;
}
void Room::updateUi() {
    if (feedback.retryAt || feedback.unblockAt)
        updateComposer();
    if (silent || background)
        return;
    auto pos = file.isEmpty() ? qRound64(player->number("time-pos") * 1000) : replayPosition();
    if (!file.isEmpty()) {
        auto total = player->number("duration");
        timeline->setRange(0, int(total));
        if (!timeline->isSliderDown())
            timeline->setValue(pos / 1000);
        clock->setText(clockText(pos / 1000) + " / " + clockText(qint64(total)));
    } else {
        if (roomLabel->isVisible())
            refreshRoomLabel();
        auto last = ring->last();
        auto oldest = rec && !recSegments.isEmpty() ? recSegments.first().first : ring->first();
        if (archiveIndex >= 0 && playing && !player->paused()) {
            auto t = streamStart + pos;
            if (t >= ring->first()) {
                playLiveFrom(t);
                return;
            }
            if (archiveIndex + 1 < recSegments.size() && t + 100 >= recSegments[archiveIndex + 1].first) {
                playLiveFrom(recSegments[archiveIndex + 1].first);
                return;
            }
        }
        timeline->setRange(int(oldest / 1000), int(last / 1000));
        auto delay = std::max<qint64>(0, last - streamStart - pos);
        if (!timeline->isSliderDown())
            timeline->setValue(std::min<qint64>(last, streamStart + pos) / 1000);
        const bool canCatchUp = delay > liveCatchUp::bufferMs(hls);
        double speed = 1.0;
        if (manualCatchUp) {
            if (canCatchUp)
                speed = 1.5;
            else {
                manualCatchUp = false;
                userShift = false;
            }
        } else if (followingLive() && !bothRoutesStalled) {
            speed = liveCatchUp::automaticSpeed(delay, liveSpeed, hls);
        }
        setLiveSpeed(speed);
        catchUpButton->setEnabled(playing && online && hasSource && !bothRoutesStalled && !manualCatchUp && canCatchUp);
        clock->setText(clockText((last - oldest) / 1000));
        if (speed > 1.0)
            edge->setText(QString("%1× 追实时").arg(speed));
        else
            edge->setText(canCatchUp && delay >= liveCatchUp::startMs ? "−" + clockText(delay / 1000) : "实时");
        edge->setToolTip(delay > 8000 ? "追帧至实时 · 跳到最新关键帧" : "回到实时");
        const int h = incomingPixels.height(), frameRate = qRound(fps);
        if (qn)
            quality->setText(QString("%1 · %2%3")
                                 .arg(qn)
                                 .arg(h > 0 ? QString::number(h) + "p" : plan.codec)
                                 .arg(frameRate > 0 ? QString::number(frameRate) : QString()));
        const auto resolution = incomingPixels.isEmpty() ? QString() :
            QString(" · %1×%2").arg(incomingPixels.width()).arg(h);
        auto tip = QString("%1%2 · %3 · %4 Mbps")
                       .arg(plan.codec, resolution, hls ? "HLS" : "HTTP-FLV").arg(rate, 0, 'f', 2);
        if (!routeStatus.isEmpty()) {
            tip += " · " + routeStatus;
            if (lastRouteSwitch.isValid())
                tip += "\n上次自动切线 " + lastRouteSwitch.toString("HH:mm:ss");
            if (lastJointStall.isValid())
                tip += "\n上次双线停帧 " + lastJointStall.toString("HH:mm:ss");
        }
        quality->setToolTip(tip);
        if (qn && playing && !userShift && qualityAge.isValid() && qualityAge.elapsed() > 2500 && h > 0 &&
            frameRate > 0)
            measured[qn] =
                QString("%1 %2p%3 · %4 Mbps").arg(plan.codec).arg(h).arg(frameRate).arg(rate, 0, 'f', 2);
        quality->setEnabled(online && !plan.qualities.isEmpty());
        recBtn->setEnabled(rec || (hasSource && online));
        timeline->setEnabled(qn != 0);
        recBtn->setText(rec ? QString("%1%2 · %3 MB")
                                  .arg(recordGrace.isActive() ? recordingState() + " · " : QString(),
                                       clockText(rec->duration / 1000))
                                  .arg(rec->bytes.load() / (1024. * 1024), 0, 'f', 1)
                            : "录制");
        if (recBtn->property("recording").toBool() != (rec != nullptr)) {
            recBtn->setProperty("recording", rec != nullptr);
            recBtn->setIcon(icon(rec ? Icon::Stop : Icon::Record, rec ? ink::Color(0xffffff) : ink::coral));
            recBtn->setAccessibleName(rec ? "停止录制" : "开始录制");
            recBtn->setToolTip(rec ? "停止录制" : "开始录制，包含现有回看缓存");
            recBtn->style()->unpolish(recBtn);
            recBtn->style()->polish(recBtn);
            recBtn->update();
        }
    }
    const bool paused = !playing || player->paused();
    playBtn->setEnabled(playing);
    if (playBtn->property("paused").toBool() != paused) {
        playBtn->setProperty("paused", paused);
        setButtonIcon(playBtn, paused ? Icon::Play : Icon::Pause, paused ? "播放 · 空格" : "暂停 · 空格", ink::navy);
    }
    if (fullButton->property("full").toBool() != window()->isFullScreen())
        updateViewButtons();
    status->setVisible(!status->text().isEmpty());
}
