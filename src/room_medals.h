#pragma once
#include "api.h"
#include "composer_popup.h"

class Room;
class WindowSession;

class RoomMedals final : public ComposerPopup {
  public:
    RoomMedals(Room *room, QWidget *side, QPushButton *button, QWidget *composer);

  private:
    Api &api;
    WindowSession *session;
    QPushButton *unset;
    QScrollArea *scroll;
    QGridLayout *grid = nullptr;
    QLabel *state;
    QSet<qint64> seen;
    QList<QPushButton *> buttons;
    int columns = 2;
    bool saving = false;
    void load();
    void loadPage(int page);
    void layoutButtons(int first = 0);
    void wear(FanMedal medal);
    void setSaving(bool active);
    void message(QString text);
    void resizeEvent(QResizeEvent *event) override;
};
