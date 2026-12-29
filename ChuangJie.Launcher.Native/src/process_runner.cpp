#include "process_runner.h"
#include "process_tree.hpp"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonValue>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringList>
#include <QStringDecoder>

#include <atomic>
#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>

namespace cj::process {
namespace {

struct RunState {
    std::atomic_bool cancelRequested = false;
    mutable std::mutex outputMutex;
    QString standardOutput;
    QString standardError;
};

std::mutex registryMutex;
QHash<QString, std::weak_ptr<RunState>> registry;

QJsonObject errorResponse(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    };
}

bool absoluteOrEmpty(const QString& path)
{
    return path.isEmpty() || QFileInfo(path).isAbsolute();
}

class OperationRegistration final {
public:
    OperationRegistration(QString operationId, std::shared_ptr<RunState> state)
        : operationId_(std::move(operationId))
    {
        std::lock_guard lock(registryMutex);
        const auto existing = registry.find(operationId_);
        if (existing != registry.end() && !existing.value().expired()) {
            return;
        }
        registry.insert(operationId_, std::move(state));
        registered_ = true;
    }

    ~OperationRegistration()
    {
        if (!registered_) {
            return;
        }
        std::lock_guard lock(registryMutex);
        registry.remove(operationId_);
    }

    bool registered() const { return registered_; }

private:
    QString operationId_;
    bool registered_ = false;
};


QJsonObject makeResult(
    const QString& operationId,
    int exitCode,
    const QByteArray& standardOutput,
    const QByteArray& standardError,
    bool timedOut,
    bool cancelled)
{
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operationId"), operationId},
        {QStringLiteral("exitCode"), exitCode},
        {QStringLiteral("standardOutput"), QString::fromUtf8(standardOutput)},
        {QStringLiteral("standardError"), QString::fromUtf8(standardError)},
        {QStringLiteral("timedOut"), timedOut},
        {QStringLiteral("cancelled"), cancelled},
    };
}

} // namespace

QJsonObject prepare(const QJsonObject& request)
{
    const QJsonValue argumentsValue = request.value(QStringLiteral("arguments"));
    if (!argumentsValue.isArray()) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("arguments must be an array"));
    }

    QStringList arguments;
    const QJsonArray inputArguments = argumentsValue.toArray();
    arguments.reserve(inputArguments.size());
    for (const QJsonValue& value : inputArguments) {
        if (!value.isString()) {
            return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("arguments must contain strings"));
        }
        arguments.append(value.toString());
    }

    const bool pipInstall = arguments.size() >= 3
        && arguments.at(0) == QStringLiteral("-m")
        && arguments.at(1) == QStringLiteral("pip")
        && arguments.at(2) == QStringLiteral("install");
    if (pipInstall && !arguments.contains(QStringLiteral("--progress-bar"))) {
        arguments.insert(3, QStringLiteral("--progress-bar"));
        arguments.insert(4, QStringLiteral("raw"));
    }

    struct EnvironmentEntry { QString name; QString value; };
    QList<EnvironmentEntry> environment{
        {QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8")},
        {QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1")},
        {QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1")},
    };
    const QJsonValue environmentValue = request.value(QStringLiteral("environment"));
    if (!environmentValue.isUndefined()) {
        if (!environmentValue.isObject()) {
            return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment must be an object"));
        }
        const QJsonObject inputEnvironment = environmentValue.toObject();
        for (auto it = inputEnvironment.constBegin(); it != inputEnvironment.constEnd(); ++it) {
            if (it.key().isEmpty()) {
                return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment names must not be empty"));
            }
            auto existing = std::find_if(environment.begin(), environment.end(), [&it](const EnvironmentEntry& entry) {
                return entry.name.compare(it.key(), Qt::CaseInsensitive) == 0;
            });
            if (it.value().isNull()) {
                if (existing != environment.end()) environment.erase(existing);
            } else if (it.value().isString()) {
                if (existing != environment.end()) existing->value = it.value().toString();
                else environment.append({it.key(), it.value().toString()});
            } else {
                return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment values must be strings or null"));
            }
        }
    }

    QJsonArray outputArguments;
    for (const QString& argument : arguments) outputArguments.append(argument);
    QJsonObject outputEnvironment;
    for (const EnvironmentEntry& entry : environment) outputEnvironment.insert(entry.name, entry.value);
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("arguments"), outputArguments},
        {QStringLiteral("environment"), outputEnvironment},
        {QStringLiteral("pipInstall"), pipInstall},
    };
}

QJsonObject run(const QJsonObject& request)
{
    const QJsonValue operationIdValue = request.value(QStringLiteral("operationId"));
    const QJsonValue executableValue = request.value(QStringLiteral("executable"));
    const QJsonValue timeoutValue = request.value(QStringLiteral("timeoutMs"));
    if (!operationIdValue.isString() || operationIdValue.toString().isEmpty()) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("operationId must be a non-empty string"));
    }
    if (!executableValue.isString() || executableValue.toString().isEmpty()) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("executable must be a non-empty string"));
    }
    if (!timeoutValue.isUndefined() && (!timeoutValue.isDouble() || timeoutValue.toInteger(-1) < 0)) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("timeoutMs must be a non-negative integer"));
    }

    const QJsonObject prepared = prepare(request);
    if (!prepared.value(QStringLiteral("ok")).toBool()) return prepared;
    QStringList arguments;
    const QJsonArray inputArguments = prepared.value(QStringLiteral("arguments")).toArray();
    arguments.reserve(inputArguments.size());
    for (const QJsonValue& value : inputArguments) {
        if (!value.isString()) {
            return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("arguments must contain strings"));
        }
        arguments.append(value.toString());
    }

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    const QJsonValue environmentValue = prepared.value(QStringLiteral("environment"));
    if (environmentValue.isObject()) {
        const QJsonObject variables = environmentValue.toObject();
        for (auto it = variables.constBegin(); it != variables.constEnd(); ++it) {
            if (it.value().isString()) {
                environment.insert(it.key(), it.value().toString());
            }
        }
    }
    const QJsonValue rawEnvironmentValue = request.value(QStringLiteral("environment"));
    if (rawEnvironmentValue.isObject()) {
        const QJsonObject rawEnvironment = rawEnvironmentValue.toObject();
        for (auto it = rawEnvironment.constBegin(); it != rawEnvironment.constEnd(); ++it) {
            if (it.value().isNull()) environment.remove(it.key());
        }
    }

    const QJsonValue workingDirectoryValue = request.value(QStringLiteral("workingDirectory"));
    if (!workingDirectoryValue.isUndefined() && !workingDirectoryValue.isString()) {
        return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("workingDirectory must be a string"));
    }
    const QString workingDirectory = workingDirectoryValue.toString();
    if (!absoluteOrEmpty(workingDirectory)) {
        return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("workingDirectory must be absolute"));
    }

    const QString operationId = operationIdValue.toString();
    const auto state = std::make_shared<RunState>();
    OperationRegistration registration(operationId, state);
    if (!registration.registered()) {
        return errorResponse(QStringLiteral("operation_in_progress"), QStringLiteral("operationId is already running"));
    }

    QProcess process;
    process.setProgram(executableValue.toString());
    process.setArguments(arguments);
    if (!workingDirectory.isEmpty()) {
        process.setWorkingDirectory(workingDirectory);
    }
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::SeparateChannels);

#if defined(_WIN32)
    JobLaunchContext launchContext;
    if (!launchContext.valid()) {
        return errorResponse(QStringLiteral("process_setup_failed"), launchContext.error());
    }
    process.setCreateProcessArgumentsModifier([&launchContext](QProcess::CreateProcessArguments* arguments) {
        launchContext.modify(arguments);
    });
#else
    return errorResponse(QStringLiteral("platform_unsupported"), QStringLiteral("owned process trees require Windows"));
#endif

    process.start();
    if (!process.waitForStarted()) {
        return errorResponse(QStringLiteral("process_start_failed"), process.errorString());
    }
    process.closeWriteChannel();

    QByteArray standardOutput;
    QByteArray standardError;
    QStringDecoder standardOutputDecoder(QStringDecoder::Utf8);
    QStringDecoder standardErrorDecoder(QStringDecoder::Utf8);
    const qint64 timeoutMs = timeoutValue.isUndefined() ? 0 : timeoutValue.toInteger();
    QElapsedTimer elapsed;
    elapsed.start();
    bool timedOut = false;
    bool cancelled = false;
    while (process.state() != QProcess::NotRunning) {
        if (state->cancelRequested.load(std::memory_order_relaxed)) {
            cancelled = true;
#if defined(_WIN32)
            TerminateJobObject(launchContext.job(), 1);
#endif
            process.waitForFinished(5000);
            break;
        }
        if (timeoutMs > 0 && elapsed.elapsed() >= timeoutMs) {
            timedOut = true;
#if defined(_WIN32)
            TerminateJobObject(launchContext.job(), 1);
#endif
            process.waitForFinished(5000);
            break;
        }
        process.setReadChannel(QProcess::StandardOutput);
        process.waitForReadyRead(25);
        const QByteArray newStandardOutput = process.readAllStandardOutput();
        const QByteArray newStandardError = process.readAllStandardError();
        standardOutput += newStandardOutput;
        standardError += newStandardError;
        {
            std::lock_guard lock(state->outputMutex);
            state->standardOutput += standardOutputDecoder(newStandardOutput);
            state->standardError += standardErrorDecoder(newStandardError);
        }
        process.setReadChannel(QProcess::StandardError);
        process.waitForReadyRead(25);
        const QByteArray additionalStandardOutput = process.readAllStandardOutput();
        const QByteArray additionalStandardError = process.readAllStandardError();
        standardOutput += additionalStandardOutput;
        standardError += additionalStandardError;
        {
            std::lock_guard lock(state->outputMutex);
            state->standardOutput += standardOutputDecoder(additionalStandardOutput);
            state->standardError += standardErrorDecoder(additionalStandardError);
        }
    }
    {
        std::lock_guard lock(state->outputMutex);
        const QByteArray remainingStandardOutput = process.readAllStandardOutput();
        const QByteArray remainingStandardError = process.readAllStandardError();
        standardOutput += remainingStandardOutput;
        standardError += remainingStandardError;
        state->standardOutput += standardOutputDecoder(remainingStandardOutput);
        state->standardError += standardErrorDecoder(remainingStandardError);
    }
    if (process.state() != QProcess::NotRunning) {
#if defined(_WIN32)
        TerminateJobObject(launchContext.job(), 1);
#endif
        process.waitForFinished(5000);
    }

    const int exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : 1;
    return makeResult(operationId, exitCode, standardOutput, standardError, timedOut, cancelled);
}

QJsonObject cancel(const QJsonObject& request)
{
    const QJsonValue operationIdValue = request.value(QStringLiteral("operationId"));
    if (!operationIdValue.isString() || operationIdValue.toString().isEmpty()) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("operationId must be a non-empty string"));
    }

    const QString operationId = operationIdValue.toString();
    std::shared_ptr<RunState> state;
    {
        std::lock_guard lock(registryMutex);
        const auto found = registry.find(operationId);
        if (found != registry.end()) {
            state = found.value().lock();
        }
    }
    if (state != nullptr) {
        state->cancelRequested.store(true, std::memory_order_relaxed);
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operationId"), operationId},
        {QStringLiteral("cancelRequested"), state != nullptr},
    };
}

QJsonObject read(const QJsonObject& request)
{
    const QJsonValue operationIdValue = request.value(QStringLiteral("operationId"));
    const QJsonValue standardOutputOffsetValue = request.value(QStringLiteral("standardOutputOffset"));
    const QJsonValue standardErrorOffsetValue = request.value(QStringLiteral("standardErrorOffset"));
    if (!operationIdValue.isString() || operationIdValue.toString().isEmpty()) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("operationId must be a non-empty string"));
    }
    if ((!standardOutputOffsetValue.isUndefined()
         && (!standardOutputOffsetValue.isDouble() || standardOutputOffsetValue.toInteger(-1) < 0))
        || (!standardErrorOffsetValue.isUndefined()
            && (!standardErrorOffsetValue.isDouble() || standardErrorOffsetValue.toInteger(-1) < 0))) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("output offsets must be non-negative integers"));
    }

    const QString operationId = operationIdValue.toString();
    std::shared_ptr<RunState> state;
    {
        std::lock_guard lock(registryMutex);
        const auto found = registry.find(operationId);
        if (found != registry.end()) {
            state = found.value().lock();
        }
    }
    if (state == nullptr) {
        return errorResponse(QStringLiteral("operation_not_found"), QStringLiteral("operation is not running"));
    }

    std::lock_guard lock(state->outputMutex);
    const qint64 standardOutputOffset = standardOutputOffsetValue.isUndefined() ? 0 : standardOutputOffsetValue.toInteger();
    const qint64 standardErrorOffset = standardErrorOffsetValue.isUndefined() ? 0 : standardErrorOffsetValue.toInteger();
    if (standardOutputOffset > state->standardOutput.size() || standardErrorOffset > state->standardError.size()) {
        return errorResponse(QStringLiteral("invalid_offset"), QStringLiteral("output offset exceeds available output"));
    }
    const qsizetype standardOutputPosition = static_cast<qsizetype>(standardOutputOffset);
    const qsizetype standardErrorPosition = static_cast<qsizetype>(standardErrorOffset);
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operationId"), operationId},
        {QStringLiteral("running"), true},
        {QStringLiteral("standardOutput"), state->standardOutput.mid(standardOutputPosition)},
        {QStringLiteral("standardError"), state->standardError.mid(standardErrorPosition)},
        {QStringLiteral("standardOutputOffset"), state->standardOutput.size()},
        {QStringLiteral("standardErrorOffset"), state->standardError.size()},
    };
}

} // namespace cj::process
