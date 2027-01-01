#include "player.h"
#include "brand.h"
#include <QtGui>
#include <rhi/qrhi.h>
#include <QScopeGuard>
#include <QtWidgets/private/qrhiwidget_p.h>
#include <mpv/stream_cb.h>
#include <cstring>
#include <utility>
// libavformat indexes keyframes by byte position. Preserve those positions across the small
// generated FLV headers, so it can recover video from disk when an audio-only tab is selected.
struct Input {
    struct Epoch {
        qint64 logical, source;
        int id;
        QByteArray prefix;
    };
    std::shared_ptr<Ring> ring;
    Cursor cursor;
    RingReadFile reader;
    QByteArray pending;
    QList<Epoch> epochs;
    qint64 position = 0, highWater = 0;
    int epoch = -1;
    std::atomic_bool cancel{false};

    static int64_t seek(void *p, int64_t offset) {
        auto &in = *static_cast<Input *>(p);
        if (offset < 0 || offset > in.highWater)
            return MPV_ERROR_UNSUPPORTED;
        if (in.epochs.isEmpty())
            return offset == 0 ? 0 : MPV_ERROR_UNSUPPORTED;
        auto it = std::upper_bound(in.epochs.begin(), in.epochs.end(), offset,
                                   [](qint64 pos, const Epoch &e) { return pos < e.logical; });
        if (it == in.epochs.begin())
            return MPV_ERROR_UNSUPPORTED;
        const auto &e = *std::prev(it);
        const qint64 delta = offset - e.logical;
        Cursor cursor;
        if (!in.ring->locateByte(e.source + std::max<qint64>(0, delta - e.prefix.size()), cursor))
            return MPV_ERROR_UNSUPPORTED;
        in.cursor = cursor;
        in.epoch = e.id;
        in.position = offset;
        in.pending = delta < e.prefix.size() ? e.prefix.mid(delta) : QByteArray();
        return offset;
    }

    static int64_t read(void *p, char *buf, uint64_t size) {
        auto &in = *static_cast<Input *>(p);
        if (in.cancel)
            return 0;
        if (in.pending.isEmpty()) {
            Block b;
            const qint64 expected = in.cursor.total;
            if (!in.ring->next(in.cursor, in.reader, b, in.cancel))
                return in.reader.failed ? -1 : 0;
            const qint64 source = in.cursor.total - b.bytes.size();
            if (b.epoch != in.epoch || source != expected) {
                auto header = b.config;
                qsizetype i = 0;
                while (i + 15 <= header.size()) {
                    int n = tagSize(header.constData() + i);
                    if (i + n > header.size())
                        break;
                    auto tag = header.mid(i, n);
                    retime(tag, b.time);
                    in.pending += tag;
                    i += n;
                }
                if (in.epochs.isEmpty())
                    in.pending.prepend(flvHeader());
                if (in.epochs.isEmpty() || in.position > in.epochs.last().logical)
                    in.epochs.append({in.position, source, b.epoch, in.pending});
                in.epoch = b.epoch;
            }
            if (in.pending.isEmpty())
                in.pending = std::move(b.bytes);
            else
                in.pending += b.bytes;
            in.highWater = std::max(in.highWater, in.position + in.pending.size());
        }
        auto n = std::min<uint64_t>(size, in.pending.size());
        memcpy(buf, in.pending.data(), n);
        in.pending.remove(0, n);
        in.position += n;
        return n;
    }
};
Player::Player(std::shared_ptr<Ring> r, QWidget *p) : QRhiWidget(p), ring(std::move(r)) {
    setApi(Api::Direct3D11);
    setAutoRenderTarget(false);
    setMinimumSize(120, 80);
    setMouseTracking(true);
    mpv = mpv_create();
    if (!mpv)
        return;
    for (auto kv : QList<QPair<const char *, const char *>>{{"vo", "libmpv"},
                                                            {"hwdec", "d3d11va,d3d11va-copy,auto-copy-safe"},
                                                            {"hwdec-extra-frames", "2"},
                                                            {"vd-lavc-threads", "2"},
                                                            {"terminal", "no"},
                                                            {"config", "no"},
                                                            {"osc", "no"},
                                                            {"input-default-bindings", "no"},
                                                            {"input-vo-keyboard", "no"},
                                                            {"keep-open", "yes"},
                                                            {"cache", "yes"},
                                                            {"cache-secs", "1.0"},
                                                            {"cache-pause", "no"},
                                                            {"demuxer-max-bytes", "32MiB"},
                                                            {"demuxer-max-back-bytes", "512KiB"},
                                                            {"demuxer-donate-buffer", "no"},
                                                            {"demuxer-readahead-secs", "0.5"},
                                                            {"audio-pitch-correction", "yes"},
                                                            {"audio-buffer", "0.08"},
                                                            {"screenshot-jpeg-quality", "92"},
                                                            {"audio-display", "no"},
                                                            {"ytdl", "no"}})
        mpv_set_option_string(mpv, kv.first, kv.second);
    if (qEnvironmentVariableIsSet("BILILIVE_GPU_DIAGNOSTICS")) {
        mpv_set_option_string(mpv, "terminal", "yes");
        mpv_set_option_string(mpv, "msg-level", "all=no,libmpv_render=debug,vd=debug");
    }
    if (mpv_initialize(mpv) < 0) {
        mpv_terminate_destroy(mpv);
        mpv = nullptr;
        return;
    }
    mpv_observe_property(mpv, 51, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 52, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 54, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 55, "video-params/h", MPV_FORMAT_INT64);
    mpv_stream_cb_add_ro(mpv, "biliring", this, [](void *p, char *uri, mpv_stream_cb_info *info) -> int {
        auto self = static_cast<Player *>(p);
        auto input = new Input;
        input->ring = self->ring;
        input->cursor = input->ring->locate(QUrl(QString::fromUtf8(uri)).path().mid(1).toLongLong());
        info->cookie = input;
        info->read_fn = &Input::read;
        info->seek_fn = &Input::seek;
        info->close_fn = [](void *v) { delete static_cast<Input *>(v); };
        info->cancel_fn = [](void *v) {
            auto in = static_cast<Input *>(v);
            in->cancel = true;
            in->ring->wake();
        };
        return 0;
    });
    mpv_set_wakeup_callback(
        mpv,
        [](void *v) {
            auto self = static_cast<Player *>(v);
            QMetaObject::invokeMethod(
                self, [self] { self->drain(); }, Qt::QueuedConnection);
        },
        this);
}
void Player::initialize(QRhiCommandBuffer *cb) {
    if (!mpv)
        return;
    cb->beginExternal();
    auto external = qScopeGuard([cb] { cb->endExternal(); });
    if (!software && !target.attach(rhi(), colorTexture())) {
        releaseRenderer();
        software = true;
    }
    parked = false;
    if (renderer)
        return;
    target.enter();
    auto restore = qScopeGuard([this] { target.leave(); });
    mpv_opengl_init_params gl{VideoTarget::proc, nullptr};
    mpv_render_param gpuArgs[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL)},
                                  {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl},
                                  {MPV_RENDER_PARAM_INVALID, nullptr}};
    mpv_render_param swArgs[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_SW)},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    if (!software && mpv_render_context_create(&renderer, mpv, gpuArgs) < 0)
        software = true;
    if (software && mpv_render_context_create(&renderer, mpv, swArgs) < 0) {
        emit error("视频渲染初始化失败");
        return;
    }
    mpv_render_context_set_update_callback(
        renderer,
        [](void *v) {
            auto self = static_cast<Player *>(v);
            QMetaObject::invokeMethod(self, &Player::updateFrame, Qt::QueuedConnection);
        },
        this);
    if (!delayed.isEmpty()) {
        auto args = delayed;
        delayed.clear();
        command(args);
    }
}
void Player::releaseResources() {
    pendingPicture = false;
    target.detach();
}
void Player::updateFrame() {
    if (isVisible()) {
        update();
        return;
    }
    // During the grace period a hidden tab still plays audio and video. QWidget drops
    // its paint requests. Acknowledge the pending frame so mpv doesn't stall its VO.
    if (!renderer || parked)
        return;
    target.enter();
    auto restore = qScopeGuard([this] { target.leave(); });
    if (!software && !target.makeCurrent())
        return;
    if (!(mpv_render_context_update(renderer) & MPV_RENDER_UPDATE_FRAME))
        return;
    int skip = 1, block = 0;
    mpv_render_param params[] = {{MPV_RENDER_PARAM_SKIP_RENDERING, &skip},
                                 {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    mpv_render_context_render(renderer, params);
}
bool Player::event(QEvent *e) {
    if (e->type() != QEvent::WindowAboutToChangeInternal)
        return QRhiWidget::event(e);
    // Qt 6.8.3 releases the old window's textures and unregisters its cleanup
    // callback here, but retains the raw QRhi pointer until the next paint. A
    // reparented tab can stay hidden until destruction and never receive that paint.
    auto data = static_cast<QRhiWidgetPrivate *>(QWidgetPrivate::get(this));
    const bool releasing = data->rhi && data->rhi != data->offscreenRenderer.rhi();
    const bool handled = QRhiWidget::event(e);
    if (releasing)
        data->rhi = nullptr;
    return handled;
}
void Player::releaseRenderer() {
    if (!renderer)
        return;
    target.enter();
    auto restore = qScopeGuard([this] { target.leave(); });
    if (!software)
        target.makeCurrent();
    mpv_render_context_set_update_callback(renderer, nullptr, nullptr);
    mpv_render_context_free(renderer);
    renderer = nullptr;
}
Player::~Player() {
    if (mpv)
        mpv_set_wakeup_callback(mpv, nullptr, nullptr);
    releaseRenderer();
    if (mpv)
        mpv_terminate_destroy(mpv);
    if (!shotTemp.isEmpty())
        QFile::remove(shotTemp);
}
bool Player::renderPicture(mpv_render_param *args) {
    mpv_render_frame_info frame{};
    if (mpv_render_context_update(renderer) & MPV_RENDER_UPDATE_FRAME)
        mpv_render_context_get_info(renderer, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &frame});
    const auto redraw = MPV_RENDER_FRAME_INFO_REDRAW | MPV_RENDER_FRAME_INFO_REPEAT;
    return mpv_render_context_render(renderer, args) >= 0 &&
           (frame.flags & MPV_RENDER_FRAME_INFO_PRESENT) && !(frame.flags & redraw);
}
void Player::render(QRhiCommandBuffer *cb) {
    if (parked)
        initialize(cb);
    if (!renderer || !colorTexture())
        return;
    const QSize size = colorTexture()->pixelSize();
    int block = 0;
    if (software) {
        if (raster.size() != size)
            raster = QImage(size, QImage::Format_RGBX8888);
        int dims[] = {size.width(), size.height()};
        size_t stride = raster.bytesPerLine();
        mpv_render_param args[] = {{MPV_RENDER_PARAM_SW_SIZE, dims},
                                   {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char *>("rgb0")},
                                   {MPV_RENDER_PARAM_SW_STRIDE, &stride},
                                   {MPV_RENDER_PARAM_SW_POINTER, raster.bits()},
                                   {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                                   {MPV_RENDER_PARAM_INVALID, nullptr}};
        const bool picture = renderPicture(args);
        auto batch = rhi()->nextResourceUpdateBatch();
        batch->uploadTexture(colorTexture(), raster);
        cb->resourceUpdate(batch);
        videoFrames += picture;
        return;
    }
    cb->beginExternal();
    target.enter();
    if (target.beginFrame()) {
        mpv_opengl_fbo fbo{0, size.width(), size.height(), 0};
        int flip = 0;
        mpv_render_param args[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
                                   {MPV_RENDER_PARAM_FLIP_Y, &flip},
                                   {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                                   {MPV_RENDER_PARAM_INVALID, nullptr}};
        pendingPicture = renderPicture(args);
        target.endFrame();
    }
    target.leave();
    if (target.copyTo(colorTexture()) && pendingPicture) {
        ++videoFrames;
        pendingPicture = false;
    }
    cb->endExternal();
}
void Player::setVideoEnabled(bool enabled) {
    setSwitch(video, enabled);
}
void Player::prepareAudioOnly(bool preparing) {
    // During the grace period keep enough native demux history to seed a GOP
    // when the decoder is released. Audio-only playback has its own bounded cache.
    setSwitch(history, preparing);
}
void Player::setSwitch(Switch &option, bool enabled) {
    option.wanted = enabled;
    if (!mpv || option.pending || option.sent == enabled)
        return;
    const char *value = enabled ? option.on : option.off;
    if (mpv_set_property_async(mpv, option.id, option.property, MPV_FORMAT_STRING, &value) >= 0) {
        option.pending = true;
        option.sent = enabled;
    }
}
void Player::drain() {
    if (!mpv)
        return;
    for (;;) {
        auto e = mpv_wait_event(mpv, 0);
        if (e->event_id == MPV_EVENT_NONE)
            break;
        if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto prop = static_cast<mpv_event_property *>(e->data);
            double value = prop->format == MPV_FORMAT_DOUBLE && prop->data ? *static_cast<double *>(prop->data) : 0;
            if (e->reply_userdata == 51)
                clockSeconds = value;
            else if (e->reply_userdata == 52)
                durationSeconds = value;
            else if (e->reply_userdata == 54)
                pauseState = prop->format == MPV_FORMAT_FLAG && prop->data && *static_cast<int *>(prop->data);
            else if (e->reply_userdata == 55)
                decodedHeight = prop->format == MPV_FORMAT_INT64 && prop->data ? *static_cast<int64_t *>(prop->data) : 0;
        }
        if (e->event_id == MPV_EVENT_PLAYBACK_RESTART)
            emit restarted();
        if (e->event_id == MPV_EVENT_SET_PROPERTY_REPLY &&
            (e->reply_userdata == video.id || e->reply_userdata == history.id)) {
            auto &option = e->reply_userdata == video.id ? video : history;
            option.pending = false;
            const bool completed = option.sent;
            if (e->error < 0)
                option.sent = !completed;
            // libmpv may reorder asynchronous property writes. Issue only the latest
            // desired change after the prior one has completed.
            if (option.wanted != completed) {
                setSwitch(option, option.wanted);
            } else if (e->error >= 0 && option.id == video.id && !completed && !isVisible()) {
                prepareAudioOnly(false);
                if (renderer && !software && !parked) {
                    target.park();
                    pendingPicture = false;
                    parked = true;
                }
            }
        }
        if (e->event_id == MPV_EVENT_FILE_LOADED)
            emit loaded();
        if (e->event_id == MPV_EVENT_END_FILE) {
            auto end = static_cast<mpv_event_end_file *>(e->data);
            if (end->reason == MPV_END_FILE_REASON_ERROR)
                emit error(QString("播放失败 · ") + mpv_error_string(end->error));
        }
        if (e->event_id == MPV_EVENT_COMMAND_REPLY && e->reply_userdata == 17)
            finishScreenshot(e->error >= 0);
    }
}
bool Player::command(QByteArrayList args, quint64 id) {
    if (!mpv)
        return false;
    if (args.value(0) == "loadfile" && !renderer) {
        delayed = args;
        return true;
    }
    QList<const char *> a;
    for (auto &v : args)
        a << v.constData();
    a << nullptr;
    return mpv_command_async(mpv, id, a.data()) >= 0;
}
void Player::property(const char *k, QString v) {
    if (mpv && mpv_set_property_string(mpv, k, v.toUtf8().constData()) >= 0 && !std::strcmp(k, "pause"))
        pauseState = v == "yes";
}
QString Player::string(const char *k) const {
    if (!mpv)
        return {};
    auto p = mpv_get_property_string(mpv, k);
    QString s = QString::fromUtf8(p ? p : "");
    mpv_free(p);
    return s;
}
double Player::number(const char *k) const {
    if (!std::strcmp(k, "time-pos"))
        return clockSeconds;
    if (!std::strcmp(k, "duration"))
        return durationSeconds;
    if (!std::strcmp(k, "video-params/h"))
        return decodedHeight;
    double v = 0;
    if (mpv)
        mpv_get_property(mpv, k, MPV_FORMAT_DOUBLE, &v);
    return v;
}
bool Player::paused() const {
    return pauseState;
}
void Player::live(qint64 ms) {
    auto c = ring->locate(ms);
    startTime = c.time;
    // The hub supplies a complete FLV header and codec configuration at every entry point.
    command({"loadfile", "biliring://source/" + QByteArray::number(ms), "replace", "-1",
             "demuxer=lavf,demuxer-lavf-format=flv,demuxer-lavf-analyzeduration=0.2,demuxer-lavf-probesize=524288"});
    property("pause", "no");
}
void Player::open(QString file) {
    command({"loadfile", file.toUtf8(), "replace", "-1", "cache=no,demuxer-readahead-secs=0.15"});
}
void Player::screenshot(QString p) {
    if (!shot.isEmpty())
        return;
    const QFileInfo destination(p);
    {
        QTemporaryFile output(destination.dir().filePath("." + productName + "-XXXXXX." + destination.suffix()));
        if (!output.open()) {
            emit error("无法写入截图目录");
            return;
        }
        output.setAutoRemove(false);
        shotTemp = output.fileName();
    }
    shot = std::move(p);
    if (!command({"screenshot-to-file", shotTemp.toUtf8(), "video"}, 17))
        finishScreenshot(false);
}
void Player::finishScreenshot(bool encoded) {
    const auto staged = std::exchange(shotTemp, {});
    const QFileInfo preferred(std::exchange(shot, {}));
    if (staged.isEmpty())
        return;
    if (encoded) {
        auto destination = preferred.filePath();
        for (int i = 1;; ++i) {
            if (QFile::rename(staged, destination)) {
                emit captured(destination);
                return;
            }
            if (!QFileInfo::exists(destination))
                break;
            destination = preferred.dir().filePath(preferred.completeBaseName() +
                QString("_%1.").arg(i, 2, 10, QChar('0')) + preferred.suffix());
        }
    }
    QFile::remove(staged);
    emit error(encoded ? "无法保存截图" : "当前没有可截取的视频帧");
}
void Player::mouseMoveEvent(QMouseEvent *e) {
    emit moved();
    QRhiWidget::mouseMoveEvent(e);
}
