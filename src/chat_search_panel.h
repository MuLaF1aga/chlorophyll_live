#pragma once
#include "chat_search.h"

class ChatSearchPanel : public QWidget {
    Q_OBJECT
  public:
    ChatSearchPanel(ChatModel *model, QWidget *parent);
    ~ChatSearchPanel() override;
    void open();
    void closeSearch();
    bool active() const { return searching; }
    void filterChanged();
    void setForeground(bool active);
  signals:
    void opened();
    void closed(bool selected);
    void showContext(int key);
    void resultsVisible(bool visible);
  private:
    ChatModel *model;
    QThread thread;
    ChatSearchIndex *worker = nullptr;
    QLineEdit *edit;
    QComboBox *field;
    QLabel *status;
    QListWidget *list;
    QWidget *navigation;
    QPushButton *previous, *next, *refresh;
    QTimer debounce;
    ChatModel::Source frozen;
    ChatQuery query;
    int offset = 0, count = 0, fresh = 0, prefixNew = 0;
    int watchVersion = 0;
    bool searching = false, selected = false, showingContext = false, complete = false;
    bool foreground = true, resumeScan = false, resumeSnapshot = false;
    void ensureWorker();
    void schedule(bool immediate);
    void run(bool snapshot);
    void fetch(int first);
    void showList(bool visible);
    void updateNew(int change);
};
