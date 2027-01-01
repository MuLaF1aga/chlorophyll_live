#pragma once
#include "api.h"
#include "room_status.h"
#include <QPushButton>

class RoomCard final : public QPushButton {
  public:
    RoomCard(Api &api, const QVariantMap &room, bool showCover, bool refreshTitle);
    void setCoverVisible(bool visible);
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

  protected:
    void paintEvent(QPaintEvent *) override;

  private:
    Api &api;
    QString id, title, detail, faceUrl, coverUrl;
    const bool refreshTitle;
    RoomLiveStatus liveStatus;
    QString statusText;
    QTimer ticker;
    QDeadlineTimer nextLookup;
    QImage face, cover;
    bool showCover = false, faceRequested = false, coverRequested = false;
    int footerHeight() const;
    void refreshStatus();
    void updateText();
};
