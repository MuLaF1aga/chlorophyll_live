#pragma once
#include <QtWidgets>

// Unmeasured rows contribute one normal line to the scrollbar. Visible rows keep their
// actual wrapped height without allocating or resizing a header section for every message.
class ChatListView : public QAbstractItemView {
    Q_OBJECT
  public:
    ChatListView();
    using QAbstractItemView::edit;
    void setModel(QAbstractItemModel *model) override;
    QModelIndex indexAt(const QPoint &point) const override;
    QRect visualRect(const QModelIndex &index) const override;
    void scrollTo(const QModelIndex &index, ScrollHint hint = EnsureVisible) override;
    void scrollToBottom();
    void reset() override;
  signals:
    void pauseFollowRequested();
  protected:
    bool edit(const QModelIndex &index, EditTrigger trigger, QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void updateGeometries() override;
    void scrollContentsBy(int dx, int dy) override;
    void rowsInserted(const QModelIndex &parent, int first, int last) override;
    void rowsAboutToBeRemoved(const QModelIndex &parent, int first, int last) override;
    void dataChanged(const QModelIndex &first, const QModelIndex &last, const QList<int> &roles) override;
    QModelIndex moveCursor(CursorAction action, Qt::KeyboardModifiers modifiers) override;
    int horizontalOffset() const override { return 0; }
    int verticalOffset() const override { return verticalScrollBar()->value(); }
    bool isIndexHidden(const QModelIndex &) const override { return false; }
    void setSelection(const QRect &, QItemSelectionModel::SelectionFlags) override {}
    QRegion visualRegionForSelection(const QItemSelection &) const override { return {}; }
  private:
    QMap<int, int> heights;
    QSet<int> dirty;
    QList<QPersistentModelIndex> bodyEditors;
    int measuredWidth = -1, defaultHeight = 50;
    int removeAnchor = 0, removeIntra = 0;
    bool removeAtBottom = false;
    int rows() const;
    int offset(int row) const;
    int rowAtOffset(int y) const;
    void measureViewport();
    void updateBodyEditors(int first, int last);
    void finishRemoval(const QModelIndex &parent, int first, int last);
};
