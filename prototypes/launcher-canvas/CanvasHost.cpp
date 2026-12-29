#include "CanvasHost.hpp"

#include "CanvasPolicy.hpp"

#include <QDir>
#include <QFileInfo>
#include <QDebug>
#include <QPointer>

#include <Windows.h>
#include <WebView2.h>
#include <wrl.h>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {

QString fromWideString(LPWSTR value)
{
    const QString result = value == nullptr ? QString{} : QString::fromWCharArray(value);
    CoTaskMemFree(value);
    return result;
}

QString errorMessage(const QString &operation, HRESULT result)
{
    return QStringLiteral("%1 failed (0x%2)").arg(operation).arg(static_cast<quint32>(result), 8, 16, QLatin1Char('0'));
}

} // namespace

CanvasHost::CanvasHost(QUrl address, QString profileDirectory, bool running, QObject *parent)
    : QObject(parent), address_(std::move(address)), profileDirectory_(std::move(profileDirectory))
{
    if (profileDirectory_.isEmpty()) {
        temporaryProfile_ = std::make_unique<QTemporaryDir>(
            QDir::temp().filePath(QStringLiteral("LauncherCanvasHost-XXXXXX")));
        if (temporaryProfile_->isValid())
            profileDirectory_ = temporaryProfile_->path();
    }
    window_ = new QWindow;
    window_->setFlags(Qt::FramelessWindowHint);
    connect(window_, &QWindow::widthChanged, this, &CanvasHost::updateBounds);
    connect(window_, &QWindow::heightChanged, this, &CanvasHost::updateBounds);
    connect(window_, &QWindow::visibleChanged, this, &CanvasHost::updateBounds);
    setRunning(running);
}

CanvasHost::~CanvasHost()
{
    ++generation_;
    closeController();
    if (environment_ != nullptr) {
        environment_->Release();
        environment_ = nullptr;
    }
    delete window_;
}

void CanvasHost::setEventLogPath(QString path)
{
    eventLogPath_ = std::move(path);
    logEvent(QStringLiteral("state"), running_ ? QStringLiteral("running") : QStringLiteral("stopped"));
}

QWindow *CanvasHost::webWindow() const { return window_; }
bool CanvasHost::running() const { return running_; }
QString CanvasHost::address() const { return address_.toString(QUrl::FullyEncoded); }
QString CanvasHost::message() const { return message_; }

void CanvasHost::setRunning(bool running)
{
    if (running && !CanvasPolicy::isAllowedAddress(address_)) {
        setMessage(QStringLiteral("运行地址必须是无凭据的 http://localhost 或 http://127.0.0.1 地址。"));
        running = false;
    }
    if (running_ == running)
        return;

    running_ = running;
    ++generation_;
    emit runningChanged();
    logEvent(QStringLiteral("running"), running_ ? QStringLiteral("true") : QStringLiteral("false"));

    if (!running_) {
        if (webView_ != nullptr)
            webView_->Stop();
        closeController();
        window_->setVisible(false);
        setMessage(QStringLiteral("ComfyUI 已停止。"));
        return;
    }

    if (profileDirectory_.isEmpty()) {
        setMessage(QStringLiteral("独立 WebView2 profile 路径为空。"));
        running_ = false;
        emit runningChanged();
        return;
    }
    if (!QDir().mkpath(profileDirectory_)) {
        setMessage(QStringLiteral("无法创建独立 WebView2 profile 目录。"));
        running_ = false;
        emit runningChanged();
        return;
    }

    window_->setVisible(true);
    setMessage(QStringLiteral("正在连接 %1").arg(address()));
    createController(generation_);
}

void CanvasHost::setAddress(const QString &address)
{
    const QUrl candidate(address, QUrl::StrictMode);
    if (!CanvasPolicy::isAllowedAddress(candidate)) {
        if (running_)
            setRunning(false);
        if (!address_.isEmpty()) {
            address_.clear();
            emit addressChanged();
        }
        setMessage(QStringLiteral("地址无效，只允许 http://localhost 或 http://127.0.0.1，且不能包含凭据。"));
        return;
    }
    if (candidate == address_)
        return;

    const bool wasRunning = running_;
    if (wasRunning)
        setRunning(false);
    address_ = candidate;
    emit addressChanged();
    if (wasRunning)
        setRunning(true);
}

void CanvasHost::setMessage(QString message)
{
    if (message_ == message)
        return;
    message_ = std::move(message);
    emit messageChanged();
}

void CanvasHost::logEvent(const QString &kind, const QString &detail)
{
    if (eventLogPath_.isEmpty())
        return;
    QFile file(eventLogPath_);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    QTextStream stream(&file);
    QString safeDetail = detail;
    safeDetail.replace(QLatin1Char('\t'), QLatin1Char(' '));
    safeDetail.replace(QLatin1Char('\r'), QLatin1Char(' '));
    safeDetail.replace(QLatin1Char('\n'), QLatin1Char(' '));
    stream << kind << '\t' << safeDetail << '\n';
}

void CanvasHost::updateBounds()
{
    if (controller_ == nullptr || !running_ || !window_->isVisible())
        return;
    RECT bounds{};
    if (GetClientRect(reinterpret_cast<HWND>(window_->winId()), &bounds))
        controller_->put_Bounds(bounds);
    controller_->put_IsVisible(TRUE);
}

void CanvasHost::createController(quint64 generation)
{
    QPointer<CanvasHost> self(this);
    const auto profilePath = QDir::toNativeSeparators(QFileInfo(profileDirectory_).absoluteFilePath()).toStdWString();
    const HRESULT result = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, profilePath.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [self, generation](HRESULT status, ICoreWebView2Environment *environment) -> HRESULT {
                if (!self || generation != self->generation_ || !self->running_)
                    return S_OK;
                if (FAILED(status) || environment == nullptr) {
                    self->setRunning(false);
                    self->setMessage(errorMessage(QStringLiteral("WebView2 环境初始化"), status));
                    return S_OK;
                }

                environment->AddRef();
                if (self->environment_ != nullptr)
                    self->environment_->Release();
                self->environment_ = environment;
                const HRESULT controllerResult = self->environment_->CreateCoreWebView2Controller(
                    reinterpret_cast<HWND>(self->window_->winId()),
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [self, generation](HRESULT controllerStatus, ICoreWebView2Controller *controller) -> HRESULT {
                            if (!self) {
                                if (controller != nullptr)
                                    controller->Close();
                                return S_OK;
                            }
                            if (generation != self->generation_ || !self->running_) {
                                if (controller != nullptr)
                                    controller->Close();
                                return S_OK;
                            }
                            if (FAILED(controllerStatus) || controller == nullptr) {
                                self->setRunning(false);
                                self->setMessage(errorMessage(QStringLiteral("WebView2 控制器创建"), controllerStatus));
                                return S_OK;
                            }

                            controller->AddRef();
                            self->controller_ = controller;
                            const HRESULT coreResult = self->controller_->get_CoreWebView2(&self->webView_);
                            if (FAILED(coreResult) || self->webView_ == nullptr) {
                                self->setRunning(false);
                                self->setMessage(errorMessage(QStringLiteral("取得 WebView2 实例"), coreResult));
                                return S_OK;
                            }
                            if (!self->attachEvents(generation)) {
                                self->setRunning(false);
                                self->setMessage(QStringLiteral("WebView2 安全事件注册不完整，已取消导航。"));
                                return S_OK;
                            }
                            self->updateBounds();
                            const auto target = self->address_.toString(QUrl::FullyEncoded).toStdWString();
                            const HRESULT navigationResult = self->webView_->Navigate(target.c_str());
                            if (FAILED(navigationResult))
                                self->setMessage(errorMessage(QStringLiteral("ComfyUI 导航"), navigationResult));
                            return S_OK;
                        }).Get());
                if (FAILED(controllerResult)) {
                    self->setRunning(false);
                    self->setMessage(errorMessage(QStringLiteral("WebView2 控制器请求"), controllerResult));
                }
                return S_OK;
            }).Get());
    if (FAILED(result)) {
        setRunning(false);
        setMessage(errorMessage(QStringLiteral("WebView2 环境请求"), result));
    }
}

bool CanvasHost::attachEvents(quint64 generation)
{
    QPointer<CanvasHost> self(this);
    const HRESULT navigationResult = webView_->add_NavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>(
            [self, generation](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                if (!self)
                    return S_OK;
                if (generation != self->generation_ || !self->running_) {
                    args->put_Cancel(TRUE);
                    return S_OK;
                }
                LPWSTR uri = nullptr;
                args->get_Uri(&uri);
                bool cancel = false;
                self->handleNavigation(fromWideString(uri), true, &cancel);
                args->put_Cancel(cancel ? TRUE : FALSE);
                return S_OK;
            }).Get(), &navigationToken_);
    if (FAILED(navigationResult))
        setMessage(errorMessage(QStringLiteral("主框架导航策略注册"), navigationResult));

    const HRESULT frameResult = webView_->add_FrameNavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>(
            [self, generation](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                if (!self || generation != self->generation_ || !self->running_) {
                    args->put_Cancel(TRUE);
                    return S_OK;
                }
                LPWSTR uri = nullptr;
                args->get_Uri(&uri);
                bool cancel = false;
                self->handleNavigation(fromWideString(uri), false, &cancel);
                args->put_Cancel(cancel ? TRUE : FALSE);
                return S_OK;
            }).Get(), &frameNavigationToken_);
    if (FAILED(frameResult))
        setMessage(errorMessage(QStringLiteral("子框架导航策略注册"), frameResult));

    const HRESULT newWindowResult = webView_->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [self, generation](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
                args->put_Handled(TRUE);
                if (!self || generation != self->generation_ || !self->running_)
                    return S_OK;
                LPWSTR uri = nullptr;
                if (SUCCEEDED(args->get_Uri(&uri))) {
                    const QUrl target(fromWideString(uri), QUrl::StrictMode);
                    if (CanvasPolicy::isExternalHttp(target)) {
                        self->logEvent(QStringLiteral("new-window-http"), target.toString(QUrl::FullyEncoded));
                        emit self->externalNavigationRequested(target.toString(QUrl::FullyEncoded));
                    } else {
                        self->logEvent(QStringLiteral("new-window-blocked"), target.scheme());
                    }
                }
                return S_OK;
            }).Get(), &newWindowToken_);
    if (FAILED(newWindowResult))
        setMessage(errorMessage(QStringLiteral("新窗口策略注册"), newWindowResult));

    const HRESULT permissionResult = webView_->add_PermissionRequested(
        Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [self, generation](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *args) -> HRESULT {
                COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
                LPWSTR uri = nullptr;
                args->get_PermissionKind(&kind);
                args->get_Uri(&uri);
                const QUrl requester(fromWideString(uri), QUrl::StrictMode);
                bool allow = self && generation == self->generation_ && self->running_
                    && kind == COREWEBVIEW2_PERMISSION_KIND_LOOPBACK_NETWORK
                    && CanvasPolicy::canGrantLoopbackNetwork(requester, self->address_, self->running_);
                ComPtr<ICoreWebView2PermissionRequestedEventArgs3> extendedArgs;
                const HRESULT extendedResult = args->QueryInterface(IID_PPV_ARGS(&extendedArgs));
                if (allow && FAILED(extendedResult))
                    allow = false;
                if (SUCCEEDED(extendedResult))
                    extendedArgs->put_SavesInProfile(FALSE);
                args->put_State(allow ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);
                if (self) {
                    self->logEvent(QStringLiteral("permission"),
                        QStringLiteral("kind=%1 origin=%2 result=%3")
                            .arg(static_cast<int>(kind))
                            .arg(requester.toString(QUrl::FullyEncoded))
                            .arg(allow ? QStringLiteral("allow") : QStringLiteral("deny")));
                }
                return S_OK;
            }).Get(), &permissionToken_);
    if (FAILED(permissionResult))
        setMessage(errorMessage(QStringLiteral("权限策略注册"), permissionResult));

    const HRESULT completedResult = webView_->add_NavigationCompleted(
        Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [self, generation](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
                if (!self || generation != self->generation_ || !self->running_)
                    return S_OK;
                BOOL success = FALSE;
                args->get_IsSuccess(&success);
                if (success) {
                    self->setMessage(QStringLiteral("ComfyUI 页面已加载。"));
                    self->logEvent(QStringLiteral("navigation-complete"), QStringLiteral("success"));
                } else {
                    COREWEBVIEW2_WEB_ERROR_STATUS status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                    args->get_WebErrorStatus(&status);
                    self->setMessage(QStringLiteral("ComfyUI 页面加载失败（WebView2 错误 %1）。").arg(static_cast<int>(status)));
                    self->logEvent(QStringLiteral("navigation-complete"), QStringLiteral("error=%1").arg(static_cast<int>(status)));
                }
                return S_OK;
            }).Get(), &navigationCompletedToken_);
    if (FAILED(completedResult))
        setMessage(errorMessage(QStringLiteral("导航完成事件注册"), completedResult));

    if (FAILED(navigationResult) || FAILED(frameResult) || FAILED(newWindowResult)
        || FAILED(permissionResult) || FAILED(completedResult))
        return false;
    return true;
}

void CanvasHost::handleNavigation(const QString &url, bool isMainFrame, bool *cancel)
{
    const QUrl target(url, QUrl::StrictMode);
    if (CanvasPolicy::canNavigate(target, address_, running_))
        return;

    *cancel = true;
    if (CanvasPolicy::isExternalHttp(target)) {
        logEvent(isMainFrame ? QStringLiteral("main-frame-external") : QStringLiteral("sub-frame-external"),
            target.toString(QUrl::FullyEncoded));
        emit externalNavigationRequested(target.toString(QUrl::FullyEncoded));
    } else {
        logEvent(isMainFrame ? QStringLiteral("main-frame-blocked") : QStringLiteral("sub-frame-blocked"), target.scheme());
    }
    setMessage(isMainFrame ? QStringLiteral("已拦截站外页面导航。") : QStringLiteral("已拦截框架中的站外导航。"));
}

void CanvasHost::closeController()
{
    if (webView_ != nullptr) {
        webView_->remove_NavigationStarting(navigationToken_);
        webView_->remove_FrameNavigationStarting(frameNavigationToken_);
        webView_->remove_NewWindowRequested(newWindowToken_);
        webView_->remove_PermissionRequested(permissionToken_);
        webView_->remove_NavigationCompleted(navigationCompletedToken_);
        webView_->Release();
        webView_ = nullptr;
    }
    if (controller_ != nullptr) {
        controller_->put_IsVisible(FALSE);
        controller_->Close();
        controller_->Release();
        controller_ = nullptr;
    }
}
