#include "launcher_dispatcher.hpp"

#include "cj/native/business_route.hpp"
#include "cj/native/launcher_paths.hpp"

#include "cj/core/bootstrap.hpp"
#include "cj/core/environment.hpp"
#include "cj/core/launch.hpp"
#include "cj/core/repositories_composition.hpp"
#include "config_schema.hpp"
#include "launch_service.h"
#include "network_transport.hpp"
#include "process_runner.h"

#include "cj/native/desktop_commands.hpp"
#include "desktop_dispatch.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>
#include <QStringList>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cj::native::detail {
namespace {

constexpr std::uint32_t kAbiVersion = 1;
constexpr auto kWriteWait = std::chrono::seconds(30);
constexpr auto kShutdownTaskWait = std::chrono::seconds(30);
constexpr qsizetype kMaximumQueuedEvents = 4096;

QJsonObject errorResponse(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("error"), message},
        {QStringLiteral("message"), message},
    };
}

QJsonObject successResponse()
{
    return QJsonObject{{QStringLiteral("ok"), true}};
}

QJsonObject normalizedResponse(QJsonObject response)
{
    if (!response.contains(QStringLiteral("ok"))) {
        response.insert(QStringLiteral("ok"), !response.contains(QStringLiteral("code")));
    }
    if (!response.value(QStringLiteral("ok")).toBool()) {
        if (!response.contains(QStringLiteral("message"))
            && response.value(QStringLiteral("error")).isString()) {
            response.insert(QStringLiteral("message"),
                response.value(QStringLiteral("error")).toString());
        } else if (!response.contains(QStringLiteral("error"))
                   && response.value(QStringLiteral("message")).isString()) {
            response.insert(QStringLiteral("error"),
                response.value(QStringLiteral("message")).toString());
        }
    }
    return response;
}

QString directString(const QJsonObject& object, const QString& key)
{
    const QJsonValue value = object.value(key);
    return value.isString() ? value.toString() : QString{};
}

QString stringValue(const QJsonObject& object, const QString& key)
{
    const QJsonValue direct = object.value(key);
    if (direct.isString()) {
        return direct.toString();
    }
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(key, Qt::CaseInsensitive) == 0) {
            return it.value().isString() ? it.value().toString() : QString{};
        }
    }
    return {};
}

QString requestIdFrom(const QJsonObject& request)
{
    QString value = directString(request, QStringLiteral("requestId"));
    if (value.isEmpty() && request.value(QStringLiteral("payload")).isObject()) {
        value = stringValue(request.value(QStringLiteral("payload")).toObject(),
            QStringLiteral("requestId"));
    }
    return value;
}

QString operationIdFrom(const QJsonObject& request)
{
    QString value = directString(request, QStringLiteral("operationId"));
    if (value.isEmpty() && request.value(QStringLiteral("payload")).isObject()) {
        value = stringValue(request.value(QStringLiteral("payload")).toObject(),
            QStringLiteral("operationId"));
    }
    if (value.isEmpty()) {
        value = directString(request, QStringLiteral("taskId"));
    }
    return value;
}

QString environmentIdFrom(const QJsonObject& request)
{
    QString value = directString(request, QStringLiteral("environmentId"));
    if (value.isEmpty() && request.value(QStringLiteral("payload")).isObject()) {
        value = stringValue(request.value(QStringLiteral("payload")).toObject(),
            QStringLiteral("environmentId"));
    }
    if (value.isEmpty()) {
        value = directString(request, QStringLiteral("profileId"));
    }
    if (value.isEmpty() && request.value(QStringLiteral("payload")).isObject()) {
        value = stringValue(request.value(QStringLiteral("payload")).toObject(),
            QStringLiteral("profileId"));
    }
    return value;
}

QJsonObject flattenedRequest(const QJsonObject& request)
{
    QJsonObject effective = request;
    const QJsonValue payloadValue = request.value(QStringLiteral("payload"));
    if (payloadValue.isObject()) {
        const QJsonObject payload = payloadValue.toObject();
        for (auto it = payload.constBegin(); it != payload.constEnd(); ++it) {
            if (it.key().compare(QStringLiteral("op"), Qt::CaseInsensitive) == 0) {
                continue;
            }
            effective.insert(it.key(), it.value());
        }
        effective.remove(QStringLiteral("payload"));
    }
    return effective;
}

QJsonObject businessPayload(const QJsonObject& request)
{
    const QJsonValue payloadValue = request.value(QStringLiteral("payload"));
    if (payloadValue.isObject()) {
        return payloadValue.toObject();
    }
    QJsonObject payload = request;
    payload.remove(QStringLiteral("op"));
    payload.remove(QStringLiteral("applicationDir"));
    payload.remove(QStringLiteral("dataRoot"));
    return payload;
}

QString normalizedLaunchState(const QString& raw)
{
    const QString state = raw.trimmed().toLower();
    if (state == QStringLiteral("starting")) {
        return QStringLiteral("Starting");
    }
    if (state == QStringLiteral("running")) {
        return QStringLiteral("Running");
    }
    if (state == QStringLiteral("stopping")) {
        return QStringLiteral("Stopping");
    }
    if (state == QStringLiteral("failed")) {
        return QStringLiteral("Failed");
    }
    return QStringLiteral("Stopped");
}

QByteArray withoutUtf8Bom(const QByteArray& bytes)
{
    if (bytes.size() >= 3
        && static_cast<unsigned char>(bytes.at(0)) == 0xef
        && static_cast<unsigned char>(bytes.at(1)) == 0xbb
        && static_cast<unsigned char>(bytes.at(2)) == 0xbf) {
        return bytes.sliced(3);
    }
    return bytes;
}

bool isAbsolutePath(const QString& path)
{
    return !path.isEmpty() && QFileInfo(path).isAbsolute();
}

bool writeSaveFile(QSaveFile& file, const QByteArray& content, QString* error)
{
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("unable to open atomic file");
        }
        return false;
    }
    const qint64 written = file.write(content);
    if (written != content.size() || !file.flush()) {
        file.cancelWriting();
        if (error != nullptr) {
            *error = QStringLiteral("unable to write atomic file");
        }
        return false;
    }
    return true;
}

QJsonObject readLegacyConfig(const QJsonObject& request)
{
    const QJsonValue pathValue = request.value(QStringLiteral("path"));
    if (!pathValue.isString()) {
        return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("path must be a string"));
    }
    const QString path = pathValue.toString();
    if (!isAbsolutePath(path)) {
        return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("path must be absolute"));
    }
    QFileInfo info(path);
    if (!info.exists()) {
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("exists"), false},
            {QStringLiteral("content"), QJsonValue::Null},
        };
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return errorResponse(QStringLiteral("io_error"), QStringLiteral("unable to read configuration"));
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return errorResponse(QStringLiteral("io_error"), QStringLiteral("unable to read configuration"));
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("exists"), true},
        {QStringLiteral("content"), QString::fromUtf8(withoutUtf8Bom(bytes))},
    };
}

QJsonObject saveLegacyConfig(const QJsonObject& request)
{
    const QJsonValue pathValue = request.value(QStringLiteral("path"));
    const QJsonValue contentValue = request.value(QStringLiteral("content"));
    if (!pathValue.isString()) {
        return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("path must be a string"));
    }
    if (!contentValue.isString()) {
        return errorResponse(QStringLiteral("invalid_content"), QStringLiteral("content must be a string"));
    }
    const QString path = pathValue.toString();
    if (!isAbsolutePath(path)) {
        return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("path must be absolute"));
    }
    const QFileInfo targetInfo(path);
    if (!QDir().mkpath(targetInfo.absolutePath())) {
        return errorResponse(QStringLiteral("io_error"), QStringLiteral("unable to create configuration directory"));
    }
    QSaveFile replacement(path);
    QString writeError;
    if (!writeSaveFile(replacement, contentValue.toString().toUtf8(), &writeError)) {
        return errorResponse(QStringLiteral("io_error"), writeError);
    }
    if (targetInfo.exists()) {
        if (!targetInfo.isFile()) {
            replacement.cancelWriting();
            return errorResponse(QStringLiteral("io_error"), QStringLiteral("configuration target is not a file"));
        }
        QFile original(path);
        if (!original.open(QIODevice::ReadOnly)) {
            replacement.cancelWriting();
            return errorResponse(QStringLiteral("io_error"), QStringLiteral("unable to read existing configuration"));
        }
        const QByteArray originalBytes = original.readAll();
        if (original.error() != QFileDevice::NoError) {
            replacement.cancelWriting();
            return errorResponse(QStringLiteral("io_error"), QStringLiteral("unable to read existing configuration"));
        }
        original.close();
        QSaveFile backup(path + QStringLiteral(".bak"));
        if (!writeSaveFile(backup, originalBytes, &writeError)) {
            replacement.cancelWriting();
            return errorResponse(QStringLiteral("backup_failed"), writeError);
        }
        if (!backup.commit()) {
            replacement.cancelWriting();
            return errorResponse(QStringLiteral("backup_failed"), QStringLiteral("unable to commit configuration backup"));
        }
    }
    if (!replacement.commit()) {
        return errorResponse(QStringLiteral("commit_failed"), QStringLiteral("unable to replace configuration"));
    }
    return successResponse();
}

class EventQueue final
{
public:
    void push(QJsonObject event)
    {
        if (!event.contains(QStringLiteral("type"))) {
            return;
        }
        std::lock_guard lock(m_mutex);
        if (m_events.size() >= kMaximumQueuedEvents) {
            m_events.pop_front();
        }
        m_events.push_back(std::move(event));
    }

    std::optional<QJsonObject> pop()
    {
        std::lock_guard lock(m_mutex);
        if (m_events.empty()) {
            return std::nullopt;
        }
        QJsonObject event = std::move(m_events.front());
        m_events.pop_front();
        return event;
    }

private:
    std::mutex m_mutex;
    std::deque<QJsonObject> m_events;
};

struct TaskState final {
    CancelToken cancelled = std::make_shared<std::atomic_bool>(false);
    QString requestId;
    QString operationId;
    QStringList keys;
    std::thread::id owner = std::this_thread::get_id();
};

class TaskRegistry;

class TaskScope final
{
public:
    TaskScope(TaskRegistry* registry, std::shared_ptr<TaskState> state)
        : m_registry(registry), m_state(std::move(state))
    {
    }
    ~TaskScope();

    TaskScope(const TaskScope&) = delete;
    TaskScope& operator=(const TaskScope&) = delete;

    [[nodiscard]] CancelToken token() const { return m_state->cancelled; }
    [[nodiscard]] bool cancelled() const
    {
        return m_state->cancelled->load(std::memory_order_acquire);
    }
    [[nodiscard]] const QString& requestId() const { return m_state->requestId; }
    [[nodiscard]] const QString& operationId() const { return m_state->operationId; }

private:
    TaskRegistry* m_registry = nullptr;
    std::shared_ptr<TaskState> m_state;
};

class TaskRegistry final
{
public:
    struct AcquireResult {
        std::unique_ptr<TaskScope> scope;
        QString error;
        QString requestId;
        QString operationId;
    };

    AcquireResult acquire(const QJsonObject& request)
    {
        AcquireResult result;
        result.requestId = requestIdFrom(request);
        result.operationId = operationIdFrom(request);
        if (result.requestId.isEmpty() && result.operationId.isEmpty()) {
            result.operationId = QStringLiteral("task-")
                + QUuid::createUuid().toString(QUuid::WithoutBraces);
        }

        auto state = std::make_shared<TaskState>();
        state->requestId = result.requestId;
        state->operationId = result.operationId;
        if (!state->requestId.isEmpty()) {
            state->keys.append(QStringLiteral("r:") + state->requestId);
        }
        if (!state->operationId.isEmpty()) {
            state->keys.append(QStringLiteral("o:") + state->operationId);
        }

        {
            std::lock_guard lock(m_mutex);
            if (!m_accepting.load(std::memory_order_acquire)) {
                result.error = QStringLiteral("shutting_down");
                return result;
            }
            for (const QString& key : state->keys) {
                if (m_tasks.contains(key)) {
                    result.error = QStringLiteral("operation_in_progress");
                    return result;
                }
            }
            for (const QString& key : state->keys) {
                m_tasks.insert(key, state);
            }
            m_active.emplace(state.get(), state);
        }
        result.scope = std::make_unique<TaskScope>(this, state);
        return result;
    }

    void release(const std::shared_ptr<TaskState>& state)
    {
        if (!state) {
            return;
        }
        std::lock_guard lock(m_mutex);
        for (const QString& key : state->keys) {
            const auto found = m_tasks.find(key);
            if (found != m_tasks.end() && found.value() == state) {
                m_tasks.erase(found);
            }
        }
        m_active.erase(state.get());
        m_changed.notify_all();
    }

    std::vector<std::shared_ptr<TaskState>> cancel(const QString& id)
    {
        std::vector<std::shared_ptr<TaskState>> states;
        std::lock_guard lock(m_mutex);
        for (const QString& key : {
                 QStringLiteral("r:") + id,
                 QStringLiteral("o:") + id,
                 QStringLiteral("t:") + id,
             }) {
            const auto found = m_tasks.find(key);
            if (found == m_tasks.end()) {
                continue;
            }
            const std::shared_ptr<TaskState>& state = found.value();
            if (std::find(states.cbegin(), states.cend(), state) == states.cend()) {
                states.push_back(state);
            }
        }
        for (const auto& state : states) {
            state->cancelled->store(true, std::memory_order_release);
        }
        return states;
    }

    std::vector<std::shared_ptr<TaskState>> cancelAll()
    {
        std::vector<std::shared_ptr<TaskState>> states;
        std::lock_guard lock(m_mutex);
        states.reserve(static_cast<size_t>(m_active.size()));
        for (const auto& state : m_active) {
            state.second->cancelled->store(true, std::memory_order_release);
            states.push_back(state.second);
        }
        return states;
    }

    void close()
    {
        m_accepting.store(false, std::memory_order_release);
    }

    bool waitForIdleExcludingCurrent(std::chrono::milliseconds timeout)
    {
        const std::thread::id current = std::this_thread::get_id();
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, timeout, [this, current] {
            return std::all_of(m_active.cbegin(), m_active.cend(),
                [current](const auto& entry) {
                    return entry.second->owner == current;
                });
        });
    }

    std::shared_ptr<TaskState> stateFor(const QString& id)
    {
        std::lock_guard lock(m_mutex);
        for (const QString& key : {
                 QStringLiteral("r:") + id,
                 QStringLiteral("o:") + id,
                 QStringLiteral("t:") + id,
             }) {
            const auto found = m_tasks.find(key);
            if (found != m_tasks.end()) {
                return found.value();
            }
        }
        return {};
    }

private:
    friend class TaskScope;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::atomic_bool m_accepting{true};
    QHash<QString, std::shared_ptr<TaskState>> m_tasks;
    std::unordered_map<TaskState*, std::shared_ptr<TaskState>> m_active;
};

TaskScope::~TaskScope()
{
    if (m_registry != nullptr) {
        m_registry->release(m_state);
    }
}

class SessionCoordinator final
{
public:
    void setShuttingDown()
    {
        std::lock_guard lock(m_mutex);
        m_shuttingDown = true;
        m_changed.notify_all();
    }

    bool beginLaunchStart(const QString& environmentId, const CancelToken& token, QString* error)
    {
        std::unique_lock lock(m_mutex);
        if (m_shuttingDown) {
            setError(error, QStringLiteral("shutting_down"), QStringLiteral("Launcher is shutting down."));
            return false;
        }
        if (m_launchPending || m_releasing || m_sessionActive) {
            setError(error, QStringLiteral("session_active"),
                QStringLiteral("A launch session is already active or changing."));
            return false;
        }
        m_launchPending = true;
        m_environmentId = environmentId;
        const bool drained = m_changed.wait_for(lock, kWriteWait, [this, &token] {
            return m_activeWrites == 0
                || m_shuttingDown
                || (token && token->load(std::memory_order_acquire));
        });
        if (m_shuttingDown || (token && token->load(std::memory_order_acquire))) {
            m_launchPending = false;
            setError(error, QStringLiteral("cancelled"), QStringLiteral("Launch was cancelled."));
            return false;
        }
        if (!drained || m_activeWrites != 0) {
            m_launchPending = false;
            setError(error, QStringLiteral("write_in_progress"),
                QStringLiteral("A file write is still active; launch was not started."));
            return false;
        }
        return true;
    }

    void finishLaunchStart(const QJsonObject& response, bool succeeded)
    {
        std::lock_guard lock(m_mutex);
        m_launchPending = false;
        if (succeeded) {
            m_sessionActive = true;
            m_sessionId = response.value(QStringLiteral("sessionId")).toString();
            m_comfyAddress = response.value(QStringLiteral("address")).toString();
            m_launchState = normalizedLaunchState(
                response.value(QStringLiteral("state")).toString(QStringLiteral("starting")));
        } else if (m_sessionId.isEmpty()) {
            m_launchState = QStringLiteral("Failed");
        }
        m_changed.notify_all();
    }

    bool beginStop(QString* error)
    {
        std::unique_lock lock(m_mutex);
        if (m_releasing) {
            setError(error, QStringLiteral("session_releasing"),
                QStringLiteral("The launch session is already being released."));
            return false;
        }
        if (m_launchPending) {
            setError(error, QStringLiteral("launch_pending"),
                QStringLiteral("The launch is still starting; cancel the launch first."));
            return false;
        }
        m_releasing = true;
        const bool drained = m_changed.wait_for(lock, kWriteWait, [this] {
            return m_activeWrites == 0;
        });
        if (!drained || m_activeWrites != 0) {
            m_releasing = false;
            setError(error, QStringLiteral("write_in_progress"),
                QStringLiteral("A file write is still active; the session was not stopped."));
            return false;
        }
        return true;
    }

    void finishStop(const QJsonObject& response)
    {
        std::lock_guard lock(m_mutex);
        m_releasing = false;
        const QString code = response.value(QStringLiteral("code")).toString();
        if (response.value(QStringLiteral("ok")).toBool()) {
            m_launchState = normalizedLaunchState(
                response.value(QStringLiteral("state")).toString(QStringLiteral("stopped")));
            if (m_launchState != QStringLiteral("Running")) {
                m_comfyAddress.clear();
            }
        } else if (code == QStringLiteral("session_not_found")) {
            clearSessionLocked();
        }
        m_changed.notify_all();
    }

    bool beginRelease(QString* error)
    {
        std::unique_lock lock(m_mutex);
        if (m_launchPending) {
            setError(error, QStringLiteral("launch_pending"),
                QStringLiteral("The launch is still starting; cancel the launch first."));
            return false;
        }
        if (!m_releasing) {
            m_releasing = true;
            const bool drained = m_changed.wait_for(lock, kWriteWait, [this] {
                return m_activeWrites == 0;
            });
            if (!drained || m_activeWrites != 0) {
                m_releasing = false;
                setError(error, QStringLiteral("write_in_progress"),
                    QStringLiteral("A file write is still active; the session was not released."));
                return false;
            }
        }
        return true;
    }

    void finishRelease(const QJsonObject& response)
    {
        std::lock_guard lock(m_mutex);
        m_releasing = false;
        const QString code = response.value(QStringLiteral("code")).toString();
        if (response.value(QStringLiteral("ok")).toBool()
            || code == QStringLiteral("session_not_found")) {
            clearSessionLocked();
        }
        m_changed.notify_all();
    }

    void updateFromStatus(const QJsonObject& response)
    {
        if (!response.value(QStringLiteral("ok")).toBool()) {
            return;
        }
        std::lock_guard lock(m_mutex);
        const QString sessionId = response.value(QStringLiteral("sessionId")).toString();
        if (!sessionId.isEmpty()) {
            m_sessionId = sessionId;
            m_sessionActive = true;
        }
        const QString state = response.value(QStringLiteral("state")).toString();
        if (!state.isEmpty()) {
            m_launchState = normalizedLaunchState(state);
        }
        const QString address = response.value(QStringLiteral("address")).toString();
        if (!address.isEmpty()) {
            m_comfyAddress = address;
        } else if (m_launchState != QStringLiteral("Running")) {
            m_comfyAddress.clear();
        }
        m_changed.notify_all();
    }

    SessionLease acquireWrite(
        const QString& environmentId,
        bool requireStopped,
        QString* error)
    {
        std::lock_guard lock(m_mutex);
        if (m_shuttingDown) {
            setError(error, QStringLiteral("shutting_down"), QStringLiteral("Launcher is shutting down."));
            return {};
        }
        if (m_launchPending || m_releasing) {
            setError(error, QStringLiteral("busy"),
                QStringLiteral("A launch transition is in progress."));
            return {};
        }
        if (!environmentId.isEmpty() && !m_environmentId.isEmpty()
            && environmentId != m_environmentId) {
            setError(error, QStringLiteral("environment_mismatch"),
                QStringLiteral("The active environment changed."));
            return {};
        }
        if (requireStopped) {
            if (m_sessionActive || m_launchState != QStringLiteral("Stopped")) {
                setError(error, QStringLiteral("server_running"),
                    QStringLiteral("Stop and release the ComfyUI session before writing files."));
                return {};
            }
        } else if (m_launchState == QStringLiteral("Starting")
                   || m_launchState == QStringLiteral("Stopping")) {
            setError(error, QStringLiteral("busy"),
                QStringLiteral("The ComfyUI session is starting or stopping."));
            return {};
        }
        ++m_activeWrites;
        auto leaseHandle = std::make_shared<int>(1);
        SessionLease lease(leaseHandle, [this] {
            std::lock_guard releaseLock(m_mutex);
            if (m_activeWrites > 0) {
                --m_activeWrites;
            }
            m_changed.notify_all();
        });
        return lease;
    }

    RouteSessionGate snapshot() const
    {
        std::lock_guard lock(m_mutex);
        RouteSessionGate gate;
        gate.running = m_launchState == QStringLiteral("Running");
        gate.launchPending = m_launchPending;
        gate.releasing = m_releasing;
        gate.writesAllowed = !m_shuttingDown && !m_launchPending && !m_releasing;
        gate.launchState = m_launchState;
        gate.sessionId = m_sessionId;
        gate.comfyAddress = m_comfyAddress;
        return gate;
    }

    QString sessionId() const
    {
        std::lock_guard lock(m_mutex);
        return m_sessionId;
    }

    bool sessionActive() const
    {
        std::lock_guard lock(m_mutex);
        return m_sessionActive;
    }

    bool launchPending() const
    {
        std::lock_guard lock(m_mutex);
        return m_launchPending;
    }

private:
    static void setError(QString* error, const QString& code, const QString& message)
    {
        if (error != nullptr) {
            *error = message.isEmpty() ? code : message;
        }
    }

    void clearSessionLocked()
    {
        m_sessionActive = false;
        m_sessionId.clear();
        m_comfyAddress.clear();
        m_environmentId.clear();
        m_launchState = QStringLiteral("Stopped");
    }

    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_shuttingDown = false;
    bool m_launchPending = false;
    bool m_releasing = false;
    bool m_sessionActive = false;
    int m_activeWrites = 0;
    QString m_launchState = QStringLiteral("Stopped");
    QString m_sessionId;
    QString m_comfyAddress;
    QString m_environmentId;
};


} // namespace

struct LauncherDispatcher::Impl final {
    Impl() = default;

    QJsonObject invoke(const QJsonObject& request);
    QJsonObject pollEvent();
    void shutdown();

    RoutePaths paths() const
    {
        std::lock_guard lock(m_pathsMutex);
        return m_paths;
    }

    QJsonObject pathsJson() const
    {
        const RoutePaths current = paths();
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("appRoot"), current.appRoot},
            {QStringLiteral("installationRoot"), current.installationRoot},
            {QStringLiteral("launcherRoot"), current.installationRoot},
            {QStringLiteral("dataRoot"), current.dataRoot},
            {QStringLiteral("legacyDataRoot"), current.legacyDataRoot},
            {QStringLiteral("settingsPath"), current.settingsPath},
            {QStringLiteral("modelsRoot"), current.modelsRoot},
            {QStringLiteral("materialsRoot"), current.materialsRoot},
            {QStringLiteral("imageLibraryRoot"), current.imageLibraryRoot},
            {QStringLiteral("legacyImageLibraryRoot"), current.legacyImageLibraryRoot},
            {QStringLiteral("extensionsRoot"), current.extensionsRoot},
            {QStringLiteral("legacyExtensionsRoot"), current.legacyExtensionsRoot},
            {QStringLiteral("toolsRoot"), current.toolsRoot},
            {QStringLiteral("tempRoot"), current.tempRoot},
            {QStringLiteral("cacheRoot"), current.cacheRoot},
            {QStringLiteral("logsRoot"), current.logsRoot},
            {QStringLiteral("shareStaticRoot"), current.shareStaticRoot},
        };
    }

    void configurePaths(const QJsonObject& request, bool force)
    {
        const bool hasApplicationDir = request.contains(QStringLiteral("applicationDir"));
        const bool hasDataRoot = request.contains(QStringLiteral("dataRoot"));
        {
            std::lock_guard lock(m_pathsMutex);
            if (m_pathsConfigured && !force && !hasApplicationDir && !hasDataRoot) {
                return;
            }
        }

        QString applicationDir = directString(request, QStringLiteral("applicationDir"));
        if (applicationDir.trimmed().isEmpty()) {
            applicationDir = QCoreApplication::instance() != nullptr
                ? QCoreApplication::applicationDirPath()
                : QDir::currentPath();
        }
        QString dataRootOverride;
        if (hasDataRoot) {
            const QJsonValue value = request.value(QStringLiteral("dataRoot"));
            if (value.isString()) {
                dataRootOverride = value.toString();
            }
        }
        const RoutePaths resolved = resolveLauncherPaths(applicationDir, dataRootOverride);
        std::lock_guard lock(m_pathsMutex);
        m_paths = resolved;
        m_pathsConfigured = true;
    }

    QJsonObject capabilities() const
    {
        QStringList operations{
            QStringLiteral("capabilities"),
            QStringLiteral("runtime.configure"),
            QStringLiteral("paths.resolve"),
            QStringLiteral("task.cancel"),
            QStringLiteral("task.cancelAll"),
            QStringLiteral("config.read"),
            QStringLiteral("config.save"),
            QStringLiteral("process.prepare"),
            QStringLiteral("process.run"),
            QStringLiteral("process.read"),
            QStringLiteral("process.cancel"),
            QStringLiteral("network.download"),
            QStringLiteral("network.download.progress"),
            QStringLiteral("network.download.cancel"),
        };
#if defined(CJ_NATIVE_HAS_CONFIG_SCHEMA)
        operations.append(QStringLiteral("config.schema.load"));
        operations.append(QStringLiteral("config.schema.save"));
#endif
        operations.append(cj::bootstrap::operations());
        operations.append(cj::repositories::CompositionService{}.operations());
        operations.append(desktopCommands());
        operations.append(businessRouteApi().commands());
        operations.removeDuplicates();
        operations.sort(Qt::CaseSensitive);
        QJsonArray array;
        for (const QString& operation : operations) {
            array.append(operation);
        }
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("abiVersion"), static_cast<int>(kAbiVersion)},
            {QStringLiteral("operations"), array},
        };
    }

    void ensureBootstrap()
    {
        std::call_once(m_bootstrapOnce, [] { cj::bootstrap::registerEnvironmentExecutor(); });
    }

    QJsonObject rawSettings() const
    {
        const RoutePaths current = paths();
        QFile file(current.settingsPath);
        if (file.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = withoutUtf8Bom(file.readAll());
            QJsonParseError error;
            const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
            if (error.error == QJsonParseError::NoError && document.isObject()) {
                return document.object();
            }
        }
#if defined(CJ_NATIVE_HAS_CONFIG_SCHEMA)
        const QJsonObject loaded = cj::config::load(current.settingsPath);
        if (loaded.value(QStringLiteral("ok")).toBool()) {
            return loaded.value(QStringLiteral("settings")).toObject();
        }
#endif
        return {};
    }

    static QJsonObject activeProfile(const QJsonObject& settings, const QString& wantedId)
    {
        QString activeId = stringValue(settings, QStringLiteral("ActiveProfileId"));
        if (!wantedId.isEmpty()) {
            activeId = wantedId;
        }
        if (activeId.isEmpty()) {
            return {};
        }
        const QJsonValue profilesValue = settings.value(QStringLiteral("Profiles"));
        if (!profilesValue.isArray()) {
            return {};
        }
        for (const QJsonValue& value : profilesValue.toArray()) {
            if (!value.isObject()) {
                continue;
            }
            const QJsonObject profile = value.toObject();
            if (stringValue(profile, QStringLiteral("Id")) == activeId) {
                return profile;
            }
        }
        return {};
    }

    RouteSessionGate sessionGate()
    {
        RouteSessionGate gate = m_session.snapshot();
        gate.acquireWrite = [this](const QString& environmentId, bool requireStopped,
                               QString* error) {
            return m_session.acquireWrite(environmentId, requireStopped, error);
        };
        return gate;
    }

    void emitProgress(const QJsonObject& update, const QString& requestId,
        const QString& operation)
    {
        QJsonObject event = update;
        if (!event.contains(QStringLiteral("type"))) {
            event.insert(QStringLiteral("type"), QStringLiteral("progress"));
        }
        if (!event.contains(QStringLiteral("requestId")) && !requestId.isEmpty()) {
            event.insert(QStringLiteral("requestId"), requestId);
        }
        if (!event.contains(QStringLiteral("operation")) && !operation.isEmpty()) {
            event.insert(QStringLiteral("operation"), operation);
        }
        m_events.push(std::move(event));
    }

    void emitLog(const QString& line, const QString& requestId, const QString& operation)
    {
        QJsonObject event{
            {QStringLiteral("type"), QStringLiteral("log")},
            {QStringLiteral("line"), line},
        };
        if (!requestId.isEmpty()) {
            event.insert(QStringLiteral("requestId"), requestId);
        }
        if (!operation.isEmpty()) {
            event.insert(QStringLiteral("operation"), operation);
        }
        m_events.push(std::move(event));
    }

    void emitBusinessEvent(QJsonObject event, const QString& requestId,
        const QString& operation)
    {
        if (!event.contains(QStringLiteral("type"))) {
            event.insert(QStringLiteral("type"), QStringLiteral("progress"));
        }
        if (!event.contains(QStringLiteral("requestId")) && !requestId.isEmpty()) {
            event.insert(QStringLiteral("requestId"), requestId);
        }
        if (!event.contains(QStringLiteral("operation")) && !operation.isEmpty()) {
            event.insert(QStringLiteral("operation"), operation);
        }
        m_events.push(std::move(event));
    }

    QJsonObject handleCancel(const QJsonObject& request, bool cancelAllRequested)
    {
        QStringList ids;
        for (const QString& key : {QStringLiteral("requestId"), QStringLiteral("operationId"),
                 QStringLiteral("taskId"), QStringLiteral("id")}) {
            const QString value = directString(request, key);
            if (!value.isEmpty() && !ids.contains(value)) {
                ids.append(value);
            }
        }

        std::vector<std::shared_ptr<TaskState>> states;
        if (cancelAllRequested || ids.isEmpty()) {
            states = m_tasks.cancelAll();
        } else {
            for (const QString& id : ids) {
                auto found = m_tasks.cancel(id);
                states.insert(states.end(), found.cbegin(), found.cend());
            }
        }

        QStringList operationIds;
        for (const auto& state : states) {
            if (!state->operationId.isEmpty() && !operationIds.contains(state->operationId)) {
                operationIds.append(state->operationId);
            }
        }
        for (const QString& operationId : operationIds) {
            (void)cj::process::cancel(QJsonObject{{QStringLiteral("operationId"), operationId}});
            (void)cj::network::cancelDownload(
                QJsonObject{{QStringLiteral("operationId"), operationId}});
        }
        if (cancelAllRequested || ids.isEmpty()) {
            businessRouteApi().cancelAll();
        }

        QJsonObject response{
            {QStringLiteral("ok"), true},
            {QStringLiteral("cancelled"), !states.empty()},
        };
        if (!ids.isEmpty()) {
            response.insert(QStringLiteral("requestId"), ids.first());
        }
        return response;
    }


    QJsonObject dispatchCore(
        const QString& operation,
        const QJsonObject& originalRequest,
        const CancelToken& token,
        const QString& requestId,
        const QString& operationId);

    QJsonObject dispatchHost(
        const QString& operation,
        const QJsonObject& originalRequest,
        const CancelToken& token,
        const QString& requestId,
        const QString& operationId);

    QJsonObject invokeLaunchStart(
        const QJsonObject& originalRequest,
        const QJsonObject& effective,
        const CancelToken& token,
        const QString& requestId,
        const QString& operationId);

    QJsonObject invokeLaunchStop(
        const QJsonObject& effective,
        const QString& requestId,
        const QString& operationId);

    QJsonObject invokeLaunchRelease(
        const QJsonObject& effective,
        const QString& requestId,
        const QString& operationId);


    mutable std::mutex m_pathsMutex;
    bool m_pathsConfigured = false;
    RoutePaths m_paths;
    std::once_flag m_bootstrapOnce;
    std::atomic_bool m_shuttingDown{false};
    std::once_flag m_shutdownOnce;
    EventQueue m_events;
    TaskRegistry m_tasks;
    SessionCoordinator m_session;
};

QJsonObject LauncherDispatcher::Impl::dispatchCore(
    const QString& operation,
    const QJsonObject& originalRequest,
    const CancelToken& token,
    const QString& requestId,
    const QString& operationId)
{
    const QJsonObject effective = flattenedRequest(originalRequest);
    const cj::environment::CancelledCallback cancelled = [token] {
        return token && token->load(std::memory_order_acquire);
    };
    const auto progress = [this, requestId, operation](const QJsonObject& update) {
        emitProgress(update, requestId, operation);
    };
    const auto log = [this, requestId, operation](const QString& line) {
        emitLog(line, requestId, operation);
    };

    if (operation == QStringLiteral("config.read")) {
        return readLegacyConfig(effective);
    }
    if (operation == QStringLiteral("config.save")) {
        return saveLegacyConfig(effective);
    }
#if defined(CJ_NATIVE_HAS_CONFIG_SCHEMA)
    if (operation == QStringLiteral("config.schema.load")) {
        const QJsonValue pathValue = effective.value(QStringLiteral("path"));
        if (!pathValue.isString() || !isAbsolutePath(pathValue.toString())) {
            return errorResponse(QStringLiteral("invalid_path"),
                QStringLiteral("path must be an absolute string"));
        }
        return cj::config::load(pathValue.toString());
    }
    if (operation == QStringLiteral("config.schema.save")) {
        const QJsonValue pathValue = effective.value(QStringLiteral("path"));
        const QJsonValue settingsValue = effective.value(QStringLiteral("settings"));
        if (!pathValue.isString() || !isAbsolutePath(pathValue.toString())) {
            return errorResponse(QStringLiteral("invalid_path"),
                QStringLiteral("path must be an absolute string"));
        }
        if (!settingsValue.isObject()) {
            return errorResponse(QStringLiteral("invalid_settings"),
                QStringLiteral("settings must be an object"));
        }
        const QJsonValue revisionValue =
            effective.value(QStringLiteral("expectedRevision"));
        if (!revisionValue.isUndefined() && !revisionValue.isString()) {
            return errorResponse(QStringLiteral("invalid_arguments"),
                QStringLiteral("expectedRevision must be a string"));
        }
        return revisionValue.isString()
            ? cj::config::save(
                pathValue.toString(), settingsValue.toObject(), revisionValue.toString())
            : cj::config::save(pathValue.toString(), settingsValue.toObject());
    }
#endif
    if (operation == QStringLiteral("process.prepare")) {
        return cj::process::prepare(effective);
    }
    if (operation == QStringLiteral("process.run")) {
        QJsonObject request = effective;
        if (!request.contains(QStringLiteral("operationId")) && !operationId.isEmpty()) {
            request.insert(QStringLiteral("operationId"), operationId);
        }
        return cj::process::run(request);
    }
    if (operation == QStringLiteral("process.read")) {
        return cj::process::read(effective);
    }
    if (operation == QStringLiteral("process.cancel")) {
        return cj::process::cancel(effective);
    }
    if (operation == QStringLiteral("network.download")) {
        QJsonObject request = effective;
        if (!request.contains(QStringLiteral("operationId")) && !operationId.isEmpty()) {
            request.insert(QStringLiteral("operationId"), operationId);
        }
        return cj::network::download(request);
    }
    if (operation == QStringLiteral("network.download.progress")) {
        return cj::network::downloadProgress(effective);
    }
    if (operation == QStringLiteral("network.download.cancel")) {
        return cj::network::cancelDownload(effective);
    }
    if (operation == QStringLiteral("launch.start")) {
        return invokeLaunchStart(originalRequest, effective, token, requestId, operationId);
    }
    if (operation == QStringLiteral("launch.stop") || operation == QStringLiteral("launch.cancel")) {
        return invokeLaunchStop(effective, requestId, operationId);
    }
    if (operation == QStringLiteral("launch.release")) {
        return invokeLaunchRelease(effective, requestId, operationId);
    }
    if (operation == QStringLiteral("launch.status")) {
        QJsonObject request = effective;
        if (stringValue(request, QStringLiteral("sessionId")).isEmpty()) {
            const QString active = m_session.sessionId();
            if (!active.isEmpty()) {
                request.insert(QStringLiteral("sessionId"), active);
            }
        }
        QJsonObject response = cj::launch_control::invoke(
            QStringLiteral("launch.status"), request, progress, cancelled);
        m_session.updateFromStatus(response);
        return response;
    }
    if (operation == QStringLiteral("launch.logs")) {
        QJsonObject request = effective;
        if (stringValue(request, QStringLiteral("sessionId")).isEmpty()) {
            const QString active = m_session.sessionId();
            if (!active.isEmpty()) {
                request.insert(QStringLiteral("sessionId"), active);
            }
        }
        return cj::launch_control::invoke(
            QStringLiteral("launch.logs"), request, progress, cancelled);
    }
    if (operation.startsWith(QStringLiteral("launch."))) {
        return cj::launch_control::invoke(operation, effective, progress, cancelled);
    }
    if (operation.startsWith(QStringLiteral("bootstrap."))) {
        ensureBootstrap();
        return cj::bootstrap::invoke(operation, effective, progress, cancelled, log);
    }

    ensureBootstrap();
    cj::repositories::CompositionOptions options;
    options.hooks.isCancelled = cancelled;
    options.hooks.log = log;
    options.progress = progress;
    cj::repositories::CompositionService composition(std::move(options));
    return composition.invoke(operation, effective);
}

QJsonObject LauncherDispatcher::Impl::invokeLaunchStart(
    const QJsonObject& originalRequest,
    const QJsonObject& effective,
    const CancelToken& token,
    const QString& requestId,
    const QString& operationId)
{
    QJsonObject request = effective;
    if (request.contains(QStringLiteral("profileId"))
        && stringValue(request, QStringLiteral("settingsPath")).isEmpty()) {
        request.insert(QStringLiteral("settingsPath"), paths().settingsPath);
    }
    const QString environmentId = environmentIdFrom(originalRequest);
    QString gateError;
    if (!m_session.beginLaunchStart(environmentId, token, &gateError)) {
        return errorResponse(
            token && token->load(std::memory_order_acquire)
                ? QStringLiteral("cancelled") : QStringLiteral("busy"),
            gateError);
    }

    const auto progress = [this, requestId](const QJsonObject& update) {
        emitProgress(update, requestId, QStringLiteral("launch.start"));
    };
    const cj::launch_control::CancelledCallback cancelled = [token] {
        return token && token->load(std::memory_order_acquire);
    };
    QJsonObject response = cj::launch_control::invoke(
        QStringLiteral("launch.start"), request, progress, cancelled);
    const bool succeeded = response.value(QStringLiteral("ok")).toBool();
    m_session.finishLaunchStart(response, succeeded);
    if (!succeeded) {
        const QString orphanSession = response.value(QStringLiteral("sessionId")).toString();
        if (!orphanSession.isEmpty()) {
            QJsonObject stopRequest{{QStringLiteral("sessionId"), orphanSession}};
            (void)cj::launch_control::invoke(QStringLiteral("launch.stop"), stopRequest);
            (void)cj::launch_control::invoke(QStringLiteral("launch.release"), stopRequest);
            m_session.finishRelease(successResponse());
        }
    }
    if (!response.contains(QStringLiteral("requestId")) && !requestId.isEmpty()) {
        response.insert(QStringLiteral("requestId"), requestId);
    }
    if (!response.contains(QStringLiteral("operationId")) && !operationId.isEmpty()) {
        response.insert(QStringLiteral("operationId"), operationId);
    }
    return normalizedResponse(std::move(response));
}

QJsonObject LauncherDispatcher::Impl::invokeLaunchStop(
    const QJsonObject& effective,
    const QString& requestId,
    const QString& operationId)
{
    QJsonObject request = effective;
    if (stringValue(request, QStringLiteral("sessionId")).isEmpty()) {
        const QString active = m_session.sessionId();
        if (!active.isEmpty()) {
            request.insert(QStringLiteral("sessionId"), active);
        }
    }
    if (stringValue(request, QStringLiteral("sessionId")).isEmpty()) {
        return errorResponse(QStringLiteral("session_not_found"),
            QStringLiteral("no active launch session"));
    }
    QString gateError;
    if (!m_session.beginStop(&gateError)) {
        return errorResponse(QStringLiteral("busy"), gateError);
    }
    const auto progress = [this, requestId](const QJsonObject& update) {
        emitProgress(update, requestId, QStringLiteral("launch.stop"));
    };
    QJsonObject response = cj::launch_control::invoke(
        QStringLiteral("launch.stop"), request, progress, {});
    m_session.finishStop(response);
    if (!response.contains(QStringLiteral("operationId")) && !operationId.isEmpty()) {
        response.insert(QStringLiteral("operationId"), operationId);
    }
    return normalizedResponse(std::move(response));
}

QJsonObject LauncherDispatcher::Impl::invokeLaunchRelease(
    const QJsonObject& effective,
    const QString& requestId,
    const QString& operationId)
{
    Q_UNUSED(requestId)
    QJsonObject request = effective;
    if (stringValue(request, QStringLiteral("sessionId")).isEmpty()) {
        const QString active = m_session.sessionId();
        if (!active.isEmpty()) {
            request.insert(QStringLiteral("sessionId"), active);
        }
    }
    if (stringValue(request, QStringLiteral("sessionId")).isEmpty()) {
        return errorResponse(QStringLiteral("session_not_found"),
            QStringLiteral("no launch session to release"));
    }
    QString gateError;
    if (!m_session.beginRelease(&gateError)) {
        return errorResponse(QStringLiteral("busy"), gateError);
    }
    QJsonObject response = cj::launch_control::invoke(
        QStringLiteral("launch.release"), request, {}, {});
    m_session.finishRelease(response);
    if (!response.contains(QStringLiteral("operationId")) && !operationId.isEmpty()) {
        response.insert(QStringLiteral("operationId"), operationId);
    }
    return normalizedResponse(std::move(response));
}

QJsonObject LauncherDispatcher::Impl::dispatchHost(
    const QString& operation,
    const QJsonObject& originalRequest,
    const CancelToken& token,
    const QString& requestId,
    const QString& operationId)
{
    const bool desktop = originalRequest.value(QStringLiteral("desktop")).toBool()
        && desktopCommands().contains(operation);
    if (m_shuttingDown.load(std::memory_order_acquire)) {
        return errorResponse(QStringLiteral("shutting_down"),
            QStringLiteral("Launcher is shutting down."));
    }
    const RoutePaths currentPaths = paths();
    QJsonObject payload = businessPayload(originalRequest);
    QString effectiveRequestId = requestId;
    if (effectiveRequestId.isEmpty()) {
        effectiveRequestId = stringValue(payload, QStringLiteral("requestId"));
    }
    QString effectiveEnvironmentId = environmentIdFrom(originalRequest);
    if (effectiveEnvironmentId.isEmpty()) {
        effectiveEnvironmentId = stringValue(payload, QStringLiteral("environmentId"));
    }
    const QJsonObject settings = rawSettings();
    const QJsonObject profile = activeProfile(settings, {});
    if (!effectiveEnvironmentId.isEmpty()
        && effectiveEnvironmentId != stringValue(profile, QStringLiteral("Id"))) {
        return errorResponse(QStringLiteral("profile_changed"), QStringLiteral("当前环境已切换，请刷新后重试。"));
    }

    cj::native::BusinessContext context;
    context.request.command = operation;
    context.request.payload = payload;
    context.request.request = originalRequest;
    context.request.requestId = effectiveRequestId;
    context.request.environmentId = effectiveEnvironmentId;
    context.paths = currentPaths;
    context.settings = settings;
    context.profile = profile;
    context.network = settings.value(QStringLiteral("Network")).toObject();
    context.session = sessionGate();
    context.cancelled = token ? token : std::make_shared<std::atomic_bool>(false);
    context.eventSink = [this, effectiveRequestId, operation](const QJsonObject& event) {
        try {
            emitBusinessEvent(event, effectiveRequestId, operation);
        } catch (...) {
        }
    };
    context.progress = [this, effectiveRequestId, operation](const QJsonObject& update) {
        emitProgress(update, effectiveRequestId, operation);
    };
    context.log = [this, effectiveRequestId, operation](const QString& line) {
        emitLog(line, effectiveRequestId, operation);
    };
    context.invoke = [this, token, effectiveRequestId, operationId](const QString& nestedOperation,
                                                                   const QJsonObject& nestedRequest) {
        return dispatchCore(nestedOperation, nestedRequest, token, effectiveRequestId, operationId);
    };

    QJsonObject response = desktop ? dispatchDesktop(context) : businessRouteApi().dispatch(context);
    if (!response.contains(QStringLiteral("requestId")) && !effectiveRequestId.isEmpty()) {
        response.insert(QStringLiteral("requestId"), effectiveRequestId);
    }
    if (!response.contains(QStringLiteral("command"))) {
        response.insert(QStringLiteral("command"), operation);
    }
    return normalizedResponse(std::move(response));
}

QJsonObject LauncherDispatcher::Impl::invoke(const QJsonObject& request)
{
    const QJsonValue opValue = request.value(QStringLiteral("op"));
    if (!opValue.isString() || opValue.toString().trimmed().isEmpty()) {
        return errorResponse(QStringLiteral("invalid_operation"),
            QStringLiteral("op must be a non-empty string"));
    }
    const QString operation = opValue.toString();

    if (operation == QStringLiteral("runtime.configure")
        || operation == QStringLiteral("paths.resolve")) {
        configurePaths(request, true);
        return pathsJson();
    }
    configurePaths(request, false);

    if (operation == QStringLiteral("capabilities")) {
        return capabilities();
    }
    if (operation == QStringLiteral("task.cancel")
        || operation == QStringLiteral("progress.cancel")
        || operation == QStringLiteral("console.cancel")) {
        return handleCancel(request, false);
    }
    if (operation == QStringLiteral("task.cancelAll")) {
        return handleCancel(request, true);
    }
    if (operation == QStringLiteral("process.cancel")) {
        const QJsonObject effective = flattenedRequest(request);
        if (const QString id = stringValue(effective, QStringLiteral("operationId"));
            !id.isEmpty()) {
            (void)m_tasks.cancel(id);
        }
        return cj::process::cancel(effective);
    }
    if (operation == QStringLiteral("network.download.cancel")) {
        const QJsonObject effective = flattenedRequest(request);
        if (const QString id = stringValue(effective, QStringLiteral("operationId"));
            !id.isEmpty()) {
            (void)m_tasks.cancel(id);
        }
        return cj::network::cancelDownload(effective);
    }

    if (m_shuttingDown.load(std::memory_order_acquire)) {
        return errorResponse(QStringLiteral("shutting_down"),
            QStringLiteral("Launcher is shutting down."));
    }

    if (operation == QStringLiteral("tela.cancel")
        || operation == QStringLiteral("extensions.cancel")) {
        const CancelToken token = std::make_shared<std::atomic_bool>(false);
        QJsonObject response = dispatchHost(
            operation, request, token, requestIdFrom(request), operationIdFrom(request));
        return response;
    }

    TaskRegistry::AcquireResult acquired = m_tasks.acquire(request);
    if (!acquired.scope) {
        return errorResponse(acquired.error,
            acquired.error == QStringLiteral("shutting_down")
                ? QStringLiteral("Launcher is shutting down.")
                : QStringLiteral("A task with the same request or operation identifier is active."));
    }
    TaskScope& task = *acquired.scope;
    const QString effectiveOperationId = task.operationId();
    const QString effectiveRequestId = task.requestId();

    const bool hostCommand = businessRouteApi().commands().contains(operation)
        || (request.value(QStringLiteral("desktop")).toBool() && desktopCommands().contains(operation));
    QJsonObject response;
    if (hostCommand) {
        response = dispatchHost(
            operation, request, task.token(), effectiveRequestId, effectiveOperationId);
    } else {
        response = dispatchCore(
            operation, request, task.token(), effectiveRequestId, effectiveOperationId);
    }
    response = normalizedResponse(std::move(response));
    if (!response.contains(QStringLiteral("requestId")) && !effectiveRequestId.isEmpty()) {
        response.insert(QStringLiteral("requestId"), effectiveRequestId);
    }
    if (!response.contains(QStringLiteral("operationId")) && !effectiveOperationId.isEmpty()
        && operation != QStringLiteral("capabilities")) {
        response.insert(QStringLiteral("operationId"), effectiveOperationId);
    }
    return response;
}

QJsonObject LauncherDispatcher::Impl::pollEvent()
{
    const auto event = m_events.pop();
    return event.value_or(QJsonObject{});
}

void LauncherDispatcher::Impl::shutdown()
{
    std::call_once(m_shutdownOnce, [this] {
        m_shuttingDown.store(true, std::memory_order_release);
        m_tasks.close();
        m_session.setShuttingDown();
        auto states = m_tasks.cancelAll();
        businessRouteApi().cancelAll();
        for (const auto& state : states) {
            if (!state->operationId.isEmpty()) {
                (void)cj::process::cancel(
                    QJsonObject{{QStringLiteral("operationId"), state->operationId}});
                (void)cj::network::cancelDownload(
                    QJsonObject{{QStringLiteral("operationId"), state->operationId}});
            }
        }

        const auto stopAndRelease = [this] {
            const QString sessionId = m_session.sessionId();
            if (sessionId.isEmpty()) {
                return true;
            }
            const QJsonObject request{{QStringLiteral("sessionId"), sessionId}};
            const QJsonObject stopped =
                cj::launch_control::invoke(QStringLiteral("launch.stop"), request);
            if (!stopped.value(QStringLiteral("ok")).toBool()) {
                return false;
            }
            const QJsonObject released =
                cj::launch_control::invoke(QStringLiteral("launch.release"), request);
            return released.value(QStringLiteral("ok")).toBool();
        };
        bool released = stopAndRelease();
        (void)m_tasks.waitForIdleExcludingCurrent(kShutdownTaskWait);
        released = stopAndRelease() || released;
        if (released) {
            m_session.finishRelease(successResponse());
        }
        businessRouteApi().shutdown();
        cj::bootstrap::clearEnvironmentExecutor();
    });
}

LauncherDispatcher::LauncherDispatcher()
    : m_impl(std::make_unique<Impl>())
{
}

LauncherDispatcher::~LauncherDispatcher()
{
    shutdown();
}

QJsonObject LauncherDispatcher::invoke(const QJsonObject& request)
{
    try {
        return m_impl->invoke(request);
    } catch (const std::exception& error) {
        return errorResponse(QStringLiteral("internal_error"),
            QStringLiteral("Native request failed: ") + QString::fromUtf8(error.what()));
    } catch (...) {
        return errorResponse(QStringLiteral("internal_error"),
            QStringLiteral("Native request failed"));
    }
}

QJsonObject LauncherDispatcher::pollEvent()
{
    try {
        return m_impl->pollEvent();
    } catch (...) {
        return {};
    }
}

void LauncherDispatcher::shutdown()
{
    try {
        m_impl->shutdown();
    } catch (...) {
    }
}

} // namespace cj::native::detail
