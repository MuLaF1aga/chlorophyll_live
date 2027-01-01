#include "auto_danmaku_dialog.h"
#include "story_import.h"
#include "theme.h"
#include "ui.h"

AutoDanmakuStopButton::AutoDanmakuStopButton() {
    setObjectName("autoDanmakuStop");
    setIcon(::icon(Icon::Stop, ink::coral));
    setCursor(Qt::PointingHandCursor);
    setToolTip("停止自动弹幕，描边走满一圈时发送下一条");
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    frame.setSingleShot(true);
    connect(&frame, &QTimer::timeout, this, [this] { update(); });
}

void AutoDanmakuStopButton::setCountdown(QTimer *timer) {
    if (countdown == timer)
        return;
    countdown = timer;
    frame.stop();
    update();
}

void AutoDanmakuStopButton::paintEvent(QPaintEvent *event) {
    QPushButton::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath track;
    track.addRoundedRect(QRectF(rect()).adjusted(3, 3, -3, -3), 4, 4);
    const auto length = track.length();
    if (length <= 0)
        return;

    // Sample the actual send timer. Hidden buttons need no frames, and a pending POST holds a full lap.
    const int remaining = countdown ? countdown->remainingTime() : 0;
    const qreal fraction = remaining > 0 ? std::clamp(1. - qreal(remaining) / countdown->interval(), 0., 1.) : 1.;
    if (fraction < 1.) {
        p.setPen(QPen(ink::track.get(), 1.5));
        p.drawPath(track);
        if (!frame.isActive())
            frame.start(std::clamp(int(countdown->interval() / (2 * length * devicePixelRatioF())), 16, 1000));
    }

    QLinearGradient gradient(0, 0, width(), 0);
    gradient.setColorAt(0, ink::focus.get());
    gradient.setColorAt(1, ink::Color{0x6755ce, 0xb3a3ff}.get());
    QPen stroke(gradient, 2.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    if (fraction < 1.)
        stroke.setDashPattern({length * fraction / stroke.widthF(), length / stroke.widthF()});
    p.setPen(stroke);
    p.drawPath(track);
    if (fraction < 1.) {
        const auto tip = track.pointAtPercent(track.percentAtLength(length * fraction));
        p.setPen(QPen(gradient, 1.75));
        p.setBrush(Qt::white);
        p.drawEllipse(tip, 2., 2.);
    }
}

AutoDanmakuDialog::AutoDanmakuDialog(Room *owner)
    : QDialog(owner->view), room(owner), store(owner->shell->store) {
    setObjectName("autoDanmakuDialog");
    setWindowTitle("自动弹幕");
    resize(730, 350);
    auto root = new QVBoxLayout(this);
    root->setContentsMargins(20, 16, 20, 18);
    root->setSpacing(10);
    auto modeRow = new QHBoxLayout;
    modes = new QTabBar;
    modes->setObjectName("autoModes");
    modes->setDrawBase(false);
    modes->addTab(icon(Icon::Refresh), "独轮车");
    modes->addTab(icon(Icon::Library), "说书人");
    modeRow->addWidget(modes);
    modeRow->addStretch();
    roomInfo = label({}, "muted");
    modeRow->addWidget(roomInfo);
    root->addLayout(modeRow);
    auto columns = new QHBoxLayout;
    columns->setSpacing(14);
    root->addLayout(columns, 1);
    auto left = new QVBoxLayout;
    columns->addLayout(left, 1);
    left->addWidget(label("内容库", "section"));
    list = new QListWidget;
    list->setObjectName("autoLibrary");
    list->setStyleSheet("QListWidget::item { padding: 9px; border-radius: 6px; }");
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setTextElideMode(Qt::ElideRight);
    left->addWidget(list, 1);
    auto actions = new QHBoxLayout;
    create = button("新建");
    create->setIcon(icon(Icon::Add));
    remove = button("删除");
    remove->setIcon(icon(Icon::Trash));
    actions->addWidget(create);
    actions->addWidget(remove);
    left->addLayout(actions);

    auto editor = new QWidget;
    editor->setObjectName("settingsPage");
    columns->addWidget(editor, 2);
    auto right = new QVBoxLayout(editor);
    right->setContentsMargins(16, 12, 16, 14);
    right->setSpacing(9);
    repeat = new QLineEdit;
    repeat->setObjectName("repeatText");
    repeat->setPlaceholderText("输入要重复发送的一条弹幕");
    repeat->setAccessibleName("独轮车弹幕");
    right->addWidget(repeat);
    storyEditor = new QWidget;
    auto story = new QVBoxLayout(storyEditor);
    story->setContentsMargins(0, 0, 0, 0);
    title = new QLineEdit;
    title->setObjectName("storyTitle");
    title->setPlaceholderText("文章标题，仅在内容库显示");
    title->setAccessibleName("文章标题");
    auto titleRow = new QHBoxLayout;
    titleRow->addWidget(title, 1);
    importButton = button("导入", "从 TXT、Markdown 或 DOCX 文件新建文章");
    importButton->setObjectName("storyImport");
    importButton->setIcon(icon(Icon::Import));
    importButton->setIconSize({18, 18});
    titleRow->addWidget(importButton);
    story->addLayout(titleRow);
    auto format = new QHBoxLayout;
    split = comboBox();
    split->setObjectName("storySplit");
    split->setAccessibleName("发送方式");
    split->addItems({"按行发送", "按字数切分"});
    format->addWidget(split, 1);
    format->addWidget(label("每条上限"));
    chars = spinBox();
    chars->setObjectName("storyChars");
    chars->setAccessibleName("每条长度上限");
    chars->setMinimum(1);
    const auto rule = QStringLiteral("半角英文字母、数字、标点和空格计 1，汉字和全角标点计 2，😀 计 4");
    chars->setToolTip(rule);
    roomInfo->setToolTip(rule);
    format->addWidget(chars);
    story->addLayout(format);
    body = new QPlainTextEdit;
    body->setObjectName("storyBody");
    body->setAccessibleName("文章正文");
    body->setTabChangesFocus(true);
    story->addWidget(body, 1);
    right->addWidget(storyEditor, 1);
    summary = label({});
    summary->setWordWrap(true);
    summary->setObjectName("autoSummary");
    right->addWidget(summary);
    preview = label({}, "muted");
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    preview->setMinimumHeight(24);
    right->addWidget(preview);
    right->addStretch();
    auto options = new QHBoxLayout;
    options->addWidget(label("发送间隔"));
    seconds = spinBox();
    seconds->setObjectName("autoSeconds");
    seconds->setAccessibleName("发送间隔");
    seconds->setRange(1, 3600);
    seconds->setSuffix(" 秒");
    options->addWidget(seconds);
    options->addStretch();
    progress = button("调整进度", "核对最后一条或从头开始");
    progress->setIcon(icon(Icon::History));
    options->addWidget(progress);
    save = button("保存");
    save->setIcon(icon(Icon::Check));
    options->addWidget(save);
    right->addLayout(options);

    auto bottom = new QHBoxLayout;
    state = label({});
    state->setObjectName("autoState");
    state->setWordWrap(true);
    state->setMinimumHeight(44);
    bottom->addWidget(state, 1);
    start = button("开启", "立即发送第一条或从上次进度继续", true);
    start->setIcon(icon(Icon::Play, ink::navy));
    stopButton = button("停止", "停止自动弹幕，保留发送进度");
    stopButton->setIcon(icon(Icon::Stop, ink::coral));
    bottom->addWidget(start);
    bottom->addWidget(stopButton);
    root->addLayout(bottom);
    for (auto b : findChildren<QPushButton *>())
        b->setAutoDefault(false);

    connect(modes, &QTabBar::currentChanged, this, [this](int tab) {
        if (loading || tab == mode)
            return;
        if (busy() || !discardChanges()) {
            QSignalBlocker block(modes);
            modes->setCurrentIndex(mode);
            return;
        }
        loadLibrary(tab);
    });
    connect(list, &QListWidget::currentRowChanged, this, [this](int index) {
        if (loading || index == row)
            return;
        if (busy() || !discardChanges()) {
            QSignalBlocker block(list);
            list->setCurrentRow(row);
            return;
        }
        select(index);
    });
    connect(create, &QPushButton::clicked, this, [this] {
        if (discardChanges()) {
            select(-1);
            (mode ? title : repeat)->setFocus();
        }
    });
    connect(importButton, &QPushButton::clicked, this, &AutoDanmakuDialog::importStory);
    connect(remove, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, "删除内容", mode ? "删除这篇文章及其进度？" : "删除这条弹幕？",
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        if (selected.remove(store))
            loadLibrary(mode);
        else
            state->setText("删除失败，请检查数据目录");
    });
    connect(progress, &QPushButton::clicked, this, [this] {
        bool accepted = false;
        const int count = QInputDialog::getInt(this, "调整进度",
            QString("已发送条数（共 %1 条，填 0 从头开始）").arg(messages.size()),
            selected.sent, 0, int(messages.size()), 1, &accepted);
        if (!accepted || count == selected.sent)
            return;
        if (selected.setProgress(store, count))
            loadLibrary(mode, selected.id);
        else
            state->setText("调整进度失败，请检查数据目录");
    });
    for (auto field : {repeat, title})
        connect(field, &QLineEdit::textChanged, this, &AutoDanmakuDialog::validate);
    connect(body, &QPlainTextEdit::textChanged, this, &AutoDanmakuDialog::validate);
    connect(split, &QComboBox::currentIndexChanged, this, &AutoDanmakuDialog::validate);
    for (auto field : {seconds, chars})
        connect(field, &QSpinBox::valueChanged, this, &AutoDanmakuDialog::validate);
    connect(save, &QPushButton::clicked, this, &AutoDanmakuDialog::saveItem);
    connect(start, &QPushButton::clicked, this, &AutoDanmakuDialog::begin);
    connect(stopButton, &QPushButton::clicked, this, [this] { stop(); });
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    connect(&timer, &QTimer::timeout, this, &AutoDanmakuDialog::sendNext);
    connect(&room->tick, &QTimer::timeout, this, [this] {
        if (isVisible() && running && timer.isActive())
            showRunningState();
    });
}

void AutoDanmakuDialog::openLibrary() {
    if (!isVisible() && !busy())
        loadLibrary(mode, selected.id);
    showNormal();
    raise();
    activateWindow();
    updateState();
}

void AutoDanmakuDialog::loadLibrary(int tab, qint64 id) {
    loading = true;
    const bool switching = mode != tab;
    mode = tab;
    modes->setCurrentIndex(tab);
    library = DanmakuItem::library(store, mode != 0);
    list->clear();
    int index = library.isEmpty() ? -1 : 0;
    for (const auto &item : std::as_const(library)) {
        const auto name = item.story() ? item.title : item.body;
        auto line = new QListWidgetItem(name, list);
        line->setToolTip(name.toHtmlEscaped());
        if (id == item.id)
            index = list->count() - 1;
    }
    select(index);
    if (switching) {
        layout()->activate();
        resize(width(), std::min(mode ? 550 : 350, screen()->availableGeometry().height() - 60));
    }
}

void AutoDanmakuDialog::select(int index) {
    loading = true;
    row = index;
    list->setCurrentRow(row);
    selected = library.value(row);
    if (row < 0)
        selected.mode = mode ? DanmakuItem::Lines : DanmakuItem::Repeat;
    repeat->setVisible(!mode);
    storyEditor->setVisible(mode);
    progress->setVisible(mode);
    title->setText(selected.title);
    repeat->setText(mode ? QString() : selected.body);
    split->setCurrentIndex(int(selected.mode == DanmakuItem::Split || selected.mode == DanmakuItem::LegacySplit));
    syncLimit();
    body->setPlainText(mode ? selected.body : QString());
    seconds->setValue(selected.seconds);
    loading = false;
    // Compare sent text before changing either the room budget or the splitting algorithm.
    const bool checkOldSplit = selected.sent > 0 && needsReview();
    if (checkOldSplit)
        original = selected.messages(error);
    validate();
    if (!checkOldSplit)
        original = messages;
    // An older line may now be over budget. Its text still identifies the saved checkpoint.
    if (selected.mode == DanmakuItem::Lines && selected.sent > 0 && original.isEmpty()) {
        const auto text = body->toPlainText();
        for (auto line : QStringTokenizer{text, QChar('\n')}) {
            if (!line.trimmed().isEmpty())
                original.append(line.trimmed().toString());
            if (original.size() == selected.sent)
                break;
        }
    }
}

bool AutoDanmakuDialog::needsReview() const {
    return mode && (selected.chars > limit || selected.mode == DanmakuItem::LegacySplit);
}

void AutoDanmakuDialog::syncLimit() {
    const QSignalBlocker guard(chars);
    const bool useDefault = loading || chars->value() == std::min(selected.chars, limit);
    limit = room->danmakuLimit;
    if (row < 0)
        selected.chars = limit;
    chars->setMaximum(limit);
    if (useDefault)
        chars->setValue(selected.chars);
}

bool AutoDanmakuDialog::discardChanges() {
    if (needsReview()) {
        auto initial = selected;
        initial.chars = std::min(initial.chars, limit);
        if (initial.mode == DanmakuItem::LegacySplit)
            initial.mode = DanmakuItem::Split;
        initial.sent = edited.sent;
        if (edited == initial)
            return true;
    }
    return !dirty || QMessageBox::question(this, "尚未保存", "放弃本次编辑？",
                                           QMessageBox::Discard | QMessageBox::Cancel,
                                           QMessageBox::Cancel) == QMessageBox::Discard;
}

void AutoDanmakuDialog::importStory() {
    QPointer<AutoDanmakuDialog> guard(this);
    const auto path = QFileDialog::getOpenFileName(this, "导入说书人文章", {},
        "支持的文档 (*.txt *.md *.markdown *.docx);;文本文件 (*.txt);;Markdown (*.md *.markdown);;Word 文档 (*.docx)");
    if (!guard || path.isEmpty())
        return;
    QString failure;
    const auto text = readStoryFile(path, failure);
    if (!failure.isEmpty()) {
        status = "导入失败，" + failure;
        updateState();
        return;
    }
    if (!discardChanges() || !guard)
        return;

    // Start a fresh draft so saving never replaces the selected story or its checkpoint.
    select(-1);
    title->setText(QFileInfo(path).completeBaseName());
    body->setPlainText(text);
    if (messages.isEmpty())
        split->setCurrentIndex(1);
    status = split->currentIndex() ? "有行超过长度上限，已按字数切分。请核对后保存" : "已导入新文章，请核对后保存";
    body->setFocus();
    updateState();
}

void AutoDanmakuDialog::saveItem() {
    if (busy() || !error.isEmpty())
        return;
    if (!edited.save(store)) {
        state->setText("保存失败，请检查数据目录");
        return;
    }
    loadLibrary(mode, edited.id);
}

void AutoDanmakuDialog::validate() {
    if (loading)
        return;
    status.clear();
    edited = selected;
    edited.title = mode ? title->text().trimmed() : QString();
    edited.body = mode ? body->toPlainText() : repeat->text().trimmed();
    edited.seconds = seconds->value();
    if (mode) {
        edited.mode = split->currentIndex() ? DanmakuItem::Split : DanmakuItem::Lines;
        edited.chars = chars->value();
    }
    dirty = edited != selected;
    if (!mode)
        edited.chars = limit;
    messages = edited.messages(error);
    // Keep the checkpoint for edits to unsent text. Never silently skip a changed prefix.
    if (mode && dirty && selected.sent > 0 &&
        (selected.sent > original.size() || selected.sent > messages.size() ||
         !std::equal(original.cbegin(), original.cbegin() + selected.sent, messages.cbegin())))
        edited.sent = 0;
    if (mode && error.isEmpty() && edited.title.isEmpty())
        error = "请填写文章标题";
    if (mode && (edited.sent < 0 || edited.sent > messages.size()) && error.isEmpty())
        error = "进度与正文不符，请重置进度";
    body->setPlaceholderText(split->currentIndex() ? "粘贴长文，忽略换行，按每条长度上限自动切分"
                                                   : "每行发送一条，空行跳过。超长的行需要手动调整");
    updateState();
}

QString AutoDanmakuDialog::unavailable() const {
    if (room->anonymous || room->api.cookie.isEmpty() || cookieField(room->api.cookie, "bili_jct").isEmpty())
        return "请先登录后再开启";
    if (!room->online || room->frozen || room->silent || room->id != room->chatRoom || room->closing)
        return "当前房间未在直播";
    if (room->feedback.blocked)
        return "当前账号已被本房禁言";
    if (room->feedback.retryAt)
        return "发送冷却中，请稍后再开启";
    return {};
}

void AutoDanmakuDialog::updateState() {
    if (loading)
        return;
    if (room->danmakuLimit != limit) {
        syncLimit();
        validate();
        return;
    }
    if (running && (dirty || !error.isEmpty())) {
        stop("弹幕长度上限已变化，请核对后再开启");
        return;
    }
    const auto reason = unavailable();
    if (running && !reason.isEmpty()) {
        stop(reason);
        return;
    }
    roomInfo->setText(QString("房间 %1  ·  长度上限 %2  ·  汉字计 2，英文计 1").arg(room->id).arg(limit));
    const bool locked = busy();
    for (QWidget *field : QList<QWidget *>{modes, list, create, repeat, title, importButton, split, chars, seconds})
        field->setEnabled(!locked);
    body->setReadOnly(locked);
    remove->setEnabled(!locked && selected.id);
    save->setEnabled(!locked && dirty && error.isEmpty());
    progress->setEnabled(!locked && !dirty && selected.id && !messages.isEmpty());
    const int sent = edited.sent;
    const bool complete = mode && !messages.isEmpty() && sent == messages.size();
    start->setEnabled(!locked && !dirty && selected.id && !complete && error.isEmpty() && reason.isEmpty() &&
                      !room->posting);
    stopButton->setEnabled(running);
    room->autoStop->setCountdown(timer.isActive() ? &timer : nullptr);
    if (running)
        room->autoStop->setText(mode ? QString("停止说书人 · %1/%2").arg(sent).arg(messages.size())
                                    : QStringLiteral("停止独轮车"));
    room->autoStop->setVisible(running);
    setLabelTone(summary, error.isEmpty() ? "success" : "error");
    if (!error.isEmpty())
        summary->setText(error);
    else if (mode)
        summary->setText(QString("已发 %1 / %2 条").arg(sent).arg(messages.size()) +
                         (selected.sent && !sent ? QStringLiteral("  ·  保存后将重置进度") : QString()));
    else
        summary->setText(QString("长度 %1 / %2  ·  按间隔重复发送这一条")
                             .arg(danmakuLength(messages.first())).arg(limit));
    const auto next = error.isEmpty() && mode && !complete ? messages.value(sent) : QString();
    preview->setToolTip(next.toHtmlEscaped());
    preview->setText(next.isEmpty() ? QString() : preview->fontMetrics().elidedText(
        (pending ? "发送中  " : "下一条  ") + next, Qt::ElideRight, std::max(preview->width(), 250)));
    setLabelTone(state, running ? "running" : "idle");
    if (running)
        showRunningState();
    else if (pending)
        state->setText("已停止，正在确认最后一条的结果");
    else if (!status.isEmpty())
        state->setText(status);
    else if (!reason.isEmpty())
        state->setText(reason);
    else if (needsReview())
        state->setText("已按当前直播间的长度规则重新分段，请核对进度后保存");
    else if (complete)
        state->setText("已发完。调整进度后可以重新开启");
    else if (dirty || !selected.id)
        state->setText("保存内容后可开启自动弹幕");
    else
        state->setText(mode && sent ? QString("开启后立即从第 %1 条继续").arg(sent + 1)
                                    : QStringLiteral("开启后立即发送第一条"));
}

void AutoDanmakuDialog::showRunningState() {
    const auto progress = mode ? QStringLiteral("说书人") : QString("独轮车已发 %1 条").arg(repetitions);
    const auto next = pending ? QStringLiteral("发送中") :
        !timer.isActive() ? QStringLiteral("等待手动弹幕发送完成") :
        QString("%1 秒后发送下一条").arg((timer.remainingTime() + 999) / 1000);
    state->setText("已开启  ·  " + progress + "  ·  " + next + "\n关窗后继续发送，可在弹幕输入框上方点击停止");
}

void AutoDanmakuDialog::begin() {
    room->updateComposer();
    if (!isVisible() || !start->isEnabled() || busy())
        return;
    cancellation = std::stop_source();
    status.clear();
    repetitions = 0;
    running = true;
    sendNext();
}

void AutoDanmakuDialog::sendNext() {
    if (!running || pending)
        return;
    if (cancellation.stop_requested()) {
        stop();
        return;
    }
    const auto reason = unavailable();
    if (!reason.isEmpty()) {
        stop(reason);
        return;
    }
    if (room->posting) {
        // Keep this lap full until the manual request releases the composer.
        updateState();
        return;
    }
    const auto msg = messages.value(selected.sent);
    if (msg.isEmpty() || danmakuLength(msg) > room->danmakuLimit) {
        stop("待发内容已失效，请检查长度");
        return;
    }
    pending = true;
    room->postChat(msg, false, cancellation.get_token());
}

void AutoDanmakuDialog::manualSendFinished() {
    if (running && !timer.isActive())
        sendNext();
}

void AutoDanmakuDialog::acknowledge(std::stop_token request, bool ok, QString errorText) {
    if (!pending || request != cancellation.get_token())
        return;
    pending = false;
    if (ok && selected.story()) {
        if (!selected.setProgress(store, selected.sent + 1)) {
            stop("本条已发出，进度保存失败，请核对后再开启");
            return;
        }
        edited.sent = library[row].sent = selected.sent;
        // A lower limit can change the preview while the last POST is in flight.
        if (dirty)
            validate();
    } else if (ok)
        ++repetitions;
    if (!running || request.stop_requested()) {
        status = ok ? "已停止，最后一条已发出" : "已停止，最后一条未确认，请核对后再开启";
    } else if (!ok) {
        stop(errorText);
        return;
    } else if (selected.story() && selected.sent == messages.size()) {
        stop("全文已发完");
        return;
    } else {
        // Only a confirmed success in the current run may arm the next single shot.
        timer.start(selected.seconds * 1000);
    }
    updateState();
}

void AutoDanmakuDialog::stop(QString reason) {
    running = false;
    timer.stop();
    cancellation.request_stop();
    status = reason.isEmpty() ? QStringLiteral("已停止") : "已停止  ·  " + reason;
    updateState();
}

void AutoDanmakuDialog::invalidate() {
    if (busy()) {
        pending = false;
        stop("房间或账号状态已变化");
    }
}

void AutoDanmakuDialog::reject() {
    if (discardChanges())
        QDialog::reject();
}
