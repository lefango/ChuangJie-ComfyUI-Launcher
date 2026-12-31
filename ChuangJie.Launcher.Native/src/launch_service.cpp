#if defined(_WIN32)
#    include <winsock2.h>
#    include <ws2tcpip.h>
#    include <iphlpapi.h>
#endif

#include "launch_service.h"

#include "process_runner.h"
#include "process_tree.hpp"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QHostAddress>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringDecoder>
#include <QStringList>
#include <QUuid>

#if defined(_WIN32)
#    include <WinHTTP.h>
#endif

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace cj::launch {
namespace {

constexpr qsizetype kMaximumLogLines = 4000;
constexpr qsizetype kMaximumLogLineLength = 16 * 1024;

struct LogLine {
    qint64 cursor = 0;
    QString stream;
    QString text;
};

struct Session {
    QString id;
    QString address;
    QString bindHost;
    QString readinessHost;
    quint16 port = 0;
    QString executable;
    QStringList arguments;
    QProcessEnvironment environment;
    QString workingDirectory;
    qint64 readyTimeoutMs = 180000;
    mutable std::mutex mutex;
    std::mutex joinMutex;
    std::condition_variable changed;
    std::deque<LogLine> logLines;
    QString state = QStringLiteral("starting");
    QString errorCode;
    QString errorMessage;
    qint64 nextCursor = 1;
    qint64 droppedCursor = 0;
    qint64 processId = 0;
    std::optional<int> exitCode;
    bool startComplete = false;
    bool startSucceeded = false;
    bool stopRequested = false;
    std::thread worker;

};

struct SessionRegistry {
    std::mutex mutex;
    QHash<QString, std::shared_ptr<Session>> sessions;
};

SessionRegistry& sessionRegistry()
{
    // Keep the registry alive through DLL detach. Joining workers from a static
    // destructor can wait under the Windows loader lock during explicit unload.
    static SessionRegistry* registry = new SessionRegistry;
    return *registry;
}

QJsonObject errorResponse(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    };
}

std::shared_ptr<Session> findSession(const QJsonObject& request, QJsonObject* error)
{
    const QJsonValue sessionIdValue = request.value(QStringLiteral("sessionId"));
    if (!sessionIdValue.isString() || sessionIdValue.toString().isEmpty()) {
        *error = errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("sessionId must be a non-empty string"));
        return {};
    }

    SessionRegistry& registry = sessionRegistry();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.sessions.constFind(sessionIdValue.toString());
    if (found == registry.sessions.cend()) {
        *error = errorResponse(QStringLiteral("session_not_found"), QStringLiteral("launch session was not found"));
        return {};
    }
    return found.value();
}

void appendLogLine(Session& session, const QString& stream, QString text)
{
    if (text.size() > kMaximumLogLineLength) {
        text.truncate(kMaximumLogLineLength);
    }

    {
        std::lock_guard lock(session.mutex);
        session.logLines.push_back(LogLine{session.nextCursor++, stream, std::move(text)});
        if (static_cast<qsizetype>(session.logLines.size()) > kMaximumLogLines) {
            session.droppedCursor = session.logLines.front().cursor;
            session.logLines.pop_front();
        }
    }
    session.changed.notify_all();
}

void consumeOutput(Session& session, const QString& stream, QString& pending, const QString& decoded, bool flush)
{
    pending += decoded;
    pending.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    pending.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    qsizetype newline = pending.indexOf(QLatin1Char('\n'));
    while (newline >= 0) {
        appendLogLine(session, stream, pending.left(newline));
        pending.remove(0, newline + 1);
        newline = pending.indexOf(QLatin1Char('\n'));
    }

    while (pending.size() > kMaximumLogLineLength) {
        appendLogLine(session, stream, pending.left(kMaximumLogLineLength));
        pending.remove(0, kMaximumLogLineLength);
    }
    if (flush && !pending.isEmpty()) {
        appendLogLine(session, stream, pending);
        pending.clear();
    }
}

bool stopRequested(Session& session)
{
    std::lock_guard lock(session.mutex);
    return session.stopRequested;
}

bool isFailed(Session& session)
{
    std::lock_guard lock(session.mutex);
    return session.state == QStringLiteral("failed");
}

void setSessionState(
    Session& session,
    const QString& state,
    const QString& errorCode = {},
    const QString& errorMessage = {},
    std::optional<int> exitCode = std::nullopt)
{
    {
        std::lock_guard lock(session.mutex);
        session.state = state;
        session.errorCode = errorCode;
        session.errorMessage = errorMessage;
        if (exitCode.has_value()) {
            session.exitCode = exitCode;
        }
    }
    session.changed.notify_all();
}

#if defined(_WIN32)
std::optional<std::vector<DWORD>> listeningPids(const QString& host, quint16 port)
{
    const QHostAddress address(host);
    std::vector<DWORD> processIds;
    DWORD size = 0;
    if (address.protocol() == QAbstractSocket::IPv4Protocol) {
        DWORD result = GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
        if (result == ERROR_NO_DATA || (result == NO_ERROR && size == 0)) {
            return processIds;
        }
        if (result == ERROR_INSUFFICIENT_BUFFER && size > 0) {
            std::vector<std::byte> storage(size);
            auto* table = reinterpret_cast<PMIB_TCPTABLE_OWNER_PID>(storage.data());
            result = GetExtendedTcpTable(table, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (result != NO_ERROR) {
                return std::nullopt;
            }
            const quint32 requestedAddress = address.toIPv4Address();
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                if (ntohs(static_cast<u_short>(table->table[i].dwLocalPort)) != port) continue;
                const quint32 localAddress = ntohl(table->table[i].dwLocalAddr);
                if (requestedAddress == 0 || localAddress == 0 || localAddress == requestedAddress) {
                    processIds.push_back(table->table[i].dwOwningPid);
                }
            }
        } else if (result != NO_ERROR) {
            return std::nullopt;
        }
    } else if (address.protocol() == QAbstractSocket::IPv6Protocol) {
        DWORD result = GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_LISTENER, 0);
        if (result == ERROR_NO_DATA || (result == NO_ERROR && size == 0)) {
            return processIds;
        }
        if (result == ERROR_INSUFFICIENT_BUFFER && size > 0) {
            std::vector<std::byte> storage(size);
            auto* table = reinterpret_cast<PMIB_TCP6TABLE_OWNER_PID>(storage.data());
            result = GetExtendedTcpTable(table, &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (result != NO_ERROR) {
                return std::nullopt;
            }
            const Q_IPV6ADDR requestedAddress = address.toIPv6Address();
            const bool requestedWildcard = std::all_of(
                std::begin(requestedAddress.c),
                std::end(requestedAddress.c),
                [](quint8 byte) { return byte == 0; });
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                if (ntohs(static_cast<u_short>(table->table[i].dwLocalPort)) != port) continue;
                IN6_ADDR localAddress{};
                std::memcpy(localAddress.u.Byte, table->table[i].ucLocalAddr, sizeof(table->table[i].ucLocalAddr));
                const bool localWildcard = IN6_IS_ADDR_UNSPECIFIED(&localAddress) != FALSE;
                const bool sameAddress = std::memcmp(
                    requestedAddress.c,
                    table->table[i].ucLocalAddr,
                    sizeof(requestedAddress.c)) == 0;
                if (requestedWildcard || localWildcard || sameAddress) {
                    processIds.push_back(table->table[i].dwOwningPid);
                }
            }
        } else if (result != NO_ERROR) {
            return std::nullopt;
        }
    } else {
        return std::nullopt;
    }
    return processIds;
}

bool processBelongsToJob(DWORD processId, HANDLE job)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (process == nullptr) return false;
    BOOL inJob = FALSE;
    const BOOL queried = IsProcessInJob(process, job, &inJob);
    CloseHandle(process);
    return queried != FALSE && inJob != FALSE;
}

bool terminateJobAndWait(HANDLE job, DWORD exitCode)
{
    if (job == nullptr) return false;
    TerminateJobObject(job, exitCode);
    QElapsedTimer timer;
    timer.start();
    do {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        if (!QueryInformationJobObject(
                job,
                JobObjectBasicAccountingInformation,
                &accounting,
                sizeof(accounting),
                nullptr)) {
            return false;
        }
        if (accounting.ActiveProcesses == 0) return true;
        Sleep(10);
    } while (timer.elapsed() < 5000);
    return false;
}

bool portIsOccupied(const QString& host, quint16 port)
{
    const auto processIds = listeningPids(host, port);
    return !processIds.has_value() || !processIds->empty();
}

bool httpReady(
    Session& session,
    QElapsedTimer& readinessTimer,
    const QString& bindHost,
    const QString& requestHost,
    INTERNET_PORT port,
    HANDLE job)
{
    const auto beforeRequest = listeningPids(bindHost, static_cast<quint16>(port));
    if (!beforeRequest.has_value()
        || std::none_of(beforeRequest->begin(), beforeRequest->end(), [job](DWORD pid) { return processBelongsToJob(pid, job); })) {
        return false;
    }
    HINTERNET winHttpSession = WinHttpOpen(
        L"ChuangJieLauncher/1",
        WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (winHttpSession == nullptr) {
        return false;
    }
    WinHttpSetTimeouts(winHttpSession, 100, 100, 200, 200);

    const std::wstring wideHost = requestHost.toStdWString();
    HINTERNET connection = WinHttpConnect(winHttpSession, wideHost.c_str(), port, 0);
    if (connection == nullptr) {
        WinHttpCloseHandle(winHttpSession);
        return false;
    }
    HINTERNET httpRequest = WinHttpOpenRequest(
        connection,
        L"GET",
        L"/system_stats",
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        0);
    if (httpRequest == nullptr) {
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(winHttpSession);
        return false;
    }
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(httpRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ready = false;
    if (WinHttpSendRequest(httpRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        && WinHttpReceiveResponse(httpRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusCodeSize = sizeof(statusCode);
        if (WinHttpQueryHeaders(
                httpRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &statusCode,
                &statusCodeSize,
                WINHTTP_NO_HEADER_INDEX)
            && statusCode >= 200 && statusCode < 300) {
            QByteArray body;
            DWORD available = 0;
            bool bodyComplete = false;
            while (body.size() < 1024 * 1024
                && readinessTimer.elapsed() < session.readyTimeoutMs
                && !stopRequested(session)) {
                if (!WinHttpQueryDataAvailable(httpRequest, &available)) {
                    break;
                }
                if (available == 0) {
                    bodyComplete = true;
                    break;
                }
                const DWORD remaining = static_cast<DWORD>(1024 * 1024 - body.size());
                const DWORD toRead = std::min(available, remaining);
                QByteArray chunk(static_cast<qsizetype>(toRead), Qt::Uninitialized);
                DWORD bytesRead = 0;
                if (!WinHttpReadData(httpRequest, chunk.data(), toRead, &bytesRead) || bytesRead == 0) {
                    break;
                }
                chunk.resize(static_cast<qsizetype>(bytesRead));
                body.append(chunk);
            }

            QJsonParseError parseError;
            const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
            ready = bodyComplete
                && readinessTimer.elapsed() < session.readyTimeoutMs
                && !stopRequested(session)
                && parseError.error == QJsonParseError::NoError
                && document.isObject()
                && document.object().contains(QStringLiteral("system"));
        }
    }

    const auto afterResponse = listeningPids(bindHost, static_cast<quint16>(port));
    const bool ownedListenerStillPresent = afterResponse.has_value()
        && std::any_of(beforeRequest->begin(), beforeRequest->end(), [job, &afterResponse](DWORD pid) {
            return processBelongsToJob(pid, job)
                && std::find(afterResponse->begin(), afterResponse->end(), pid) != afterResponse->end();
        });
    WinHttpCloseHandle(httpRequest);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(winHttpSession);
    return ready && ownedListenerStillPresent;
}
#endif

void runWorker(const std::shared_ptr<Session>& session)
{
    QProcess process;
    process.setProgram(session->executable);
    process.setArguments(session->arguments);
    process.setProcessEnvironment(session->environment);
    process.setProcessChannelMode(QProcess::SeparateChannels);
    if (!session->workingDirectory.isEmpty()) {
        process.setWorkingDirectory(session->workingDirectory);
    }

#if defined(_WIN32)
    cj::process::JobLaunchContext launchContext;
    if (!launchContext.valid()) {
        {
            std::lock_guard lock(session->mutex);
            session->startComplete = true;
            session->startSucceeded = false;
        }
        setSessionState(*session, QStringLiteral("failed"), QStringLiteral("process_setup_failed"), launchContext.error());
        return;
    }
    process.setCreateProcessArgumentsModifier([&launchContext](QProcess::CreateProcessArguments* arguments) {
        launchContext.modify(arguments);
    });
#else
    {
        std::lock_guard lock(session->mutex);
        session->startComplete = true;
        session->startSucceeded = false;
    }
    setSessionState(
        *session,
        QStringLiteral("failed"),
        QStringLiteral("platform_unsupported"),
        QStringLiteral("owned process trees require Windows"));
    return;
#endif

    process.start();
    const bool started = process.waitForStarted(30000);
    {
        std::lock_guard lock(session->mutex);
        session->startComplete = true;
        session->startSucceeded = started;
        if (started) {
            session->processId = static_cast<qint64>(process.processId());
        }
    }
    session->changed.notify_all();
    if (!started) {
        setSessionState(*session, QStringLiteral("failed"), QStringLiteral("process_start_failed"), process.errorString());
        return;
    }

    process.closeWriteChannel();
    QStringDecoder outputDecoder(QStringDecoder::Utf8);
    QStringDecoder errorDecoder(QStringDecoder::Utf8);
    QString outputPending;
    QString errorPending;
    QElapsedTimer readinessTimer;
    readinessTimer.start();
    QElapsedTimer probeTimer;
    probeTimer.invalidate();
    bool ready = false;
    bool requestedStop = false;
    bool readinessTimedOut = false;
    bool processTreeStopped = true;

    while (process.state() != QProcess::NotRunning) {
        const QByteArray standardOutput = process.readAllStandardOutput();
        const QByteArray standardError = process.readAllStandardError();
        if (!standardOutput.isEmpty()) {
            consumeOutput(*session, QStringLiteral("stdout"), outputPending, outputDecoder(standardOutput), false);
        }
        if (!standardError.isEmpty()) {
            consumeOutput(*session, QStringLiteral("stderr"), errorPending, errorDecoder(standardError), false);
        }

        if (stopRequested(*session)) {
            requestedStop = true;
#if defined(_WIN32)
            processTreeStopped = terminateJobAndWait(launchContext.job(), 1);
#endif
            if (!process.waitForFinished(5000)) {
                process.kill();
                process.waitForFinished(5000);
#if defined(_WIN32)
                processTreeStopped = terminateJobAndWait(launchContext.job(), 1) && processTreeStopped;
#endif
            }
            break;
        }
#if defined(_WIN32)
        if (!ready && (!probeTimer.isValid() || probeTimer.elapsed() >= 250)) {
            probeTimer.restart();
            const bool endpointReady = httpReady(
                *session,
                readinessTimer,
                session->bindHost,
                session->readinessHost,
                static_cast<INTERNET_PORT>(session->port),
                launchContext.job());
            if (endpointReady
                && readinessTimer.elapsed() < session->readyTimeoutMs
                && !stopRequested(*session)) {
                ready = true;
                {
                    std::lock_guard lock(session->mutex);
                    if (session->state == QStringLiteral("starting")) {
                        session->state = QStringLiteral("running");
                    }
                }
                session->changed.notify_all();
            }
        }
#endif
        if (!ready && readinessTimer.elapsed() >= session->readyTimeoutMs) {
            readinessTimedOut = true;
#if defined(_WIN32)
            processTreeStopped = terminateJobAndWait(launchContext.job(), 1);
#endif
            if (!process.waitForFinished(5000)) {
                process.kill();
                process.waitForFinished(5000);
#if defined(_WIN32)
                processTreeStopped = terminateJobAndWait(launchContext.job(), 1) && processTreeStopped;
#endif
            }
            break;
        }
        process.waitForReadyRead(50);
    }

    if (process.state() != QProcess::NotRunning) {
#if defined(_WIN32)
        processTreeStopped = terminateJobAndWait(launchContext.job(), 1) && processTreeStopped;
#endif
        if (!process.waitForFinished(5000)) {
            process.kill();
            process.waitForFinished(5000);
#if defined(_WIN32)
            processTreeStopped = terminateJobAndWait(launchContext.job(), 1) && processTreeStopped;
#endif
        }
    }
#if defined(_WIN32)
    if (!requestedStop && !isFailed(*session) && process.state() == QProcess::NotRunning) {
        processTreeStopped = terminateJobAndWait(launchContext.job(), 1) && processTreeStopped;
    }
#endif
    const QByteArray remainingOutput = process.readAllStandardOutput();
    const QByteArray remainingError = process.readAllStandardError();
    if (!remainingOutput.isEmpty()) {
        consumeOutput(*session, QStringLiteral("stdout"), outputPending, outputDecoder(remainingOutput), false);
    }
    if (!remainingError.isEmpty()) {
        consumeOutput(*session, QStringLiteral("stderr"), errorPending, errorDecoder(remainingError), false);
    }
    consumeOutput(*session, QStringLiteral("stdout"), outputPending, outputDecoder(QByteArray()), true);
    consumeOutput(*session, QStringLiteral("stderr"), errorPending, errorDecoder(QByteArray()), true);

    const std::optional<int> exitCode = process.exitStatus() == QProcess::NormalExit
        ? std::optional<int>(process.exitCode())
        : std::nullopt;
    if (requestedStop) {
        if (processTreeStopped) {
            setSessionState(*session, QStringLiteral("stopped"), {}, {}, exitCode);
        } else {
            launchContext.closeJob();
            setSessionState(
                *session,
                QStringLiteral("failed"),
                QStringLiteral("process_tree_termination_failed"),
                QStringLiteral("unable to confirm that the ComfyUI process tree stopped"),
                exitCode);
        }
    } else if (readinessTimedOut) {
        if (processTreeStopped) {
            setSessionState(
                *session,
                QStringLiteral("failed"),
                QStringLiteral("readiness_timeout"),
                QStringLiteral("ComfyUI did not become ready before the startup timeout"),
                exitCode);
        } else {
            launchContext.closeJob();
            setSessionState(
                *session,
                QStringLiteral("failed"),
                QStringLiteral("process_tree_termination_failed"),
                QStringLiteral("unable to confirm that the ComfyUI process tree stopped"),
                exitCode);
        }
    } else if (!isFailed(*session)) {
        if (!processTreeStopped) {
            launchContext.closeJob();
            setSessionState(
                *session,
                QStringLiteral("failed"),
                QStringLiteral("process_tree_termination_failed"),
                QStringLiteral("unable to confirm that the ComfyUI process tree stopped"),
                exitCode);
        } else {
            setSessionState(
                *session,
                QStringLiteral("failed"),
                QStringLiteral("process_exited"),
                QStringLiteral("ComfyUI exited"),
                exitCode);
        }
    }
}

QJsonObject statusFor(const Session& session)
{
    std::lock_guard lock(session.mutex);
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("sessionId"), session.id},
        {QStringLiteral("state"), session.state},
        {QStringLiteral("pid"), session.processId > 0 ? QJsonValue(session.processId) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("address"), session.address},
        {QStringLiteral("exitCode"), session.exitCode.has_value() ? QJsonValue(*session.exitCode) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("errorCode"), session.errorCode.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(session.errorCode)},
        {QStringLiteral("errorMessage"), session.errorMessage.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(session.errorMessage)},
    };
}

} // namespace

QJsonObject start(const QJsonObject& request, CancelledCallback cancelled)
{
    const auto cancellationRequested = [&cancelled] {
        if (!cancelled) {
            return false;
        }
        try {
            return cancelled();
        } catch (...) {
            return true;
        }
    };
    if (cancellationRequested()) {
        return errorResponse(
            QStringLiteral("cancelled"),
            QStringLiteral("ComfyUI launch was cancelled"));
    }
    const QJsonValue executableValue = request.value(QStringLiteral("executable"));
    const QJsonValue argumentsValue = request.value(QStringLiteral("arguments"));
    const QJsonValue workingDirectoryValue = request.value(QStringLiteral("workingDirectory"));
    const QJsonValue hostValue = request.value(QStringLiteral("host"));
    const QJsonValue portValue = request.value(QStringLiteral("port"));
    const QJsonValue timeoutValue = request.value(QStringLiteral("readyTimeoutMs"));
    if (!executableValue.isString() || executableValue.toString().isEmpty() || !argumentsValue.isArray()) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("executable and arguments are required"));
    }
    if ((!workingDirectoryValue.isUndefined() && !workingDirectoryValue.isString())
        || (!workingDirectoryValue.toString().isEmpty() && !QFileInfo(workingDirectoryValue.toString()).isAbsolute())) {
        return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("workingDirectory must be an absolute string"));
    }
    if (!hostValue.isString() || hostValue.toString().isEmpty() || !portValue.isDouble()
        || portValue.toInteger(-1) < 1 || portValue.toInteger(-1) > 65535) {
        return errorResponse(QStringLiteral("invalid_address"), QStringLiteral("host and port must identify a valid HTTP endpoint"));
    }
    QHostAddress hostAddress;
    if (!hostAddress.setAddress(hostValue.toString())) {
        return errorResponse(QStringLiteral("invalid_address"), QStringLiteral("host must be a valid IPv4 or IPv6 address"));
    }
    if (!timeoutValue.isUndefined() && (!timeoutValue.isDouble() || timeoutValue.toInteger(-1) <= 0)) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("readyTimeoutMs must be a positive integer"));
    }

    const QJsonObject prepared = cj::process::prepare(request);
    if (!prepared.value(QStringLiteral("ok")).toBool()) {
        return prepared;
    }
    auto session = std::make_shared<Session>();
    session->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    session->executable = executableValue.toString();
    session->workingDirectory = workingDirectoryValue.toString();
    session->readyTimeoutMs = timeoutValue.isUndefined() ? 180000 : timeoutValue.toInteger();
    const QString configuredHost = hostValue.toString();
    session->bindHost = configuredHost;
    session->readinessHost = configuredHost == QStringLiteral("0.0.0.0")
        ? QStringLiteral("127.0.0.1")
        : configuredHost == QStringLiteral("::")
            ? QStringLiteral("::1")
            : configuredHost;
    session->port = static_cast<quint16>(portValue.toInteger());
#if defined(_WIN32)
    if (portIsOccupied(session->bindHost, session->port)) {
        return errorResponse(QStringLiteral("address_in_use"), QStringLiteral("the requested port is already listening"));
    }
#endif
    session->address = session->readinessHost.contains(QLatin1Char(':'))
        ? QStringLiteral("http://[%1]:%2/").arg(session->readinessHost).arg(session->port)
        : QStringLiteral("http://%1:%2/").arg(session->readinessHost).arg(session->port);

    const QJsonArray arguments = prepared.value(QStringLiteral("arguments")).toArray();
    session->arguments.reserve(arguments.size());
    for (const QJsonValue& argument : arguments) {
        if (!argument.isString()) {
            return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("arguments must contain strings"));
        }
        session->arguments.append(argument.toString());
    }
    session->environment = QProcessEnvironment::systemEnvironment();
    const QJsonObject environment = prepared.value(QStringLiteral("environment")).toObject();
    for (auto it = environment.constBegin(); it != environment.constEnd(); ++it) {
        if (it.value().isString()) {
            session->environment.insert(it.key(), it.value().toString());
        }
    }
    const QJsonValue rawEnvironmentValue = request.value(QStringLiteral("environment"));
    if (rawEnvironmentValue.isObject()) {
        const QJsonObject rawEnvironment = rawEnvironmentValue.toObject();
        for (auto it = rawEnvironment.constBegin(); it != rawEnvironment.constEnd(); ++it) {
            if (it.value().isNull()) {
                session->environment.remove(it.key());
            }
        }
    }

    {
        SessionRegistry& registry = sessionRegistry();
        std::lock_guard lock(registry.mutex);
        registry.sessions.insert(session->id, session);
    }
    try {
        session->worker = std::thread([session] { runWorker(session); });
    } catch (...) {
        SessionRegistry& registry = sessionRegistry();
        std::lock_guard lock(registry.mutex);
        registry.sessions.remove(session->id);
        return errorResponse(QStringLiteral("process_start_failed"), QStringLiteral("unable to start native launch worker"));
    }

    {
        std::unique_lock lock(session->mutex);
        const auto ready = [&session] { return session->startComplete; };
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(31);
        while (!session->startComplete
               && std::chrono::steady_clock::now() < deadline) {
            session->changed.wait_for(lock, std::chrono::milliseconds(100));
            if (!session->startComplete && cancellationRequested()) {
                session->stopRequested = true;
                session->changed.notify_all();
                break;
            }
        }
        if (cancellationRequested() && !session->startComplete) {
            // Let the worker observe the stop request and finish its process
            // handshake before reporting the cancellation to the host.
            session->changed.wait_for(
                lock, std::chrono::seconds(5), ready);
        }
        const bool cancelledLaunch = cancellationRequested();
        if (cancelledLaunch) {
            session->stopRequested = true;
        }
        if ((!session->startComplete || !session->startSucceeded)
            && !cancelledLaunch) {
            lock.unlock();
            {
                std::lock_guard joinLock(session->joinMutex);
                if (session->worker.joinable()) {
                    session->worker.join();
                }
            }
            {
                SessionRegistry& registry = sessionRegistry();
                std::lock_guard registryLock(registry.mutex);
                registry.sessions.remove(session->id);
            }
            const QJsonObject failure = statusFor(*session);
            return errorResponse(
                failure.value(QStringLiteral("errorCode")).toString(QStringLiteral("process_start_failed")),
                failure.value(QStringLiteral("errorMessage")).toString(QStringLiteral("unable to start ComfyUI")));
        }
        if (cancelledLaunch) {
            lock.unlock();
            {
                std::lock_guard joinLock(session->joinMutex);
                if (session->worker.joinable()) {
                    session->worker.join();
                }
            }
            {
                std::lock_guard registryLock(sessionRegistry().mutex);
                sessionRegistry().sessions.remove(session->id);
            }
            QJsonObject response = errorResponse(
                QStringLiteral("cancelled"),
                QStringLiteral("ComfyUI launch was cancelled"));
            response.insert(QStringLiteral("sessionId"), session->id);
            return response;
        }
    }
    return statusFor(*session);
}

QJsonObject status(const QJsonObject& request)
{
    QJsonObject error;
    const auto session = findSession(request, &error);
    return session ? statusFor(*session) : error;
}

QJsonObject logs(const QJsonObject& request)
{
    QJsonObject error;
    const auto session = findSession(request, &error);
    if (!session) {
        return error;
    }
    const QJsonValue cursorValue = request.value(QStringLiteral("cursor"));
    const QJsonValue limitValue = request.value(QStringLiteral("limit"));
    if ((!cursorValue.isUndefined() && (!cursorValue.isDouble() || cursorValue.toInteger(-1) < 0))
        || (!limitValue.isUndefined()
            && (!limitValue.isDouble() || limitValue.toInteger(-1) < 1 || limitValue.toInteger(-1) > 1000))) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("cursor or limit is invalid"));
    }
    const qint64 cursor = cursorValue.isUndefined() ? 0 : cursorValue.toInteger();
    const qsizetype limit = limitValue.isUndefined() ? 200 : static_cast<qsizetype>(limitValue.toInteger());
    QJsonArray entries;
    qint64 nextCursor = cursor;
    bool truncated = false;
    {
        std::lock_guard lock(session->mutex);
        truncated = cursor < session->droppedCursor;
        for (const LogLine& line : session->logLines) {
            if (line.cursor <= cursor) {
                continue;
            }
            if (static_cast<qsizetype>(entries.size()) >= limit) {
                break;
            }
            entries.append(QJsonObject{
                {QStringLiteral("cursor"), line.cursor},
                {QStringLiteral("stream"), line.stream},
                {QStringLiteral("text"), line.text},
            });
            nextCursor = line.cursor;
        }
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("sessionId"), session->id},
        {QStringLiteral("cursor"), nextCursor},
        {QStringLiteral("entries"), entries},
        {QStringLiteral("truncated"), truncated},
    };
}

QJsonObject stop(const QJsonObject& request)
{
    QJsonObject error;
    const auto session = findSession(request, &error);
    if (!session) {
        return error;
    }
    {
        std::lock_guard lock(session->mutex);
        if (session->state != QStringLiteral("stopped") && session->state != QStringLiteral("failed")) {
            session->state = QStringLiteral("stopping");
            session->stopRequested = true;
        }
    }
    session->changed.notify_all();
    {
        std::lock_guard joinLock(session->joinMutex);
        if (session->worker.joinable()) {
            session->worker.join();
        }
    }
    return statusFor(*session);
}

QJsonObject release(const QJsonObject& request)
{
    QJsonObject error;
    const auto session = findSession(request, &error);
    if (!session) {
        return error;
    }
    {
        std::lock_guard lock(session->mutex);
        if (session->state != QStringLiteral("stopped") && session->state != QStringLiteral("failed")) {
            return errorResponse(QStringLiteral("session_running"), QStringLiteral("launch session must be stopped before release"));
        }
    }
    {
        std::lock_guard joinLock(session->joinMutex);
        if (session->worker.joinable()) {
            session->worker.join();
        }
    }
    SessionRegistry& registry = sessionRegistry();
    std::lock_guard registryLock(registry.mutex);
    registry.sessions.remove(session->id);
    return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), session->id}};
}

} // namespace cj::launch
