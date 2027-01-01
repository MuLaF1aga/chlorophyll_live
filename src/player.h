#pragma once
#include "media.h"
#include "video_target.h"
#include <QRhiWidget>
#include <QImage>
#include <mpv/client.h>
#include <mpv/render_gl.h>
class Player : public QRhiWidget {
    Q_OBJECT
  public:
    Player(std::shared_ptr<Ring> r, QWidget *parent = nullptr);
    ~Player();
    bool command(QByteArrayList args, quint64 id = 0);
    void property(const char *key, QString value);
    QString string(const char *key) const;
    double number(const char *key) const;
    void live(qint64 ms);
    void open(QString file);
    void screenshot(QString path);
    bool paused() const;
    quint64 submittedVideoFrames() const { return videoFrames; }
    void setVideoEnabled(bool enabled);
    void prepareAudioOnly(bool preparing);
    qint64 startTime = 0;
  signals:
    void error(QString);
    void captured(QString path);
    void loaded();
    void restarted();
    void moved();

  protected:
    void initialize(QRhiCommandBuffer *) override;
    void render(QRhiCommandBuffer *) override;
    void releaseResources() override;
    bool event(QEvent *e) override;
    void mouseMoveEvent(QMouseEvent *) override;

  private:
    std::shared_ptr<Ring> ring;
    mpv_handle *mpv = nullptr;
    mpv_render_context *renderer = nullptr;
    VideoTarget target;
    bool software = false;
    bool parked = false;
    struct Switch {
        const char *property, *on, *off;
        quint64 id;
        bool wanted, sent, pending = false;
    };
    Switch video{"vid", "auto", "no", 53, true, true};
    Switch history{"demuxer-max-back-bytes", "8MiB", "512KiB", 56, false, false};
    bool pauseState = false, pendingPicture = false;
    qint64 decodedHeight = 0;
    quint64 videoFrames = 0;
    double clockSeconds = 0, durationSeconds = 0;
    QImage raster;
    QString shot, shotTemp;
    void finishScreenshot(bool encoded);
    QByteArrayList delayed;
    void releaseRenderer();
    void updateFrame();
    bool renderPicture(mpv_render_param *args);
    void setSwitch(Switch &option, bool enabled);
    void drain();
};
