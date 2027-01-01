#include "video_target.h"
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>
#include <d3d11_1.h>
#include <QScopeGuard>
#include <d3d10.h>
#include <dxgi1_3.h>
#include <wrl/client.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>

using Microsoft::WRL::ComPtr;
namespace {
struct Display {
    ComPtr<ID3D11Device> device;
    EGLDeviceEXT eglDevice = EGL_NO_DEVICE_EXT;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    LUID adapterId{};
    ComPtr<ID3D11DeviceContext1> immediate;
    ComPtr<ID3DDeviceContextState> angleState, savedState;
    unsigned depth = 0;
    void enter() {
        if (depth++ == 0 && immediate)
            immediate->SwapDeviceContextState(angleState.Get(), &savedState);
    }
    void leave() {
        if (--depth == 0 && immediate) {
            immediate->SwapDeviceContextState(savedState.Get(), angleState.ReleaseAndGetAddressOf());
            savedState.Reset();
        }
    }

    bool open(ID3D11Device *qtDevice, IDXGIAdapter *adapter, LUID luid) {
        adapterId = luid;
        ComPtr<ID3D11Device1> qt;
        auto level = qtDevice->GetFeatureLevel();
        if (SUCCEEDED(qtDevice->QueryInterface(IID_PPV_ARGS(&qt))) &&
            SUCCEEDED(qt->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device),
                                                   nullptr, &angleState))) {
            device = qtDevice;
            qt->GetImmediateContext1(&immediate);
        } else {
            const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
            if (FAILED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0,
                                         D3D11_SDK_VERSION, &device, nullptr, nullptr)))
                return false;
        }
        enter();
        auto restore = qScopeGuard([this] { leave(); });
        ComPtr<ID3D11DeviceContext> base;
        device->GetImmediateContext(&base);
        ComPtr<ID3D10Multithread> threads;
        if (SUCCEEDED(base.As(&threads)))
            threads->SetMultithreadProtected(TRUE);
        auto create =
            reinterpret_cast<PFNEGLCREATEDEVICEANGLEPROC>(eglGetProcAddress("eglCreateDeviceANGLE"));
        auto platform =
            reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
        if (!create || !platform)
            return false;
        eglDevice = create(EGL_D3D11_DEVICE_ANGLE, device.Get(), nullptr);
        if (eglDevice == EGL_NO_DEVICE_EXT)
            return false;
        display = platform(EGL_PLATFORM_DEVICE_EXT, eglDevice, nullptr);
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr))
            return false;
        if (qEnvironmentVariableIsSet("BILILIVE_GPU_DIAGNOSTICS"))
            qInfo("EGL display extensions: %s", eglQueryString(display, EGL_EXTENSIONS));
        const EGLint attributes[] = {EGL_SURFACE_TYPE,
                                     EGL_PBUFFER_BIT,
                                     EGL_RENDERABLE_TYPE,
                                     EGL_OPENGL_ES3_BIT,
                                     EGL_RED_SIZE,
                                     8,
                                     EGL_GREEN_SIZE,
                                     8,
                                     EGL_BLUE_SIZE,
                                     8,
                                     EGL_ALPHA_SIZE,
                                     8,
                                     EGL_NONE};
        EGLint count = 0;
        return eglChooseConfig(display, attributes, &config, 1, &count) && count == 1;
    }
    ~Display() {
        enter();
        auto restore = qScopeGuard([this] { leave(); });
        if (display != EGL_NO_DISPLAY)
            eglTerminate(display);
        if (eglDevice != EGL_NO_DEVICE_EXT) {
            auto release =
                reinterpret_cast<PFNEGLRELEASEDEVICEANGLEPROC>(eglGetProcAddress("eglReleaseDeviceANGLE"));
            if (release)
                release(eglDevice);
        }
    }
};

std::shared_ptr<Display> displayFor(ID3D11Device *device) {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetDesc(&desc)))
        return {};
    // All presentation calls run on Qt's GUI thread.
    static std::weak_ptr<Display> last;
    auto shared = last.lock();
    if (shared && shared->adapterId.HighPart == desc.AdapterLuid.HighPart &&
        shared->adapterId.LowPart == desc.AdapterLuid.LowPart)
        return shared;
    shared = std::make_shared<Display>();
    if (!shared->open(device, adapter.Get(), desc.AdapterLuid))
        return {};
    last = shared;
    return shared;
}
} // namespace

struct VideoTarget::Data {
    std::shared_ptr<Display> gpu;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    ComPtr<ID3D11Texture2D> texture, readTexture;
    ComPtr<IDXGIKeyedMutex> writeMutex, readMutex;
    ComPtr<ID3D11DeviceContext> external;
    ID3D11Device *consumer = nullptr;
    QSize size;
    HANDLE handle = nullptr; // A legacy DXGI handle owned by the texture.
    bool ready = false;
    bool direct = false;

    void detach() {
        readMutex.Reset();
        readTexture.Reset();
        external.Reset();
        consumer = nullptr;
    }
    void releaseTexture() {
        detach();
        if (surface != EGL_NO_SURFACE) {
            eglMakeCurrent(gpu->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(gpu->display, surface);
            surface = EGL_NO_SURFACE;
        }
        writeMutex.Reset();
        texture.Reset();
        handle = nullptr;
        size = {};
        ready = false;
        direct = false;
    }
    bool allocate(QSize pixels, ID3D11Texture2D *destination) {
        releaseTexture();
        const EGLint attrs[] = {EGL_NONE};
        if (destination) {
            surface = eglCreatePbufferFromClientBuffer(gpu->display, EGL_D3D_TEXTURE_ANGLE, destination,
                                                       gpu->config, attrs);
            if (surface != EGL_NO_SURFACE) {
                texture = destination;
                direct = true;
                size = pixels;
                return true;
            }
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = pixels.width();
        desc.Height = pixels.height();
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        ComPtr<IDXGIResource> shared;
        if (FAILED(gpu->device->CreateTexture2D(&desc, nullptr, &texture)) || FAILED(texture.As(&shared)) ||
            FAILED(shared->GetSharedHandle(&handle)) || FAILED(texture.As(&writeMutex)))
            return false;
        surface = eglCreatePbufferFromClientBuffer(gpu->display, EGL_D3D_TEXTURE_ANGLE, texture.Get(),
                                                   gpu->config, attrs);
        if (surface == EGL_NO_SURFACE)
            return false;
        size = pixels;
        return true;
    }
    ~Data() {
        if (gpu)
            gpu->enter();
        releaseTexture();
        if (context != EGL_NO_CONTEXT)
            eglDestroyContext(gpu->display, context);
        if (gpu)
            gpu->leave();
    }
};
VideoTarget::VideoTarget() : d(std::make_unique<Data>()) {}
VideoTarget::~VideoTarget() = default;
bool VideoTarget::attach(QRhi *rhi, QRhiTexture *target) {
    if (!rhi || !target || rhi->backend() != QRhi::D3D11)
        return false;
    auto native = static_cast<const QRhiD3D11NativeHandles *>(rhi->nativeHandles());
    auto device = static_cast<ID3D11Device *>(native->dev);
    if (!d->gpu) {
        d->gpu = displayFor(device);
        if (!d->gpu)
            return false;
    }
    d->gpu->enter();
    auto restore = qScopeGuard([this] { d->gpu->leave(); });
    if (d->context == EGL_NO_CONTEXT) {
        const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        if (!eglBindAPI(EGL_OPENGL_ES_API))
            return false;
        d->context = eglCreateContext(d->gpu->display, d->gpu->config, EGL_NO_CONTEXT, attrs);
        if (d->context == EGL_NO_CONTEXT)
            return false;
    }
    auto dest = device == d->gpu->device.Get()
                    ? reinterpret_cast<ID3D11Texture2D *>(target->nativeTexture().object)
                    : nullptr;
    if (target->pixelSize() != d->size || (d->direct && dest != d->texture.Get())) {
        if (!d->allocate(target->pixelSize(), dest))
            return false;
    }
    if (d->direct)
        return makeCurrent();
    if (d->consumer != device) {
        d->detach();
        if (FAILED(device->OpenSharedResource(d->handle, IID_PPV_ARGS(&d->readTexture))) ||
            FAILED(d->readTexture.As(&d->readMutex)))
            return false;
        device->GetImmediateContext(&d->external);
        d->consumer = device;
    }
    return makeCurrent();
}
bool VideoTarget::makeCurrent() const {
    return d->surface != EGL_NO_SURFACE &&
           eglMakeCurrent(d->gpu->display, d->surface, d->surface, d->context);
}
void VideoTarget::enter() {
    if (d->gpu)
        d->gpu->enter();
}
void VideoTarget::leave() {
    if (d->gpu)
        d->gpu->leave();
}
bool VideoTarget::beginFrame() {
    return !d->ready && makeCurrent() && (d->direct || d->writeMutex->AcquireSync(0, 5) == S_OK);
}
void VideoTarget::endFrame() {
    using Flush = void(APIENTRY *)();
    static const auto flush = reinterpret_cast<Flush>(proc(nullptr, "glFlush"));
    if (flush)
        flush();
    if (!d->direct)
        d->ready = SUCCEEDED(d->writeMutex->ReleaseSync(1));
}
bool VideoTarget::copyTo(QRhiTexture *destination) {
    if (d->direct)
        return true;
    if (!d->ready || !d->readMutex || !destination || d->readMutex->AcquireSync(1, 5) != S_OK)
        return false;
    auto texture = reinterpret_cast<ID3D11Texture2D *>(destination->nativeTexture().object);
    if (texture) {
        d->external->CopyResource(texture, d->readTexture.Get());
        d->external->Flush();
    }
    d->readMutex->ReleaseSync(0);
    d->ready = false;
    return texture != nullptr;
}
void VideoTarget::detach() {
    d->detach();
}
void VideoTarget::park() {
    if (!d->gpu || d->context == EGL_NO_CONTEXT || d->size.isEmpty())
        return;
    enter();
    auto restore = qScopeGuard([this] { leave(); });
    d->releaseTexture();
    const EGLint attrs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    d->surface = eglCreatePbufferSurface(d->gpu->display, d->gpu->config, attrs);
    ComPtr<IDXGIDevice3> dxgi;
    if (SUCCEEDED(d->gpu->device.As(&dxgi)))
        dxgi->Trim();
}
void *VideoTarget::proc(void *, const char *name) {
    if (auto address = eglGetProcAddress(name))
        return reinterpret_cast<void *>(address);
    auto module = GetModuleHandleW(L"libGLESv2.dll");
    return module ? reinterpret_cast<void *>(GetProcAddress(module, name)) : nullptr;
}
