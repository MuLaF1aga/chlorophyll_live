#pragma once
#include <QFrame>
#include <QSet>

class Api;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class Shell;
class Store;

class RoomMenu final : public QFrame {
    Q_OBJECT
  public:
    RoomMenu(Store &store, Api &account, Api &guest, QPushButton *anchor);
  signals:
    void roomChosen(QString id);

  protected:
    void paintEvent(QPaintEvent *) override;
    void hideEvent(QHideEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

  private:
    Api &account, &guest;
    QPushButton *anchor;
    QListWidget *list;
    QListWidgetItem *following;
    QSet<QString> seen;
    int nextPage = 0;
    void fit();
    void loadVisible();
    void loadFollowing();
    void append(const QString &id, const QString &name, int status = -1, const QString &face = {});
};

void showRoomMenu(Shell *shell, QPushButton *anchor);
