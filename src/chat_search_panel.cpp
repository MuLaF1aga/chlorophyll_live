#include "chat_search_panel.h"
#include "icons.h"
#include "theme.h"

namespace {
class SearchEdit : public QLineEdit {
  public:
    bool composing = false;
    std::function<void()> cancelPending, committed;
  protected:
    void inputMethodEvent(QInputMethodEvent *e) override {
        bool was = composing;
        composing = true;
        QLineEdit::inputMethodEvent(e);
        composing = !e->preeditString().isEmpty();
        if (composing)
            cancelPending();
        else if (was || !e->commitString().isEmpty())
            committed();
    }
};
class ResultDelegate : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override {
        return {40, o.fontMetrics.height() * 3 + 12};
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const override {
        p->save();
        if (o.state & QStyle::State_Selected)
            p->fillRect(o.rect, ink::hover.get());
        p->setClipRect(o.rect.adjusted(4, 2, -4, -2));
        p->translate(o.rect.topLeft() + QPoint(4, 2));
        QTextDocument doc;
        doc.setDocumentMargin(0);
        doc.setDefaultFont(o.font);
        doc.setTextWidth(o.rect.width() - 8);
        // Resolve colors when painting, including for hits cached before a theme change.
        doc.setDefaultStyleSheet(QStringLiteral(".author { color:%1 } .message { color:%2 } "
                                               ".match { color:%3; background-color:%4 }")
                                     .arg(ink::muted.get().name(), ink::text.get().name(),
                                          ink::accent.get().name(), ink::selected.get().name()));
        doc.setHtml(i.data(Qt::UserRole + 1).toString());
        doc.drawContents(p);
        p->restore();
    }
};
class SearchResultsList : public QListWidget {
  protected:
    bool event(QEvent *e) override {
        if (e->type() == QEvent::ShortcutOverride) {
            auto key = static_cast<QKeyEvent *>(e)->key();
            if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Space) {
                e->accept();
                return true;
            }
        }
        return QListWidget::event(e);
    }
};
}
ChatSearchPanel::ChatSearchPanel(ChatModel *m, QWidget *parent) : QWidget(parent), model(m) {
    auto box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    auto row = new QHBoxLayout;
    box->addLayout(row);
    auto input = new SearchEdit;
    edit = input;
    edit->setMinimumWidth(32);
    edit->setPlaceholderText("搜索弹幕");
    row->addWidget(edit, 1);
    auto close = iconButton(Icon::Close, "关闭搜索");
    close->setFocusPolicy(Qt::StrongFocus);
    row->addWidget(close);
    field = comboBox();
    field->addItems({"昵称或正文", "仅昵称", "仅正文"});
    box->addWidget(field);
    status = new QLabel;
    status->setWordWrap(true);
    box->addWidget(status);
    refresh = new QPushButton;
    box->addWidget(refresh);
    list = new SearchResultsList;
    list->setItemDelegate(new ResultDelegate(list));
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setUniformItemSizes(true);
    box->addWidget(list, 1);
    navigation = new QWidget;
    auto nav = new QHBoxLayout(navigation);
    nav->setContentsMargins(0, 0, 0, 0);
    previous = new QPushButton("较新");
    next = new QPushButton("更早");
    previous->setIcon(icon(Icon::Left));
    next->setIcon(icon(Icon::Right));
    next->setLayoutDirection(Qt::RightToLeft);
    nav->addWidget(previous);
    nav->addWidget(next);
    box->addWidget(navigation);
    debounce.setInterval(80);
    debounce.setSingleShot(true);
    connect(&debounce, &QTimer::timeout, this, [this] { run(true); });
    input->cancelPending = [this] {
        debounce.stop();
        if (worker)
            ++worker->generation;
    };
    input->committed = [this] { schedule(false); };
    connect(edit, &QLineEdit::textChanged, this, [this, input] { if (!input->composing) schedule(false); });
    connect(edit, &QLineEdit::returnPressed, this, [this, input] { if (!input->composing) schedule(true); });
    connect(field, &QComboBox::currentIndexChanged, this, [this] { schedule(true); });
    connect(close, &QPushButton::clicked, this, &ChatSearchPanel::closeSearch);
    connect(refresh, &QPushButton::clicked, this, [this] { schedule(true); });
    connect(next, &QPushButton::clicked, this, [this] { fetch(offset + 50); });
    connect(previous, &QPushButton::clicked, this, [this] { fetch(offset - 50); });
    auto select = [this](QListWidgetItem *item) {
        if (!item || showingContext)
            return;
        const int key = item->data(Qt::UserRole).toInt();
        if (model->rowForKey(key) < 0)
            return;
        selected = true;
        showList(false);
        emit showContext(key);
    };
    connect(list, &QListWidget::itemClicked, this, select);
    connect(list, &QListWidget::itemActivated, this, select);
    connect(list->verticalScrollBar(), &QScrollBar::actionTriggered, this, [this](int action) {
        auto *bar = list->verticalScrollBar();
        if (action == QAbstractSlider::SliderSingleStepAdd && bar->value() == bar->maximum() && next->isEnabled())
            fetch(offset + 50);
    });
    hide();
}
ChatSearchPanel::~ChatSearchPanel() {
    if (worker) {
        ++worker->generation;
        thread.quit();
        thread.wait();
    }
}
void ChatSearchPanel::ensureWorker() {
    if (worker)
        return;
    worker = new ChatSearchIndex;
    worker->moveToThread(&thread);
    connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
    thread.start(QThread::LowPriority);
    connect(model, &ChatModel::sessionReset, this, [this] {
        closeSearch();
        ++worker->generation;
        QMetaObject::invokeMethod(worker, &ChatSearchIndex::clear);
    });
    connect(worker, &ChatSearchIndex::progress, this, [this](int t, int n, bool done, bool incomplete) {
        if (t != worker->generation || !searching)
            return;
        count = n;
        complete = done;
        status->setText(incomplete ? QString("搜索范围暂不完整 · 已找到 %1 条").arg(n) :
                        !done ? QString("已找到 %1 条").arg(n) :
                        n ? QString("共 %1 条").arg(n) : QStringLiteral("没有匹配的弹幕"));
        next->setEnabled(done && offset + 50 < n);
    });
    connect(worker, &ChatSearchIndex::results, this, [this](int t, int first, ChatHits hits) {
        if (t != worker->generation || first != offset || !searching)
            return;
        const int scroll = list->verticalScrollBar()->value();
        list->clear();
        for (const auto &[key, m] : hits) {
            const auto name = m["name"].toString(), text = m["text"].toString();
            const auto ms = m["timestamp_ms"].toInteger();
            auto time = ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toString("HH:mm:ss") :
                        m["history"].toBool() ? QStringLiteral("近期") : QString();
            auto item = new QListWidgetItem(list);
            item->setData(Qt::UserRole, key);
            item->setData(Qt::AccessibleTextRole, name + " " + time + " " + text);
            item->setData(Qt::UserRole + 1, m["result_html"].toString());
        }
        list->verticalScrollBar()->setValue(scroll);
        previous->setEnabled(offset > 0);
        next->setEnabled(complete && offset + 50 < count);
    });
    connect(model, &ChatModel::pagesCommitted, this, [this] {
        auto s = model->searchSource();
        if (searching && frozen.incomplete && !query.word.isEmpty() &&
            s.sealed.ends.size() * ChatPages::pageSize >= frozen.tailStart) {
            frozen.sealed = s.sealed;
            frozen.incomplete = frozen.storageFailed = s.storageFailed;
            run(false);
        } else {
            QMetaObject::invokeMethod(worker, [w = worker, t = int(worker->generation), s] { w->warm(t, s); });
        }
    });
    connect(model, &ChatModel::storageError, this, [this] {
        if (searching && frozen.incomplete && !query.word.isEmpty()) {
            frozen.storageFailed = true;
            run(false);
        }
    });
    connect(model, &ChatModel::liveAdded, this, [this](int, const QList<QJsonObject> &items) {
        if (!searching || query.word.isEmpty() || debounce.isActive())
            return;
        auto q = query;
        QMetaObject::invokeMethod(worker, [this, t = watchVersion, q, items, uid = frozen.viewerUid] {
            int n = std::count_if(items.begin(), items.end(), [&](const auto &m) { return q.matches(m, uid); });
            if (n)
                QMetaObject::invokeMethod(this, [this,t,n] { if (t == watchVersion) updateNew(n); });
        });
    });
    connect(model, &ChatModel::prefixChanged, this, [this] {
        if (!searching || query.word.isEmpty() || debounce.isActive())
            return;
        auto prefix = model->searchSource().prefix;
        QSet<int> keys;
        for (const auto &[k,m] : prefix)
            keys.insert(k);
        const bool removed = frozen.prefix.removeIf([&](const auto &item) { return !keys.contains(item.first); });
        // New prefix rows are offered on refresh, just like live hits.
        QSet<int> old;
        for (const auto &[k,m] : frozen.prefix)
            old.insert(k);
        int n = 0;
        for (const auto &[k,m] : prefix)
            n += !old.contains(k) && query.matches(m, frozen.viewerUid);
        if (removed)
            run(false);
        updateNew(n - prefixNew);
        prefixNew = n;
    });
}
void ChatSearchPanel::showList(bool visible) {
    showingContext = !visible;
    setVisible(visible);
    emit resultsVisible(visible);
}
void ChatSearchPanel::open() {
    ensureWorker();
    if (!searching) {
        searching = true;
        selected = false;
        emit opened();
        run(true);
    }
    showList(true);
    edit->setFocus(Qt::ShortcutFocusReason);
}
void ChatSearchPanel::closeSearch() {
    if (!searching)
        return;
    searching = false;
    resumeScan = resumeSnapshot = false;
    ++watchVersion;
    debounce.stop();
    ++worker->generation;
    edit->clear();
    field->setCurrentIndex(0);
    list->clear();
    frozen = {};
    query = {};
    showList(false);
    emit closed(selected);
}
void ChatSearchPanel::filterChanged() {
    if (searching)
        schedule(true);
}
void ChatSearchPanel::setForeground(bool active) {
    if (foreground == active)
        return;
    foreground = active;
    if (!searching)
        return;
    if (!active) {
        resumeSnapshot = debounce.isActive();
        resumeScan = resumeSnapshot || !complete;
        debounce.stop();
        if (resumeScan)
            ++worker->generation;
    } else if (resumeScan) {
        const bool snapshot = resumeSnapshot;
        resumeScan = resumeSnapshot = false;
        run(snapshot);
    }
}
void ChatSearchPanel::schedule(bool immediate) {
    if (!searching)
        return;
    ++worker->generation;
    debounce.stop();
    list->setEnabled(false);
    if (immediate)
        run(true);
    else
        debounce.start();
}
void ChatSearchPanel::updateNew(int change) {
    fresh = std::max(0, fresh + change);
    refresh->setText(QString("有 %1 条新结果 · 刷新").arg(fresh));
    refresh->setVisible(fresh > 0);
}
void ChatSearchPanel::run(bool snapshot) {
    if (!foreground) {
        resumeScan = true;
        resumeSnapshot |= snapshot;
        return;
    }
    const int t = ++worker->generation;
    if (snapshot) {
        ++watchVersion;
        frozen = model->searchSource();
        fresh = prefixNew = 0;
        updateNew(0);
        offset = 0;
        list->clear();
    }
    count = 0;
    list->setEnabled(true);
    complete = false;
    previous->setEnabled(false);
    next->setEnabled(false);
    query = {foldChatText(edit->text().trimmed()).toUtf8(), SearchField(field->currentIndex()),
             model->filterMode(), model->stickersHidden()};
    status->setText(query.word.isEmpty() ? QString() : QStringLiteral("已找到 0 条"));
    status->setVisible(!query.word.isEmpty());
    navigation->setVisible(!query.word.isEmpty());
    QMetaObject::invokeMethod(worker, [w = worker, t, s = frozen, q = query, first = offset] {
        if (q.word.isEmpty())
            w->warm(t, s);
        else {
            w->scan(t, s, q);
            if (first)
                w->fetch(t, first);
        }
    });
}
void ChatSearchPanel::fetch(int first) {
    if (!complete || first < 0 || first >= count)
        return;
    offset = first;
    list->scrollToTop();
    next->setEnabled(false);
    QMetaObject::invokeMethod(worker, [w = worker, t = int(worker->generation), first] { w->fetch(t, first); });
}
