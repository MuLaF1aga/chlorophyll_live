#pragma once
#include "auto_danmaku.h"
#include <QtWidgets>
#include <stop_token>

class Room;
class Store;

class AutoDanmakuStopButton final : public QPushButton {
  public:
    AutoDanmakuStopButton();
    void setCountdown(QTimer *timer);

  private:
    QPointer<QTimer> countdown;
    QTimer frame;
    void paintEvent(QPaintEvent *event) override;
};

class AutoDanmakuDialog final : public QDialog {
  public:
    explicit AutoDanmakuDialog(Room *room);
    void openLibrary();
    void updateState();
    void stop(QString reason = {});
    void invalidate();
    void manualSendFinished();
    void acknowledge(std::stop_token request, bool ok, QString error);
    bool busy() const { return running || pending; }

  protected:
    void reject() override;

  private:
    Room *room;
    Store &store;
    QTabBar *modes;
    QListWidget *list;
    QWidget *storyEditor;
    QLineEdit *title, *repeat;
    QPlainTextEdit *body;
    QComboBox *split;
    QSpinBox *chars, *seconds;
    QLabel *summary, *preview, *state, *roomInfo;
    QPushButton *create, *remove, *importButton, *save, *progress, *start, *stopButton;
    QList<DanmakuItem> library;
    DanmakuItem selected, edited;
    QStringList messages, original;
    QString error, status;
    int mode = 0, row = -1, limit = 0;
    int repetitions = 0;
    bool loading = false, dirty = false, running = false, pending = false;
    QTimer timer;
    std::stop_source cancellation;
    void loadLibrary(int tab, qint64 id = 0);
    void select(int index);
    void syncLimit();
    bool needsReview() const;
    void validate();
    bool discardChanges();
    void importStory();
    void saveItem();
    QString unavailable() const;
    void showRunningState();
    void begin();
    void sendNext();
};
