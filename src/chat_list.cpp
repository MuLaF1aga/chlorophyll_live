#include "chat_list.h"
#include "icons.h"
#include <algorithm>
#include <limits>

ChatListView::ChatListView() {
    setObjectName("chatList");
    setMouseTracking(true);
    setSelectionMode(NoSelection);
    setEditTriggers(NoEditTriggers);
    setVerticalScrollMode(ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->installEventFilter(this);
    verticalScrollBar()->installEventFilter(this);
}
bool ChatListView::edit(const QModelIndex &index, EditTrigger trigger, QEvent *event) {
    // Qt tries to focus the persistent message label on mouse move even with NoEditTriggers.
    if (event && event->type() == QEvent::MouseMove && static_cast<QMouseEvent *>(event)->buttons() == Qt::NoButton)
        return false;
    return QAbstractItemView::edit(index, trigger, event);
}
bool ChatListView::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton)
        emit pauseFollowRequested();
    if (event->type() == QEvent::Wheel && watched->parent() == viewport()) {
        // Selectable message labels share the list's wheel scrolling.
        wheelEvent(static_cast<QWheelEvent *>(event));
        return true;
    }
    if (event->type() == QEvent::ContextMenu && (watched == viewport() || watched->parent() == viewport())) {
        auto *request = static_cast<QContextMenuEvent *>(event);
        const auto index = indexAt(viewport()->mapFromGlobal(request->globalPos()));
        const auto *body = qobject_cast<QLabel *>(indexWidget(index));
        if (request->reason() == QContextMenuEvent::Mouse && (!body || !body->hasSelectedText())) {
            const auto text = index.data(Qt::UserRole).toJsonObject().value("text").toString();
            if (text.isEmpty())
                return true;
            // Live scrolling can destroy the label while the menu is open.
            auto *menu = new QMenu(this);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            menu->addAction(icon(Icon::Copy), "Copy", menu, [text] { QApplication::clipboard()->setText(text); });
            menu->popup(request->globalPos());
            return true;
        }
    }
    return QAbstractItemView::eventFilter(watched, event);
}
int ChatListView::rows() const {
    return model() ? model()->rowCount() : 0;
}
int ChatListView::offset(int row) const {
    qint64 y = qint64(row) * defaultHeight;
    for (auto it = heights.cbegin(); it != heights.cend() && it.key() < row; ++it)
        y += it.value() - defaultHeight;
    return int(std::min<qint64>(y, std::numeric_limits<int>::max()));
}
int ChatListView::rowAtOffset(int y) const {
    if (!rows())
        return -1;
    // Most of the history consists of uniform, unmeasured runs. Skip a whole run
    // at once, visiting at most the viewport and its eight-row overscan on each side.
    int row = 0;
    qint64 remainder = std::max(0, y);
    for (auto it = heights.cbegin(); it != heights.cend(); ++it) {
        qint64 run = qint64(it.key() - row) * defaultHeight;
        if (remainder < run)
            return row + int(remainder / defaultHeight);
        remainder -= run;
        if (remainder < it.value())
            return it.key();
        remainder -= it.value();
        row = it.key() + 1;
    }
    return std::min(rows() - 1, row + int(remainder / defaultHeight));
}
void ChatListView::setModel(QAbstractItemModel *m) {
    if (model())
        disconnect(model(), &QAbstractItemModel::rowsRemoved, this, &ChatListView::finishRemoval);
    QAbstractItemView::setModel(m);
    if (m)
        connect(m, &QAbstractItemModel::rowsRemoved, this, &ChatListView::finishRemoval);
}
void ChatListView::reset() {
    bodyEditors.clear();
    heights.clear();
    dirty.clear();
    QAbstractItemView::reset();
    updateGeometries();
    viewport()->update();
}
void ChatListView::updateGeometries() {
    const int h = viewport()->height();
    auto *bar = verticalScrollBar();
    bar->setSingleStep(std::max(1, fontMetrics().height()));
    // A shorter viewport moves the bottom even without new messages. Appends
    // alone must still respect a reader who paused while at the bottom.
    const bool keepBottom = bar->pageStep() != h && bar->value() == bar->maximum();
    bar->setPageStep(h);
    bar->setRange(0, std::max(0, offset(rows()) - h));
    if (keepBottom)
        bar->setValue(bar->maximum());
}
void ChatListView::rowsInserted(const QModelIndex &parent, int first, int last) {
    QAbstractItemView::rowsInserted(parent, first, last);
    if (last + 1 < rows()) {
        heights.clear();
        dirty.clear();
    }
    updateGeometries();
    viewport()->update();
}
void ChatListView::rowsAboutToBeRemoved(const QModelIndex &parent, int first, int last) {
    const int anchor = rowAtOffset(verticalOffset());
    removeAtBottom = verticalOffset() == verticalScrollBar()->maximum();
    removeAnchor = anchor < first ? anchor : anchor > last ? anchor - (last - first + 1) : first;
    removeIntra = anchor >= first && anchor <= last ? 0 : verticalOffset() - offset(anchor);
    QAbstractItemView::rowsAboutToBeRemoved(parent, first, last);
}
void ChatListView::finishRemoval(const QModelIndex &, int first, int last) {
    QMap<int, int> remaining;
    for (auto it = heights.cbegin(); it != heights.cend(); ++it) {
        if (it.key() < first)
            remaining.insert(it.key(), it.value());
        else if (it.key() > last)
            remaining.insert(it.key() - (last - first + 1), it.value());
    }
    heights.swap(remaining);
    dirty.clear();
    updateGeometries();
    auto *bar = verticalScrollBar();
    bar->setValue(removeAtBottom ? bar->maximum() : offset(std::clamp(removeAnchor, 0, rows())) + removeIntra);
    viewport()->update();
}
void ChatListView::dataChanged(const QModelIndex &first, const QModelIndex &last, const QList<int> &roles) {
    QAbstractItemView::dataChanged(first, last, roles);
    for (auto it = heights.cbegin(); it != heights.cend(); ++it)
        if (it.key() >= first.row() && it.key() <= last.row())
            dirty.insert(it.key());
    viewport()->update();
}
void ChatListView::scrollContentsBy(int, int) {
    viewport()->update();
}
void ChatListView::scrollToBottom() {
    updateGeometries();
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}
QModelIndex ChatListView::indexAt(const QPoint &point) const {
    int y = point.y() + verticalOffset();
    if (!viewport()->rect().contains(point) || y >= offset(rows()) || !model())
        return {};
    return model()->index(rowAtOffset(y), 0);
}
QRect ChatListView::visualRect(const QModelIndex &i) const {
    if (!i.isValid() || i.model() != model())
        return {};
    return {0, offset(i.row()) - verticalOffset(), viewport()->width(), heights.value(i.row(), defaultHeight)};
}
void ChatListView::scrollTo(const QModelIndex &i, ScrollHint hint) {
    if (!i.isValid())
        return;
    auto rect = visualRect(i);
    int v = verticalOffset(), h = viewport()->height();
    if (hint == PositionAtCenter)
        v += rect.center().y() - h / 2;
    else if (hint == PositionAtTop || (hint == EnsureVisible && rect.top() < 0))
        v += rect.top();
    else if (hint == PositionAtBottom || rect.bottom() >= h)
        v += rect.bottom() - h + 1;
    verticalScrollBar()->setValue(v);
}
QModelIndex ChatListView::moveCursor(CursorAction action, Qt::KeyboardModifiers) {
    if (!rows())
        return {};
    int row = currentIndex().isValid() ? currentIndex().row() : rowAtOffset(verticalOffset());
    switch (action) {
    case MoveUp: case MovePrevious: --row; break;
    case MoveDown: case MoveNext: ++row; break;
    case MoveHome: row = 0; break;
    case MoveEnd: row = rows() - 1; break;
    case MovePageUp: row = rowAtOffset(offset(row) - viewport()->height()); break;
    case MovePageDown: row = rowAtOffset(offset(row) + viewport()->height()); break;
    default: break;
    }
    return model()->index(std::clamp(row, 0, rows() - 1), 0);
}
void ChatListView::measureViewport() {
    int count = rows();
    if (!count || viewport()->height() <= 0)
        return;
    auto *bar = verticalScrollBar();
    bool bottom = bar->value() == bar->maximum();
    int anchor = rowAtOffset(bar->value());
    int intra = bar->value() - offset(anchor);
    bool resize = measuredWidth != viewport()->width() || defaultHeight != 34 + fontMetrics().height();
    if (resize) {
        heights.clear();
        dirty.clear();
        measuredWidth = viewport()->width();
        defaultHeight = 34 + fontMetrics().height();
    }
    int begin = std::max(0, anchor - 8);
    int last = rowAtOffset(bar->value() + viewport()->height() - 1);
    int stop = std::min(count, last + 9);
    bool changed = resize;
    for (auto it = heights.begin(); it != heights.end();) {
        if (it.key() < begin || it.key() >= stop) {
            changed |= it.value() != defaultHeight;
            dirty.remove(it.key());
            it = heights.erase(it);
        } else {
            ++it;
        }
    }
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    for (int row = begin; row < stop; ++row) {
        if (heights.contains(row) && !dirty.remove(row))
            continue;
        auto i = model()->index(row, 0);
        int h = std::max(1, itemDelegateForIndex(i)->sizeHint(option, i).height());
        changed |= heights.value(row, defaultHeight) != h;
        heights.insert(row, h);
    }
    if (changed) {
        updateGeometries();
        const int within = std::min(intra, heights.value(anchor, defaultHeight) - 1);
        bar->setValue(bottom ? bar->maximum() : offset(anchor) + within);
    }
}
void ChatListView::updateBodyEditors(int first, int last) {
    // Keep native selectable labels only for visible messages, even with a long chat history.
    for (auto it = bodyEditors.begin(); it != bodyEditors.end();) {
        if (!it->isValid() || it->row() < first || it->row() > last) {
            if (it->isValid())
                closePersistentEditor(*it);
            it = bodyEditors.erase(it);
        } else {
            ++it;
        }
    }
    for (int row = first; row <= last; ++row) {
        const auto index = model()->index(row, 0);
        if (!isPersistentEditorOpen(index)) {
            openPersistentEditor(index);
            if (auto *body = indexWidget(index))
                body->installEventFilter(this);
            bodyEditors.append(index);
        }
    }
    updateEditorGeometries();
}
void ChatListView::paintEvent(QPaintEvent *event) {
    measureViewport();
    const int first = rowAtOffset(verticalOffset());
    if (first >= 0)
        updateBodyEditors(first, rowAtOffset(verticalOffset() + viewport()->height() - 1));
    QPainter painter(viewport());
    painter.fillRect(event->rect(), ink::panel.get());
    if (first < 0)
        return;
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    const auto mouse = viewport()->mapFromGlobal(QCursor::pos());
    int row = first, y = offset(first) - verticalOffset();
    for (; row < rows() && y < viewport()->height(); ++row) {
        int h = heights.value(row, defaultHeight);
        option.rect = {0, y, viewport()->width(), h};
        y += h;
        if (option.rect.intersects(event->rect())) {
            auto i = model()->index(row, 0);
            option.state.setFlag(QStyle::State_MouseOver, viewport()->underMouse() && option.rect.contains(mouse));
            itemDelegateForIndex(i)->paint(&painter, option, i);
        }
    }
}
