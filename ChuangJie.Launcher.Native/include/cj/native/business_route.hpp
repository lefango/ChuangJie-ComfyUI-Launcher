#pragma once

#include "cj/native/launcher_paths.hpp"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

// Contract between the Native ABI dispatcher and the business route library.
// The route library owns service construction and may run long work on its own
// worker threads. Dispatch itself is called on a Native worker thread.
namespace cj::native {

// Posts one legacy host event object, for example
// {"type":"tela.job","requestId":"...","job":{...}}. The callback is safe to
// call from any thread and must not throw.
using EventSink = std::function<void(const QJsonObject&)>;

// Cancellation is shared with the task registry. Setting the flag is the only
// cancellation signal; the route must poll it and return a cancelled result.
using CancelToken = std::shared_ptr<std::atomic_bool>;

// Holds the host write lease acquired through RouteSessionGate::acquireWrite.
// Releasing the lease is required before launch.start can proceed. The lease
// is move-only and safe to release from any thread.
class SessionLease final {
public:
    SessionLease() = default;
    SessionLease(std::shared_ptr<void> handle, std::function<void()> release)
        : handle_(std::move(handle)), release_(std::move(release))
    {
    }
    SessionLease(const SessionLease&) = delete;
    SessionLease& operator=(const SessionLease&) = delete;
    SessionLease(SessionLease&& other) noexcept
        : handle_(std::move(other.handle_)), release_(std::move(other.release_))
    {
        other.release_ = {};
    }
    SessionLease& operator=(SessionLease&& other) noexcept
    {
        if (this != &other) {
            reset();
            handle_ = std::move(other.handle_);
            release_ = std::move(other.release_);
            other.release_ = {};
        }
        return *this;
    }
    ~SessionLease() { reset(); }

    explicit operator bool() const noexcept { return static_cast<bool>(handle_); }
    void reset()
    {
        if (release_) {
            auto release = std::move(release_);
            release_ = {};
            handle_.reset();
            release();
        } else {
            handle_.reset();
        }
    }

private:
    std::shared_ptr<void> handle_;
    std::function<void()> release_;
};

struct RouteSessionGate {
    bool running = false;
    bool launchPending = false;
    bool releasing = false;
    bool writesAllowed = false;
    QString launchState = QStringLiteral("Stopped");
    QString sessionId;
    QString comfyAddress;

    // Acquires the host write gate for environmentId. Offline writes
    // (requireStopped=true) are rejected while a launch is pending, starting,
    // running or stopping. A successful lease blocks launch.start until it is
    // released, closing the race between checking state and writing files.
    // requireStopped=false is for online HTTP writes while the selected
    // environment is running. Returns an empty lease and sets error on refusal.
    std::function<SessionLease(const QString& environmentId, bool requireStopped, QString* error)>
        acquireWrite;
};

struct BusinessRequest {
    QString command; // Legacy command name, for example "lora.request".
    QJsonObject payload;
    QJsonObject request; // Full ABI request, including op and host context.
    QString requestId;
    QString environmentId;
};

struct BusinessContext {
    BusinessRequest request;
    RoutePaths paths;
    QJsonObject settings; // Full settings.json, preserving unknown fields.
    QJsonObject profile;  // Active profile record from settings.json.
    QJsonObject network;  // Network settings object.
    RouteSessionGate session;
    CancelToken cancelled;
    EventSink eventSink; // Legacy event object, for example {"type":"lora.result"}.
    std::function<void(const QJsonObject&)> progress;
    std::function<void(const QString&)> log;
    // Core service dispatch on the same worker thread. Used for launch.status,
    // launch.plan, packages.candidate.* and environment.* checks.
    std::function<QJsonObject(const QString& operation, const QJsonObject& request)> invoke;
};

struct BusinessRouteApi {
    QStringList (*commands)();
    QJsonObject (*dispatch)(const BusinessContext& context);
    // Optional hooks. Either may be null. cancelAll is called from the ABI
    // task.cancel path; shutdown is called once during host teardown after
    // pending work has been cancelled.
    void (*cancelAll)();
    void (*shutdown)();
};

// Defined by the business route translation unit. The returned reference is
// valid for the lifetime of the module.
const BusinessRouteApi& businessRouteApi();

} // namespace cj::native
