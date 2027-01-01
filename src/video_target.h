#pragma once
#include <memory>
class QRhi;
class QRhiTexture;

// A player keeps its EGL context when Qt moves the widget to another native window.
class VideoTarget {
  public:
    VideoTarget();
    ~VideoTarget();
    bool attach(QRhi *rhi, QRhiTexture *destination);
    bool makeCurrent() const;
    void enter();
    void leave();
    bool beginFrame();
    void endFrame();
    bool copyTo(QRhiTexture *destination);
    void detach();
    void park();
    static void *proc(void *, const char *name);

  private:
    struct Data;
    std::unique_ptr<Data> d;
};
