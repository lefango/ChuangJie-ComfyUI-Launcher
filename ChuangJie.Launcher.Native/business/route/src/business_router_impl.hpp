#pragma once

#include "cj/business/route/business_router.hpp"

#include "cj/business/ai/ai_service.hpp"
#include "cj/business/extensions/extension_manager.hpp"
#include "cj/business/media/media_library.hpp"
#include "cj/business/models/models.hpp"
#include "cj/business/sharing/share_service.hpp"
#include "cj/business/sharing/share_tunnel.hpp"
#include "cj/business/tela/tela_service.hpp"

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMutex>
#include <QObject>
#include <QMetaObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVector>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>
#include <QCoreApplication>

namespace cj::business::route::detail {

// Runs arbitrary tasks on a dedicated QThread with a Qt event loop. Qt network
// and process services require an event dispatcher, while the Native ABI may
// call dispatch() from plain worker threads.
class QtWorker final {
public:
    explicit QtWorker(const QString& name = QString())
    {
        if (!QCoreApplication::instance() || QCoreApplication::closingDown())
            throw std::runtime_error("Business services require an active QCoreApplication");
        thread_ = QThread::create([this] { runLoop(); });
        if (!name.isEmpty())
            thread_->setObjectName(name);
        thread_->start();
        std::unique_lock lock(mutex_);
        readyCv_.wait(lock, [this] { return ready_ || failed_; });
        if (failed_)
            throw std::runtime_error("unable to start business Qt worker thread");
    }

    ~QtWorker() { stop(); }

    QtWorker(const QtWorker&) = delete;
    QtWorker& operator=(const QtWorker&) = delete;

    bool onWorkerThread() const noexcept
    {
        return thread_ != nullptr && QThread::currentThread() == thread_;
    }

    template <class F>
    auto invoke(F&& function) -> std::invoke_result_t<F>
    {
        using Result = std::invoke_result_t<F>;
        if (onWorkerThread())
            return function();

        QObject* context = nullptr;
        {
            std::lock_guard lock(mutex_);
            context = context_;
        }
        if (context == nullptr)
            throw std::runtime_error("business Qt worker is not running");

        auto promise = std::make_shared<std::promise<Result>>();
        auto future = promise->get_future();
        auto task = std::make_shared<std::function<void()>>(
            [fn = std::forward<F>(function), promise]() mutable {
                try {
                    if constexpr (std::is_void_v<Result>) {
                        fn();
                        promise->set_value();
                    } else {
                        promise->set_value(fn());
                    }
                } catch (...) {
                    promise->set_exception(std::current_exception());
                }
            });
        const bool posted = QMetaObject::invokeMethod(
            context, [task] { (*task)(); }, Qt::QueuedConnection);
        if (!posted)
            throw std::runtime_error("unable to queue business Qt task");
        return future.get();
    }

    void stop()
    {
        if (thread_ == nullptr)
            return;
        if (thread_->isRunning()) {
            try {
                invoke([] {});
            } catch (...) {
            }
            thread_->quit();
            if (!thread_->wait(30'000)) {
                thread_->requestInterruption();
                thread_->quit();
                if (!thread_->wait(5'000)) {
                    thread_->terminate();
                    thread_->wait();
                }
            }
        }
        delete thread_;
        thread_ = nullptr;
    }

private:
    void runLoop()
    {
        QObject context;
        {
            std::lock_guard lock(mutex_);
            context_ = &context;
            ready_ = true;
        }
        readyCv_.notify_all();
        QEventLoop loop;
        loop_ = &loop;
        loop.exec();
        loop_ = nullptr;
        {
            std::lock_guard lock(mutex_);
            context_ = nullptr;
        }
    }

    QThread* thread_ = nullptr;
    QObject* context_ = nullptr;
    QEventLoop* loop_ = nullptr;
    mutable std::mutex mutex_;
    std::condition_variable readyCv_;
    bool ready_ = false;
    bool failed_ = false;
};

struct TelaRuntime final {
    QString installationRoot;
    QString modelsRoot;
    cj::tela::QtTelaHttpPort http;
    cj::tela::QtTelaProcessPort process;
    cj::tela::QtTelaDownloadPort downloads;
    cj::tela::LocalTelaServer server{http, process};
    cj::tela::TelaUpdateService updates;
    cj::tela::TelaService service;
    QVector<cj::tela::TelaReleaseAsset> releases;
    QVector<cj::tela::TelaManagedVersion> installed;
    bool recovered = false;

    TelaRuntime(QString root, QString modelsPath)
        : installationRoot(std::move(root)),
          modelsRoot(std::move(modelsPath)),
          updates(installationRoot, downloads, process, http, {}),
          service(installationRoot, modelsRoot, updates, server, http,
                  cj::tela::TelaServiceOptions{.mediaTools = &process})
    {
    }
};

struct ShareRuntime final {
    QString appRoot;
    QString installationRoot;
    QString dataRoot;
    QString toolsRoot;
    QString logsRoot;
    QString libraryRoot;
    QString shareStaticRoot;
    QString cacheDirectory;
    QString staticDirectory;
    cj::sharing::ShareService* service = nullptr;
    cj::sharing::ShareTunnel primaryTunnel;
    QMutex routesMutex;
    QUrl primaryAddress;
    QVector<QUrl> relayAddresses;
    QString networkError;
    cj::sharing::TunnelDistribution distribution;
    QString distributionError;
    bool started = false;

    cj::sharing::ShareRoutes routes()
    {
        QMutexLocker lock(&routesMutex);
        return cj::sharing::ShareRoutes{primaryAddress, relayAddresses};
    }

    void setPrimary(const QUrl& address)
    {
        QMutexLocker lock(&routesMutex);
        primaryAddress = address;
    }
};

struct ExtensionRuntime final {
    cj::business::extensions::ExtensionHostOptions options;
    cj::business::extensions::ExtensionManager* manager = nullptr;
    QMutex eventMutex;
    QString eventRequestId;
    std::function<void(const QJsonObject&)> eventSink;
    bool started = false;
    QString activeInternalRequestId;
    QString activeCommandId;
    std::shared_ptr<std::atomic_bool> activeCancel;
};

struct Impl;

struct DispatchScope final {
    Impl& impl;
    const cj::native::BusinessContext& context;
    QString requestId;
    QString command;
    QString environmentId;
    std::shared_ptr<std::atomic_bool> flag;

    DispatchScope(Impl& implValue, const cj::native::BusinessContext& contextValue);
    ~DispatchScope();

    DispatchScope(const DispatchScope&) = delete;
    DispatchScope& operator=(const DispatchScope&) = delete;

    bool cancelled() const noexcept
    {
        return flag != nullptr && flag->load(std::memory_order_relaxed);
    }

    void publishEvent(QJsonObject event) const;
    void logLine(const QString& message) const;
};

struct Impl {
    Impl();
    ~Impl();

    QJsonObject dispatch(const cj::native::BusinessContext& context);
    void cancelAll();
    void shutdown();

    // Shared state.
    std::mutex modelMutex;
    std::mutex activeMutex;
    std::vector<std::shared_ptr<std::atomic_bool>> activeFlags;
    std::mutex telaJobMutex;
    std::shared_ptr<std::atomic_bool> activeTelaToken;
    QString activeTelaJobId;
    std::atomic_bool telaRenderInFlight{false};
    std::atomic_bool shutdownRequested{false};

    std::mutex workerMutex;
    std::unique_ptr<QtWorker> qtWorker;
    std::unique_ptr<QtWorker> extensionWorker;
    std::unique_ptr<TelaRuntime> tela;
    std::unique_ptr<ShareRuntime> shares;
    std::unique_ptr<ExtensionRuntime> extensions;
    QString runtimePathsKey;

    QtWorker& qt();
    QtWorker& ext();
    void ensureRuntimes(const cj::native::BusinessContext& context);

    // Handlers.
    QJsonObject handleLora(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleModelsMove(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleMaterials(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleOutput(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleAi(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleAiAgents(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleTela(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleShares(const DispatchScope& scope, const cj::native::BusinessContext& context);
    QJsonObject handleExtensions(const DispatchScope& scope, const cj::native::BusinessContext& context);
};

// JSON helpers shared by handlers.
inline QJsonValue valueInsensitive(const QJsonObject& object, const QString& key)
{
    const QJsonValue direct = object.value(key);
    if (!direct.isUndefined())
        return direct;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().compare(key, Qt::CaseInsensitive) == 0)
            return it.value();
    }
    return QJsonValue(QJsonValue::Undefined);
}

inline QString stringValue(const QJsonObject& object, const QString& key,
    const QString& fallback = {})
{
    const QJsonValue value = valueInsensitive(object, key);
    return value.isString() ? value.toString() : fallback;
}

inline bool boolValue(const QJsonObject& object, const QString& key, bool fallback = false)
{
    const QJsonValue value = valueInsensitive(object, key);
    return value.isBool() ? value.toBool() : fallback;
}

inline int intValue(const QJsonObject& object, const QString& key, int fallback = 0)
{
    const QJsonValue value = valueInsensitive(object, key);
    return value.isDouble() ? value.toInt(fallback) : fallback;
}

inline qint64 int64Value(const QJsonObject& object, const QString& key, qint64 fallback = 0)
{
    const QJsonValue value = valueInsensitive(object, key);
    return value.isDouble() ? static_cast<qint64>(value.toDouble()) : fallback;
}

inline QJsonObject objectValue(const QJsonObject& object, const QString& key)
{
    const QJsonValue value = valueInsensitive(object, key);
    return value.isObject() ? value.toObject() : QJsonObject{};
}

inline QStringList stringListValue(const QJsonObject& object, const QString& key)
{
    QStringList result;
    const QJsonValue value = valueInsensitive(object, key);
    if (value.isString()) {
        result.append(value.toString());
        return result;
    }
    if (!value.isArray())
        return result;
    for (const QJsonValue& entry : value.toArray()) {
        if (entry.isString())
            result.append(entry.toString());
        else if (entry.isObject())
            result.append(stringValue(entry.toObject(), QStringLiteral("path")));
    }
    result.removeAll(QString());
    return result;
}

inline QJsonObject baseEvent(const QString& type, const QString& requestId)
{
    return QJsonObject{
        {QStringLiteral("type"), type},
        {QStringLiteral("requestId"), requestId},
    };
}

struct WriteLease final {
    cj::native::SessionLease lease;
    bool held = false;
    QString error;
};

WriteLease acquireWriteLease(const cj::native::BusinessContext& context, bool requireStopped);

QJsonObject profileForContext(const cj::native::BusinessContext& context);
QString profileId(const QJsonObject& profile);

QJsonObject failure(const QString& code, const QString& message);
QJsonObject modelEvent(const QString& type, const DispatchScope& scope, bool ok,
    const QJsonObject& extra = {});

QString resolveBridgePath(const cj::native::BusinessContext& context, bool lora);
QJsonObject pathOrObject(const QJsonObject& object, const QString& key, bool* present = nullptr);

} // namespace cj::business::route::detail
