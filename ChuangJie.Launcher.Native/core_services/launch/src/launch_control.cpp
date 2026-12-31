#include "cj/core/launch.hpp"
#include "launch_internal.hpp"
#include "lora_environment_lease.hpp"

#include "launch_service.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>

#include <algorithm>
#include <memory>

namespace cj::launch_control {
namespace {

QStringList operationNames()
{
    return {
        QStringLiteral("launch.capabilities"),
        QStringLiteral("launch.plan"),
        QStringLiteral("launch.prepare"),
        QStringLiteral("launch.start"),
        QStringLiteral("launch.status"),
        QStringLiteral("launch.logs"),
        QStringLiteral("launch.waitReady"),
        QStringLiteral("launch.stop"),
        QStringLiteral("launch.cancel"),
        QStringLiteral("launch.release"),
        QStringLiteral("launch.diagnose"),
    };
}

QJsonObject highLevelStart(
    const QJsonObject& request,
    const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    QJsonObject plan = detail::buildPlan(request, false);
    if (!plan.value(QStringLiteral("ok")).toBool()) return plan;

    const QJsonObject command = plan.value(QStringLiteral("command")).toObject();
    const QString pythonPath = command.value(QStringLiteral("executable")).toString();
    const QString workingDirectory = command.value(QStringLiteral("workingDirectory")).toString();
    if (pythonPath.isEmpty() || !QFileInfo(pythonPath).isAbsolute() || !QFileInfo(pythonPath).isFile()) {
        return detail::errorResponse(QStringLiteral("python_not_found"),
                                     QStringLiteral("Python interpreter does not exist: %1").arg(pythonPath));
    }
    if (workingDirectory.isEmpty() || !QFileInfo(workingDirectory).isAbsolute()
        || !QFileInfo(workingDirectory).isDir()
        || !QFileInfo(QDir(workingDirectory).filePath(QStringLiteral("main.py"))).isFile()) {
        return detail::errorResponse(QStringLiteral("comfyui_not_found"),
                                     QStringLiteral("ComfyUI/main.py does not exist under the environment"));
    }

    const QJsonObject profile = plan.value(QStringLiteral("profile")).toObject();
    const QJsonObject launch = profile.value(QStringLiteral("Launch")).toObject();
    const QString host = detail::stringField(launch, QStringLiteral("Host"), QStringLiteral("127.0.0.1"));
    const int port = detail::intField(launch, QStringLiteral("Port"), 8188);
    int lockTimeoutMs = 20000;
    QString argumentError;
    if (!detail::readOptionalInt(request, QStringLiteral("LoraLockTimeoutMs"), &lockTimeoutMs, &argumentError)
        || lockTimeoutMs < 0 || lockTimeoutMs > 120000) {
        return detail::errorResponse(QStringLiteral("invalid_arguments"),
                                     argumentError.isEmpty()
                                         ? QStringLiteral("loraLockTimeoutMs must be in 0-120000")
                                         : argumentError);
    }

    QString leaseErrorCode;
    QString leaseErrorMessage;
    auto lease = LoraEnvironmentLease::acquire(
        workingDirectory, lockTimeoutMs, cancelled, &leaseErrorCode, &leaseErrorMessage);
    if (!lease) {
        QJsonObject response = detail::errorResponse(
            leaseErrorCode.isEmpty() ? QStringLiteral("environment_busy") : leaseErrorCode, leaseErrorMessage);
        response.insert(QStringLiteral("plan"), plan);
        return response;
    }
    if (cancelled && cancelled()) {
        return detail::errorResponse(QStringLiteral("cancelled"),
                                     QStringLiteral("ComfyUI launch was cancelled"));
    }

    // Generated files and managed directories are prepared only after the
    // environment lease and all pure validation have succeeded.
    plan = detail::buildPlan(request, true);
    if (!plan.value(QStringLiteral("ok")).toBool()) return plan;
    const QJsonObject preparedCommand = plan.value(QStringLiteral("command")).toObject();
    if (preparedCommand.value(QStringLiteral("executable")).toString() != pythonPath
        || preparedCommand.value(QStringLiteral("workingDirectory")).toString() != workingDirectory) {
        return detail::errorResponse(
            QStringLiteral("internal_error"),
            QStringLiteral("prepared launch command changed its validated environment"));
    }

    QJsonObject lowRequest{
        {QStringLiteral("executable"), pythonPath},
        {QStringLiteral("arguments"), preparedCommand.value(QStringLiteral("arguments"))},
        {QStringLiteral("workingDirectory"), workingDirectory},
        {QStringLiteral("environment"), plan.value(QStringLiteral("environment"))},
        {QStringLiteral("host"), host},
        {QStringLiteral("port"), port},
        {QStringLiteral("readyTimeoutMs"), plan.value(QStringLiteral("readyTimeoutMs"))},
    };
    QJsonObject started = cj::launch::start(lowRequest, cancelled);
    started.insert(QStringLiteral("plan"), plan);
    if (progress && started.value(QStringLiteral("ok")).toBool()) {
        QJsonObject update{
            {QStringLiteral("operation"), QStringLiteral("launch.start")},
            {QStringLiteral("sessionId"), started.value(QStringLiteral("sessionId"))},
            {QStringLiteral("state"), started.value(QStringLiteral("state"))},
            {QStringLiteral("pid"), started.value(QStringLiteral("pid"))},
        };
        progress(update);
    }
    return started;
}

void stopIfRequested(
    const QString& sessionId,
    const QJsonObject& request,
    const QString& fieldName,
    QJsonObject* response)
{
    if (!detail::boolField(request, fieldName, true)) return;
    const QJsonObject stopped = cj::launch::stop(QJsonObject{{QStringLiteral("sessionId"), sessionId}});
    (*response).insert(QStringLiteral("stopped"), stopped.value(QStringLiteral("ok")).toBool());
    if (stopped.value(QStringLiteral("ok")).toBool()) {
        (*response).insert(QStringLiteral("finalStatus"), stopped);
    }
}

QJsonObject waitReady(
    const QJsonObject& request,
    const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    QString argumentError;
    QString sessionId;
    if (!detail::readString(request, QStringLiteral("SessionId"), &sessionId, true, &argumentError)
        || sessionId.isEmpty()) {
        return detail::errorResponse(QStringLiteral("invalid_arguments"),
                                     argumentError.isEmpty() ? QStringLiteral("sessionId must not be empty") : argumentError);
    }
    int timeoutMs = 180000;
    int pollIntervalMs = 100;
    if (!detail::readOptionalInt(request, QStringLiteral("TimeoutMs"), &timeoutMs, &argumentError)
        || timeoutMs <= 0 || !detail::readOptionalInt(request, QStringLiteral("PollIntervalMs"), &pollIntervalMs, &argumentError)
        || pollIntervalMs < 10 || pollIntervalMs > 5000) {
        return detail::errorResponse(QStringLiteral("invalid_arguments"),
                                     argumentError.isEmpty()
                                         ? QStringLiteral("timeoutMs must be positive and pollIntervalMs must be in 10-5000")
                                         : argumentError);
    }

    QElapsedTimer elapsed;
    elapsed.start();
    while (true) {
        if (cancelled && cancelled()) {
            QJsonObject response = detail::errorResponse(
                QStringLiteral("cancelled"), QStringLiteral("waiting for ComfyUI readiness was cancelled"));
            response.insert(QStringLiteral("sessionId"), sessionId);
            response.insert(QStringLiteral("ready"), false);
            response.insert(QStringLiteral("terminal"), false);
            response.insert(QStringLiteral("readiness"), QStringLiteral("cancelled"));
            stopIfRequested(sessionId, request, QStringLiteral("StopOnCancel"), &response);
            return response;
        }
        QJsonObject status = cj::launch::status(QJsonObject{{QStringLiteral("sessionId"), sessionId}});
        if (!status.value(QStringLiteral("ok")).toBool()) return status;
        const QString state = status.value(QStringLiteral("state")).toString();
        const bool terminal = state == QStringLiteral("running") || state == QStringLiteral("stopped")
            || state == QStringLiteral("failed");
        status.insert(QStringLiteral("ready"), state == QStringLiteral("running"));
        status.insert(QStringLiteral("terminal"), terminal);
        if (progress) {
            status.insert(QStringLiteral("operation"), QStringLiteral("launch.waitReady"));
            status.insert(QStringLiteral("timedOut"), false);
            progress(status);
        }
        if (terminal) {
            status.insert(QStringLiteral("timedOut"), false);
            status.insert(QStringLiteral("readiness"),
                          state == QStringLiteral("running")
                              ? QStringLiteral("ready")
                              : (state == QStringLiteral("stopped")
                                     ? QStringLiteral("stopped")
                                     : QStringLiteral("failed")));
            return status;
        }
        const qint64 remaining = static_cast<qint64>(timeoutMs) - elapsed.elapsed();
        if (remaining <= 0) {
            QJsonObject response = detail::errorResponse(
                QStringLiteral("readiness_timeout"),
                QStringLiteral("ComfyUI did not reach a terminal or ready state before waitReady timeout"));
            response.insert(QStringLiteral("sessionId"), sessionId);
            response.insert(QStringLiteral("timedOut"), true);
            response.insert(QStringLiteral("ready"), false);
            response.insert(QStringLiteral("terminal"), false);
            response.insert(QStringLiteral("readiness"), QStringLiteral("timed_out"));
            response.insert(QStringLiteral("lastStatus"), status);
            stopIfRequested(sessionId, request, QStringLiteral("StopOnTimeout"), &response);
            return response;
        }
        QThread::msleep(static_cast<unsigned long>(std::min<qint64>(pollIntervalMs, remaining)));
    }
}

QJsonObject diagnose(const QJsonObject& request)
{
    QString sessionId;
    QString argumentError;
    if (!detail::readString(request, QStringLiteral("SessionId"), &sessionId, true, &argumentError)
        || sessionId.isEmpty()) {
        return detail::errorResponse(QStringLiteral("invalid_arguments"), argumentError);
    }
    QJsonObject status = cj::launch::status(QJsonObject{{QStringLiteral("sessionId"), sessionId}});
    if (!status.value(QStringLiteral("ok")).toBool()) return status;

    QString combined;
    qint64 cursor = 0;
    for (int page = 0; page < 32; ++page) {
        QJsonObject logs = cj::launch::logs(QJsonObject{
            {QStringLiteral("sessionId"), sessionId},
            {QStringLiteral("cursor"), cursor},
            {QStringLiteral("limit"), 1000},
        });
        if (!logs.value(QStringLiteral("ok")).toBool()) break;
        const QJsonArray entries = logs.value(QStringLiteral("entries")).toArray();
        for (const QJsonValue& value : entries) {
            combined += value.toObject().value(QStringLiteral("text")).toString() + QLatin1Char('\n');
        }
        const qint64 next = logs.value(QStringLiteral("cursor")).toInteger(cursor);
        cursor = next;
        if (entries.size() < 1000) break;
    }
    status.insert(QStringLiteral("missingSageAttention"), detail::looksLikeMissingSageAttention(combined));
    status.insert(QStringLiteral("outputTail"), detail::outputTail(combined));
    status.insert(QStringLiteral("logCursor"), cursor);
    return status;
}

QJsonObject dispatch(
    const QString& operation,
    const QJsonObject& request,
    const ProgressCallback& progress,
    const CancelledCallback& cancelled)
{
    if (operation == QStringLiteral("launch.capabilities")) {
        QJsonArray names;
        for (const QString& name : operationNames()) names.append(name);
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("abiVersion"), 1},
            {QStringLiteral("operations"), names},
        };
    }
    if (operation == QStringLiteral("launch.plan")) {
        return detail::buildPlan(request, false);
    }
    if (operation == QStringLiteral("launch.prepare")) {
        return detail::buildPlan(request, true);
    }
    if (operation == QStringLiteral("launch.start")) {
        if (detail::isHighLevelRequest(request)) {
            return highLevelStart(request, progress, cancelled);
        }
        return cj::launch::start(request, cancelled);
    }
    if (operation == QStringLiteral("launch.status")) return cj::launch::status(request);
    if (operation == QStringLiteral("launch.logs")) return cj::launch::logs(request);
    if (operation == QStringLiteral("launch.stop") || operation == QStringLiteral("launch.cancel")) {
        return cj::launch::stop(request);
    }
    if (operation == QStringLiteral("launch.release")) return cj::launch::release(request);
    if (operation == QStringLiteral("launch.waitReady")) return waitReady(request, progress, cancelled);
    if (operation == QStringLiteral("launch.diagnose")) return diagnose(request);
    return detail::errorResponse(QStringLiteral("invalid_operation"), QStringLiteral("unsupported operation"));
}

} // namespace

QStringList operations()
{
    return operationNames();
}

QJsonObject invoke(
    const QString& operation,
    const QJsonObject& request,
    ProgressCallback progress,
    CancelledCallback cancelled)
{
    if (operation.trimmed().isEmpty()) {
        return detail::errorResponse(QStringLiteral("invalid_operation"), QStringLiteral("operation must not be empty"));
    }
    try {
        return dispatch(operation, request, progress, cancelled);
    } catch (const std::exception& error) {
        return detail::errorResponse(QStringLiteral("internal_error"),
                                     QStringLiteral("launch control failed: %1").arg(QString::fromUtf8(error.what())));
    } catch (...) {
        return detail::errorResponse(QStringLiteral("internal_error"), QStringLiteral("launch control failed"));
    }
}

QJsonObject invoke(
    const QJsonObject& request,
    ProgressCallback progress,
    CancelledCallback cancelled)
{
    const QJsonValue operationValue = request.value(QStringLiteral("op"));
    if (!operationValue.isString()) {
        return detail::errorResponse(QStringLiteral("invalid_operation"), QStringLiteral("op must be a string"));
    }
    return invoke(operationValue.toString(), request, std::move(progress), std::move(cancelled));
}

} // namespace cj::launch_control
