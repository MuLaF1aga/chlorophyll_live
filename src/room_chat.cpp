#include "ui.h"
#include "theme.h"
#include "auto_danmaku_dialog.h"
#include "room_medals.h"

void Room::setupSearch(QVBoxLayout *chatCol, QHBoxLayout *filters, QButtonGroup *group) {
    historyRetry = button("近期弹幕暂不可用 · 重试");
    historyRetry->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    chatCol->addWidget(historyRetry);
    historyRetry->hide();
    connect(historyRetry, &QPushButton::clicked, view, [this] { requestHistory(true); });
    searchPanel = new ChatSearchPanel(liveChat, side);
    chatCol->addWidget(searchPanel, 1);
    auto search = iconButton(Icon::Search, "搜索弹幕 (Ctrl+F)");
    search->setObjectName("chatSearch");
    search->setFocusPolicy(Qt::StrongFocus);
    filters->addWidget(search);
    connect(search, &QPushButton::clicked, searchPanel, &ChatSearchPanel::open);
    struct Position { int key = -1, y = 0; };
    auto position = [this] {
        auto index = list->indexAt({0, 0});
        return Position{liveChat->keyAtRow(index.row()), list->visualRect(index).top()};
    };
    auto restore = [this](Position p) {
        auto row = liveChat->rowForKey(p.key);
        if (row >= 0) {
            list->scrollTo(model->index(row, 0), QAbstractItemView::PositionAtTop);
            auto *bar = list->verticalScrollBar();
            bar->setValue(bar->value() - p.y);
        }
    };
    auto anchor = std::make_shared<Position>();
    connect(liveChat, &ChatModel::prefixChanging, view, [=] { *anchor = position(); });
    connect(liveChat, &ChatModel::prefixChanged, view, [=, this] {
        if (follow)
            list->scrollToBottom();
        else
            restore(*anchor);
        if (model->rowCount() && chatError.isEmpty())
            dmState->hide();
    });
    struct SearchState { Position anchor; bool follow = true; int mode = 0; int selectedKey = -1; };
    auto before = std::make_shared<SearchState>();
    connect(searchPanel, &ChatSearchPanel::opened, view, [=, this] {
        *before = {position(), follow, group->checkedId()};
    });
    connect(searchPanel, &ChatSearchPanel::closed, view, [=, this](bool selected) {
        const auto current = position();
        const int selectedFilter = group->checkedId();
        group->button(before->mode)->setChecked(true);
        liveChat->filter(before->mode, shell->store.settings["hideChatStickers"].toBool());
        if (selected && liveChat->rowForKey(before->selectedKey) < 0) {
            group->button(selectedFilter)->setChecked(true);
            liveChat->filter(selectedFilter, shell->store.settings["hideChatStickers"].toBool());
        }
        follow = !selected && before->follow;
        if (follow) {
            unseen = 0;
            unread->hide();
            list->scrollToBottom();
        } else {
            restore(selected ? current : before->anchor);
            if (selected && liveChat->rowForKey(before->selectedKey) >= 0)
                list->scrollTo(liveChat->index(liveChat->rowForKey(before->selectedKey)), QAbstractItemView::PositionAtCenter);
            unread->setText(unseen ? QString("有 %1 条新弹幕").arg(unseen) : QStringLiteral("回到最新"));
            unread->setVisible(selected || unseen);
        }
        list->setFocus();
    });
    connect(searchPanel, &ChatSearchPanel::resultsVisible, view, [this, search](bool visible) {
        list->setVisible(!visible);
        const bool back = searchPanel->active() && !visible;
        setButtonIcon(search, back ? Icon::Left : Icon::Search, back ? "返回搜索结果" : "搜索弹幕 (Ctrl+F)",
                      visible || back ? ink::accent : ink::text);
        unread->setVisible(!visible && unseen > 0);
    });
    connect(searchPanel, &ChatSearchPanel::showContext, view, [this, before](int key) {
        before->selectedKey = key;
        follow = false;
        list->scrollTo(liveChat->index(liveChat->rowForKey(key)), QAbstractItemView::PositionAtCenter);
        list->setFocus();
        unread->setText(unseen ? QString("有 %1 条新弹幕").arg(unseen) : QStringLiteral("回到最新"));
        unread->show();
    });
}

void Room::setupComposer(QVBoxLayout *chatCol) {
    autoStop = new AutoDanmakuStopButton;
    autoStop->hide();
    chatCol->addWidget(autoStop);
    connect(autoStop, &QPushButton::clicked, view, [this] {
        if (autoDialog)
            autoDialog->stop();
    });
    sendHint = label({});
    sendHint->setTextFormat(Qt::PlainText);
    sendHint->setWordWrap(true);
    sendHint->hide();
    chatCol->addWidget(sendHint);
    pendingButton = button({}, "取消待发表情，恢复文字草稿");
    pendingButton->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    pendingButton->setObjectName("pendingEmote");
    class CancelMark final : public QWidget {
        void paintEvent(QPaintEvent *) override {
            QPainter p(this);
            paintIcon(p, Icon::Close, rect(), ink::muted.get());
        }
    };
    auto cancel = new CancelMark;
    cancel->setAttribute(Qt::WA_TransparentForMouseEvents);
    cancel->setFixedSize(16, 16);
    auto pendingRow = new QHBoxLayout(pendingButton);
    pendingRow->setContentsMargins(6, 0, 6, 0);
    pendingRow->addWidget(cancel, 0, Qt::AlignRight | Qt::AlignVCenter);
    pendingButton->hide();
    chatCol->addWidget(pendingButton);
    connect(pendingButton, &QPushButton::clicked, view, [this] { clearPendingEmote(); updateComposer(); });
    composerBox = new QWidget;
    // Mouse clicks on action buttons leave the editor. Tab still focuses the buttons themselves.
    composerBox->setFocusPolicy(Qt::ClickFocus);
    composer = new QGridLayout(composerBox);
    composer->setContentsMargins(0, 0, 0, 0);
    composer->setSpacing(4);
    chatCol->addWidget(composerBox);
    medal = compactButton(std::nullopt, "粉丝牌", "选择粉丝牌");
    medal->setObjectName("fanMedal");
    medal->setMinimumWidth(48);
    medal->setMaximumWidth(85);
    // Apply the chat panel's padding before measuring the shared control height.
    entry = new QLineEdit(composerBox);
    entry->setObjectName("chatEntry");
    entry->setMinimumWidth(30);
    entry->setPlaceholderText("发条弹幕…");
    const int controlHeight = entry->sizeHint().height();
    constexpr int iconSize = 24;
    medal->setFixedHeight(controlHeight);
    sendBtn = button("发送");
    sendBtn->setObjectName("send");
    sendBtn->setFixedHeight(controlHeight);
    emoteButton = iconButton(Icon::Smile, "房间表情", controlHeight, iconSize);
    emoteButton->setObjectName("emotes");
    autoButton = iconButton(Icon::AutoDanmaku, "自动弹幕 · 独轮车 / 说书人", controlHeight, iconSize);
    autoButton->setObjectName("autoDanmaku");
    autoButton->setAccessibleName("自动弹幕");
    if (anonymous || !liveChat)
        autoButton->hide();
    connect(autoButton, &QPushButton::clicked, view, [this] { openAutoDanmaku(); });
    emoteButton->setAccessibleName("房间表情");
    emoteButton->setEnabled(!anonymous);
    if (anonymous)
        emoteButton->setToolTip("匿名观看期间无法发送");
    layoutComposer();
    if (liveChat) {
        composerBox->installEventFilter(this);
        if (!anonymous)
            new RoomMedals(this, side, medal, composerBox);
        emotePanel = new RoomEmotes(api, side, emoteButton, composerBox);
        connect(emoteButton, &QPushButton::clicked, view, [this] { emotePanel->toggle(id, online); });
        connect(emotePanel, &RoomEmotes::loginRequested, view, [this] { showAuth(shell); });
        connect(emotePanel, &RoomEmotes::chosen, view, [this](RoomEmote e) {
            if (posting || !online || anonymous || api.cookie.isEmpty() || !e.available())
                return;
            clearPendingEmote();
            if (e.inlineText) {
                entry->insert(e.value);
                entry->setFocus();
            } else {
                pendingEmote = e;
                pendingButton->setText(e.name);
                pendingButton->setAccessibleName("待发：" + e.name + "，取消");
                pendingButton->show();
                if (!e.image.isEmpty())
                    api.image(view, e.image, {80, 38}, [this, e](QImage image) {
                        if (pendingEmote.value == e.value && !image.isNull())
                            pendingButton->setIcon(QPixmap::fromImage(image));
                    }, Qt::KeepAspectRatio);
                entry->setReadOnly(true);
                sendBtn->setFocus();
            }
            updateComposer();
        });
    }
    connect(entry, &QLineEdit::textChanged, view, [this] {
        if (!feedback.blocked)
            feedback.error.clear();
        updateComposer();
    });
    connect(entry, &QLineEdit::returnPressed, view, [this] {
        if (pendingEmote.value.isEmpty())
            send();
    });
    connect(sendBtn, &QPushButton::clicked, this, &Room::send);
    if (!file.isEmpty()) {
        composerBox->hide();
        entry->hide();
        sendBtn->hide();
        medal->hide();
    }
}

void Room::layoutComposer() {
    narrowComposer = composerBox->width() < composerBreakpoint;
    for (auto *w : QList<QWidget *>{medal, emoteButton, autoButton, entry, sendBtn})
        composer->removeWidget(w);
    if (narrowComposer) {
        composer->addWidget(entry, 0, 0, 1, 5);
        composer->addWidget(medal, 1, 0);
        composer->addWidget(emoteButton, 1, 1);
        composer->addWidget(autoButton, 1, 2);
        composer->addWidget(sendBtn, 1, 4);
    } else {
        composer->addWidget(medal, 0, 0);
        composer->addWidget(emoteButton, 0, 1);
        composer->addWidget(autoButton, 0, 2);
        composer->addWidget(entry, 0, 3);
        composer->addWidget(sendBtn, 0, 4);
    }
    composer->setColumnStretch(3, 1);
    updateComposer();
}
void Room::openAutoDanmaku() {
    if (!view || !liveChat || anonymous || silent)
        return;
    // The library and its progress are shared by every window. Keep one editor and target at a time.
    for (auto other : shell->rooms) {
        auto panel = other->autoDialog.data();
        if (other != this && panel && (panel->isVisible() || panel->busy())) {
            notice(panel->busy() ? "请先停止房间 " + other->id + " 的自动弹幕"
                                 : "请先关闭房间 " + other->id + " 的自动弹幕窗口");
            panel->openLibrary();
            return;
        }
    }
    if (!autoDialog)
        autoDialog = new AutoDanmakuDialog(this);
    autoDialog->openLibrary();
}
void Room::stopAutoDanmaku() {
    if (autoDialog)
        autoDialog->invalidate();
}
void Room::clearPendingEmote() {
    pendingEmote = {};
    if (view && pendingButton) {
        pendingButton->hide();
        pendingButton->setIcon({});
        entry->setReadOnly(false);
    }
}
void Room::resetChatSession() {
    stopAutoDanmaku();
    danmakuHistory = scHistory = {};
    ++accountRevision;
    danmakuLimit = defaultDanmakuLimit;
    posting = false;
    feedback = {};
    if (!view || !liveChat)
        return;
    while (!batch.isEmpty())
        messages();
    searchPanel->closeSearch();
    emotePanel->invalidate();
    clearPendingEmote();
    liveChat->beginSession(api.cookie.isEmpty() ? 0 : api.uid.toLongLong());
    follow = true;
    unseen = 0;
    unread->hide();
    historyRetry->hide();
    updateComposer();
}
void Room::updateHistoryRetry() {
    const bool dmFailed = danmakuHistory.state == HistoryRequest::Failed;
    const bool scFailed = scHistory.state == HistoryRequest::Failed;
    if (dmFailed && scFailed)
        historyRetry->setText("近期弹幕和醒目留言暂不可用 · 重试");
    else if (scFailed)
        historyRetry->setText("醒目留言暂不可用 · 重试");
    else
        historyRetry->setText("近期弹幕暂不可用 · 重试");
    historyRetry->setVisible(dmFailed || scFailed);
}
void Room::requestHistory(bool retry) {
    if (!wire || !liveChat || silent || resumeSilently || side->isHidden())
        return;
    auto fetch = [this, retry](HistoryRequest &request, QString path, QString roomParam, auto parse) {
        if (request.state != HistoryRequest::Idle && !(retry && request.state == HistoryRequest::Failed))
            return;
        request = {HistoryRequest::Loading, ++historyGeneration};
        auto finish = [this, &request, generation = request.generation, parse](QJsonObject j, QString error) {
            if (request.generation != generation || request.state != HistoryRequest::Loading)
                return;
            request.state = error.isEmpty() ? HistoryRequest::Loaded : HistoryRequest::Failed;
            if (error.isEmpty())
                liveChat->addHistory(parse(j["data"].toObject()), batch.value(0));
            updateHistoryRetry();
        };
        QTimer::singleShot(10000, view, [finish] { finish({}, QStringLiteral("请求超时")); });
        api.get(view, Api::live(path), QUrlQuery({{roomParam, chatRoom}}), finish);
    };
    fetch(danmakuHistory, "/xlive/web-room/v1/dM/gethistory", "roomid", recentChatMessages);
    if (online)
        fetch(scHistory, "/av/v1/SuperChat/getMessageList", "room_id", activeSuperChatMessages);
    updateHistoryRetry();
}
bool Room::closeChatSearch() {
    if (!view || !searchPanel || !searchPanel->active())
        return false;
    searchPanel->closeSearch();
    return true;
}
void Room::openChatSearch() {
    if (searchPanel && view) {
        if (side->isHidden())
            toggleChat();
        searchPanel->open();
    }
}

void Room::send() {
    if (anonymous)
        return;
    if (api.cookie.isEmpty()) {
        showAuth(shell);
        return;
    }
    updateComposer();
    if (!sendBtn->isEnabled())
        return;
    const bool sticker = pendingEmote.available();
    auto msg = sticker ? pendingEmote.value : entry->text().trimmed();
    if (msg.isEmpty())
        return;
    // Focus on the user's action so a later reply cannot undo a click outside the composer.
    entry->setFocus();
    postChat(msg, sticker);
}
void Room::postChat(QString msg, bool sticker, std::stop_token cancel) {
    auto csrf = cookieField(api.cookie, "bili_jct");
    if (csrf.isEmpty()) {
        feedback.error = "发送需要含 bili_jct 的登录凭据";
        if (cancel.stop_possible() && autoDialog)
            autoDialog->acknowledge(cancel, false, feedback.error);
        updateComposer();
        return;
    }
    QUrlQuery q({{"msg", QString::fromLatin1(QUrl::toPercentEncoding(msg))},
                 {"roomid", id},
                 {"rnd", QString::number(QDateTime::currentSecsSinceEpoch())},
                 {"fontsize", "25"},
                 {"color", "16777215"},
                 {"mode", "1"},
                 {"bubble", "0"},
                 {"csrf", csrf},
                 {"csrf_token", csrf}});
    if (sticker)
        q.addQueryItem("dm_type", "1");
    static const auto timeoutHint = QStringLiteral("发送超时，请确认是否已发出");
    const QDeadlineTimer deadline(1000, Qt::PreciseTimer);
    posting = true;
    feedback.error.clear();
    updateComposer();
    // Both callbacks run on the UI thread. A late reply must not finish a newer send.
    auto finish = [this, msg, sticker, deadline, cancel, revision = accountRevision,
                   done = std::make_shared<bool>(false)](QJsonObject j, QString e) {
        if (revision != accountRevision || std::exchange(*done, true))
            return;
        posting = false;
        const bool automatic = cancel.stop_possible();
        bool ok = false;
        if (deadline.hasExpired()) {
            feedback.error = timeoutHint;
        } else {
            ok = feedback.apply(j, e, QDateTime::currentMSecsSinceEpoch());
        }
        if (automatic) {
            if (cancel.stop_requested() && !feedback.blocked)
                feedback.error.clear();
            if (autoDialog)
                autoDialog->acknowledge(cancel, ok, feedback.retryAt ? QStringLiteral("发送太快") : feedback.error);
        } else if (ok) {
            if (sticker)
                clearPendingEmote();
            else if (entry->text().trimmed() == msg)
                entry->clear();
        } else if (sticker && (feedback.error.contains("权限") || feedback.error.contains("解锁") ||
                               feedback.error.contains("粉丝") || feedback.error.contains("表情") ||
                               j["code"].toInt() == -403)) {
            api.clearRoomEmotes(id);
            pendingEmote.reason = "正在刷新表情权限";
            api.roomEmotes(view, id, [this, msg, revision](QJsonObject reply, QString) {
                if (revision != accountRevision || pendingEmote.value != msg)
                    return;
                pendingEmote.reason = "暂不可用";
                for (const auto &pkg : reply["data"].toObject()["data"].toArray())
                    for (const auto &item : pkg.toObject()["emoticons"].toArray()) {
                        auto e = RoomEmote::parse(pkg.toObject(), item.toObject());
                        if (e.value == msg && e.packageId == pendingEmote.packageId &&
                            e.packageType == pendingEmote.packageType)
                            pendingEmote.reason = e.reason;
                    }
                updateComposer();
            });
        }
        updateComposer();
        if (!automatic && autoDialog)
            autoDialog->manualSendFinished();
    };
    // A Windows timer can wake just before hasExpired() flips. Keep the timeout hint in either case.
    QTimer::singleShot(deadline.remainingTimeAsDuration(), Qt::PreciseTimer, view, [finish] { finish({}, timeoutHint); });
    api.post(view, Api::live("/msg/send"), q, std::move(finish), deadline, cancel);
}
void Room::updateComposer() {
    if (!view || !file.isEmpty())
        return;
    if (anonymous) {
        sendHint->hide();
        sendBtn->setText("发送");
        sendBtn->setEnabled(false);
        return;
    }
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (feedback.blocked && feedback.unblockAt && feedback.unblockAt <= now) {
        feedback.blocked = false;
        feedback.unblockAt = 0;
        feedback.error.clear();
    }
    if (feedback.retryAt <= now)
        feedback.retryAt = 0;
    const bool guest = api.cookie.isEmpty();
    if (narrowComposer) {
        if (!sendBtn->icon().isNull())
            sendBtn->setIcon({});
    } else if (sendBtn->icon().isNull() || sendBtn->property("login").toBool() != guest) {
        sendBtn->setProperty("login", guest);
        sendBtn->setIcon(icon(guest ? Icon::Account : Icon::Send, ink::navy));
    }
    const auto count = pendingEmote.value.isEmpty() ? danmakuLength(entry->text().trimmed())
                                                    : int(pendingEmote.available());
    pendingButton->setEnabled(!posting);
    emoteButton->setEnabled(!posting);
    const auto seconds = (feedback.retryAt - now + 999) / 1000;
    QString hint = feedback.error;
    if (feedback.blocked) {
        if (hint.isEmpty())
            hint = "你已被本房禁言";
        if (feedback.unblockAt)
            hint += " · 解封 " + QDateTime::fromMSecsSinceEpoch(feedback.unblockAt).toString("MM-dd HH:mm:ss");
    } else if (feedback.retryAt) {
        hint = QString("发送太快，请 %1 秒后再试").arg(seconds);
    } else if (count > danmakuLimit) {
        hint = QString("弹幕长度 %1 / %2，已超过上限").arg(count).arg(danmakuLimit);
    }
    setLabelTone(sendHint, feedback.retryAt ? "warning" : "error");
    sendHint->setText(hint);
    sendHint->setVisible(!guest && !hint.isEmpty());
    sendBtn->setText(guest ? QStringLiteral("去登录") : feedback.retryAt ? QString("%1 秒").arg(seconds)
                        : posting ? QStringLiteral("发送中") : QStringLiteral("发送"));
    const bool validLength = count > 0 && count <= danmakuLimit;
    sendBtn->setEnabled(guest || (!posting && !feedback.blocked && !feedback.retryAt && validLength));
    if (autoDialog && (autoDialog->isVisible() || autoDialog->busy()))
        autoDialog->updateState();
}
