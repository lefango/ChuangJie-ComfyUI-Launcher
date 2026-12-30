#if defined(_WIN32)
#    include <winsock2.h>
#    include <ws2tcpip.h>
#    include <iphlpapi.h>
#endif

#include "cj/business/models/bridge.hpp"

#include <QDir>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

namespace cj::business::models {
namespace {

QString normalizedPath(const QString& value)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(value));
}

bool pathEqual(const QString& left, const QString& right)
{
#if defined(Q_OS_WIN)
    return normalizedPath(left).compare(normalizedPath(right), Qt::CaseInsensitive) == 0;
#else
    return normalizedPath(left) == normalizedPath(right);
#endif
}

bool isAbsolutePath(const QString& value)
{
    return !value.isEmpty() && QFileInfo(value).isAbsolute();
}

QString bridgeErrorCode(const QString& bridgeCode)
{
    if (bridgeCode.isEmpty())
        return QStringLiteral("bridge_error");
    return bridgeCode.toLower();
}

class WindowsJob final {
public:
    WindowsJob()
    {
#if defined(_WIN32)
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_ == nullptr)
            return;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            valid_ = true;
#endif
    }

    ~WindowsJob()
    {
#if defined(_WIN32)
        if (job_ != nullptr)
            CloseHandle(job_);
#endif
    }

    WindowsJob(const WindowsJob&) = delete;
    WindowsJob& operator=(const WindowsJob&) = delete;

    bool valid() const { return valid_; }

#if defined(_WIN32)
    HANDLE handle() const { return job_; }
    void terminate()
    {
        if (job_ != nullptr)
            TerminateJobObject(job_, 1);
    }

    bool assign(qint64 processId)
    {
        if (job_ == nullptr)
            return false;
        HANDLE process = OpenProcess(
            PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
            FALSE,
            static_cast<DWORD>(processId));
        if (process == nullptr)
            return false;
        const BOOL assigned = AssignProcessToJobObject(job_, process);
        CloseHandle(process);
        return assigned != FALSE;
    }
#else
    void terminate() {}
    bool assign(qint64) { return false; }
#endif

private:
    bool valid_ = false;
#if defined(_WIN32)
    HANDLE job_ = nullptr;
#endif
};

struct LocalLease final : EnvironmentLease {
    bool locked = false;

    ~LocalLease() override
    {
#if defined(_WIN32)
        if (handle_ == INVALID_HANDLE_VALUE)
            return;
        if (locked) {
            OVERLAPPED overlapped{};
            UnlockFileEx(handle_, 0, 1, 0, &overlapped);
        }
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
#endif
    }

#if defined(_WIN32)
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#endif
};

bool localAddressMatches(const QHostAddress& address)
{
    if (address.isLoopback())
        return true;
    if (address.isNull())
        return false;
    const auto interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& iface : interfaces) {
        if (!(iface.flags() & QNetworkInterface::IsUp))
            continue;
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            if (entry.ip() == address)
                return true;
        }
    }
    return false;
}

bool portIsListening(const QHostAddress& address, int port)
{
    if (port < 1 || port > 65535)
        return false;
#if defined(_WIN32)
    bool found = false;
    auto inspectIpv4 = [&](const MIB_TCPROW_OWNER_PID& row) {
        const quint16 listeningPort = qFromBigEndian<quint16>(
            reinterpret_cast<const uchar*>(&row.dwLocalPort));
        if (listeningPort != static_cast<quint16>(port))
            return;
        const quint32 requested = address.protocol() == QAbstractSocket::IPv4Protocol
            ? address.toIPv4Address()
            : 0;
        const quint32 listening = ntohl(static_cast<quint32>(row.dwLocalAddr));
        if (requested == 0 || listening == 0 || listening == requested)
            found = true;
    };
    auto inspectIpv6 = [&](const MIB_TCP6ROW_OWNER_PID& row) {
        const quint16 listeningPort = qFromBigEndian<quint16>(
            reinterpret_cast<const uchar*>(&row.dwLocalPort));
        if (listeningPort != static_cast<quint16>(port))
            return;
        if (address.protocol() != QAbstractSocket::IPv6Protocol)
            return;
        const Q_IPV6ADDR requested = address.toIPv6Address();
        const bool requestedWildcard = std::all_of(
            std::begin(requested.c),
            std::end(requested.c),
            [](quint8 byte) { return byte == 0; });
        IN6_ADDR listening{};
        std::memcpy(listening.u.Byte, row.ucLocalAddr, sizeof(row.ucLocalAddr));
        const bool listeningWildcard = IN6_IS_ADDR_UNSPECIFIED(&listening) != FALSE;
        const bool sameAddress = std::memcmp(
            requested.c,
            row.ucLocalAddr,
            sizeof(requested.c)) == 0;
        if (requestedWildcard || listeningWildcard || sameAddress)
            found = true;
    };
    for (const ULONG family : {AF_INET, AF_INET6}) {
        if (family == AF_INET && address.protocol() != QAbstractSocket::IPv4Protocol)
            continue;
        if (family == AF_INET6 && address.protocol() != QAbstractSocket::IPv6Protocol)
            continue;
        DWORD size = 0;
        DWORD result = GetExtendedTcpTable(
            nullptr, &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
        if (result == ERROR_NO_DATA || (result == NO_ERROR && size == 0))
            continue;
        if (result != ERROR_INSUFFICIENT_BUFFER || size == 0)
            continue;
        QByteArray storage(static_cast<qsizetype>(size), Qt::Uninitialized);
        result = GetExtendedTcpTable(
            storage.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
        if (result != NO_ERROR)
            continue;
        if (family == AF_INET) {
            const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(storage.constData());
            for (DWORD index = 0; index < table->dwNumEntries; ++index)
                inspectIpv4(table->table[index]);
        } else {
            const auto* table = reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(storage.constData());
            for (DWORD index = 0; index < table->dwNumEntries; ++index)
                inspectIpv6(table->table[index]);
        }
    }
    return found;
#else
    Q_UNUSED(address);
    return false;
#endif
}

} // namespace

QString scopeName(LibraryScope scope)
{
    switch (scope) {
    case LibraryScope::Lora: return QStringLiteral("lora");
    case LibraryScope::Model: return QStringLiteral("model");
    case LibraryScope::Clip: return QStringLiteral("clip");
    case LibraryScope::Vae: return QStringLiteral("vae");
    }
    return QStringLiteral("lora");
}

bool parseScope(const QString& value, LibraryScope* scope)
{
    if (value == QStringLiteral("lora"))
        *scope = LibraryScope::Lora;
    else if (value == QStringLiteral("model"))
        *scope = LibraryScope::Model;
    else if (value == QStringLiteral("clip"))
        *scope = LibraryScope::Clip;
    else if (value == QStringLiteral("vae"))
        *scope = LibraryScope::Vae;
    else
        return false;
    return true;
}

QStringList scopeFolderNames(LibraryScope scope)
{
    switch (scope) {
    case LibraryScope::Lora: return {QStringLiteral("loras")};
    case LibraryScope::Model: return {QStringLiteral("diffusion_models")};
    case LibraryScope::Clip: return {QStringLiteral("text_encoders"), QStringLiteral("clip")};
    case LibraryScope::Vae: return {QStringLiteral("vae")};
    }
    return {};
}

bool isWriteOperation(const QString& operation)
{
    static const QStringList writes = {
        QStringLiteral("lora"),
        QStringLiteral("model"),
        QStringLiteral("category"),
        QStringLiteral("covers"),
        QStringLiteral("preset"),
        QStringLiteral("prepare-folder"),
        QStringLiteral("delete"),
        QStringLiteral("delete-empty-category"),
        QStringLiteral("delete-lora-file"),
        QStringLiteral("relink"),
        QStringLiteral("organize"),
        QStringLiteral("organize-preview"),
    };
    return writes.contains(operation);
}

bool isReadOperation(const QString& operation)
{
    static const QStringList reads = {
        QStringLiteral("describe"),
        QStringLiteral("library"),
        QStringLiteral("previews"),
        QStringLiteral("cover"),
        QStringLiteral("preset-read"),
        QStringLiteral("apply"),
        QStringLiteral("sync"),
    };
    return reads.contains(operation);
}

bool sameIdentity(const QJsonValue& leftValue, const QJsonValue& rightValue, bool includeScope)
{
    if (!leftValue.isObject() || !rightValue.isObject())
        return false;
    const QJsonObject left = leftValue.toObject();
    const QJsonObject right = rightValue.toObject();
    const QStringList stringFields = includeScope
        ? QStringList{QStringLiteral("scope"), QStringLiteral("comfyPath"), QStringLiteral("userDirectory"),
            QStringLiteral("userId"), QStringLiteral("libraryPath")}
        : QStringList{QStringLiteral("comfyPath"), QStringLiteral("userDirectory"),
            QStringLiteral("userId"), QStringLiteral("libraryPath")};
    for (const QString& field : stringFields) {
        const QJsonValue a = left.value(field);
        const QJsonValue b = right.value(field);
        if (!a.isString() || !b.isString() || a.toString().isEmpty() || b.toString().isEmpty())
            return false;
        const bool equal = (field == QStringLiteral("userId")
                || field == QStringLiteral("scope"))
            ? a.toString() == b.toString()
            : pathEqual(a.toString(), b.toString());
        if (!equal)
            return false;
    }
    const QJsonValue leftRoots = left.value(QStringLiteral("roots"));
    const QJsonValue rightRoots = right.value(QStringLiteral("roots"));
    if (!leftRoots.isArray() || !rightRoots.isArray())
        return false;
    const QJsonArray a = leftRoots.toArray();
    const QJsonArray b = rightRoots.toArray();
    if (a.isEmpty() || a.size() != b.size())
        return false;
    for (qsizetype index = 0; index < a.size(); ++index) {
        if (!a.at(index).isString() || !b.at(index).isString()
            || !pathEqual(a.at(index).toString(), b.at(index).toString()))
            return false;
    }
    return true;
}

QByteArray identityHeader(const QJsonValue& identity)
{
    if (!identity.isObject())
        return {};
    return QJsonDocument(identity.toObject()).toJson(QJsonDocument::Compact).toBase64();
}

bool resolveLocalHost(const QString& host, QString* resolved, QString* error)
{
    QHostAddress address;
    if (!address.setAddress(host)) {
        if (error != nullptr)
            *error = QStringLiteral("资料库联动要求当前环境监听本机 IP 地址。");
        return false;
    }
    if (address == QHostAddress::AnyIPv4)
        address = QHostAddress::LocalHost;
    else if (address == QHostAddress::AnyIPv6)
        address = QHostAddress::LocalHostIPv6;
    else if (!localAddressMatches(address)) {
        if (error != nullptr)
            *error = QStringLiteral("资料库只允许连接本机所选环境，不能连接远程主机。");
        return false;
    }
    if (resolved != nullptr)
        *resolved = address.toString();
    return true;
}

BridgeClient::BridgeClient(ProcessPort& process,
    HttpPort& http,
    EnvironmentPort& environment,
    BridgeTimeouts timeouts)
    : process_(process), http_(http), environment_(environment), timeouts_(timeouts)
{
}

QString BridgeClient::resolvedHost(const BridgeEnvironment& environment, QString* error) const
{
    QString host;
    if (!resolveLocalHost(environment.host, &host, error))
        return {};
    return host;
}

BridgeResponse BridgeClient::invokeLocal(const BridgeEnvironment& environment,
    const BridgeRequest& request,
    std::atomic_bool* cancel) const
{
    BridgeResponse response;
    if (environment.comfyPath.trimmed().isEmpty() || !isAbsolutePath(environment.comfyPath)) {
        response.error = QStringLiteral("comfyPath 必须是绝对路径。");
        response.code = QStringLiteral("invalid_path");
        return response;
    }
    if (environment.pythonPath.trimmed().isEmpty() || environment.bridgePath.trimmed().isEmpty()) {
        response.error = QStringLiteral("Python 或 bridge 脚本路径缺失。");
        response.code = QStringLiteral("invalid_arguments");
        return response;
    }
    if (!QFileInfo::exists(environment.bridgePath)) {
        response.error = QStringLiteral("本地服务桥接文件缺失，请重新安装启动器。");
        response.code = QStringLiteral("service_missing");
        return response;
    }

    QJsonObject payload{
        {QStringLiteral("comfyPath"), normalizedPath(environment.comfyPath)},
        {QStringLiteral("userId"), environment.userId},
        {QStringLiteral("host"), environment.host},
        {QStringLiteral("port"), environment.port},
        {QStringLiteral("operation"), request.operation},
        {QStringLiteral("body"), request.body},
        {QStringLiteral("query"), request.query},
        {QStringLiteral("extraArguments"), environment.extraArguments},
    };
    if (!environment.extraModelPaths.isUndefined())
        payload.insert(QStringLiteral("extraModelPaths"), environment.extraModelPaths);
    if (!environment.outputDirectory.isEmpty())
        payload.insert(QStringLiteral("outputDirectory"), normalizedPath(environment.outputDirectory));
    if (!request.expectedIdentity.isUndefined())
        payload.insert(QStringLiteral("expectedIdentity"), request.expectedIdentity);

    const bool offlineAllowed = environment_.canProvideOfflineProof(environment.comfyPath);
    payload.insert(QStringLiteral("offlineProof"), QJsonObject{
        {QStringLiteral("parentPid"), environment_.currentProcessId()},
        {QStringLiteral("state"), offlineAllowed ? QStringLiteral("stopped") : QStringLiteral("unknown")},
        {QStringLiteral("launchesBlocked"), offlineAllowed},
    });

    const QByteArray input = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    if (input.size() > timeouts_.maxRequestBytes) {
        response.error = QStringLiteral("请求过大。");
        response.code = QStringLiteral("invalid");
        return response;
    }

    ProcessInvocation invocation;
    invocation.executable = environment.pythonPath;
    invocation.arguments = {QStringLiteral("-B"), normalizedPath(environment.bridgePath)};
    invocation.workingDirectory = normalizedPath(environment.comfyPath);
    invocation.environment = {
        {QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8")},
        {QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1")},
        {QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1")},
    };
    invocation.standardInput = input;
    invocation.cancelOnRequest = !isWriteOperation(request.operation);

    const std::chrono::milliseconds timeout = isWriteOperation(request.operation)
        ? timeouts_.write
        : timeouts_.read;
    const ProcessOutcome outcome = process_.run(invocation, cancel, timeout);
    if (outcome.cancelled) {
        response.cancelled = true;
        response.code = QStringLiteral("cancelled");
        response.error = QStringLiteral("操作已取消。");
        response.uncertainWrite = isWriteOperation(request.operation);
        return response;
    }
    if (outcome.timedOut) {
        response.timedOut = true;
        response.code = QStringLiteral("timeout");
        response.uncertainWrite = isWriteOperation(request.operation);
        response.error = response.uncertainWrite
            ? QStringLiteral("本地服务超时，写入结果尚未确认，草稿已保留；请刷新触发事务恢复，核对资料及文件后重试。")
            : QStringLiteral("本地服务超时。");
        return response;
    }
    if (outcome.startFailed) {
        response.transportFailed = true;
        response.code = QStringLiteral("process_start_failed");
        response.uncertainWrite = isWriteOperation(request.operation);
        const QString detail = outcome.error.isEmpty()
            ? QString::fromUtf8(outcome.standardError.left(500))
            : outcome.error;
        response.error = response.uncertainWrite
            ? QStringLiteral("本地服务异常退出，写入结果尚未确认；请刷新核对资料，草稿已保留。")
            : QStringLiteral("本地服务异常退出。");
        if (!detail.isEmpty())
            response.error += QStringLiteral(" ") + detail;
        return response;
    }
    if (outcome.outputTooLarge) {
        response.transportFailed = true;
        response.code = QStringLiteral("response_too_large");
        response.uncertainWrite = isWriteOperation(request.operation);
        response.error = QStringLiteral("本地服务响应超过安全大小限制。");
        return response;
    }
    if (outcome.exitCode != 0) {
        response.transportFailed = true;
        response.code = QStringLiteral("bridge_error");
        response.uncertainWrite = isWriteOperation(request.operation);
        response.error = response.uncertainWrite
            ? QStringLiteral("本地服务异常退出，写入结果尚未确认；请刷新核对资料，草稿已保留。")
            : QStringLiteral("本地服务异常退出。");
        return response;
    }
    const QList<QByteArray> lines = outcome.standardOutput.split('\n');
    QByteArray lastLine;
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
        const QByteArray candidate = it->trimmed();
        if (!candidate.isEmpty()) {
            lastLine = candidate;
            break;
        }
    }
    if (lastLine.isEmpty()) {
        response.transportFailed = true;
        response.code = QStringLiteral("bridge_error");
        response.uncertainWrite = isWriteOperation(request.operation);
        response.error = QStringLiteral("本地服务未返回结果：")
            + QString::fromUtf8(outcome.standardError.left(500));
        return response;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(lastLine, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        response.transportFailed = true;
        response.code = QStringLiteral("bridge_error");
        response.uncertainWrite = isWriteOperation(request.operation);
        response.error = QStringLiteral("本地服务返回了无效的 JSON 结果。");
        return response;
    }
    const QJsonObject envelope = document.object();
    if (!envelope.value(QStringLiteral("ok")).isBool()) {
        response.transportFailed = true;
        response.code = QStringLiteral("bridge_error");
        response.uncertainWrite = isWriteOperation(request.operation);
        response.error = QStringLiteral("本地服务结果缺少 ok 字段。");
        return response;
    }
    response.ok = envelope.value(QStringLiteral("ok")).toBool();
    if (response.ok) {
        response.result = envelope.value(QStringLiteral("result"));
        return response;
    }
    response.error = envelope.value(QStringLiteral("error")).toString(QStringLiteral("本地操作失败"));
    response.code = bridgeErrorCode(envelope.value(QStringLiteral("code")).toString());
    response.uncertainWrite = isWriteOperation(request.operation);
    return response;
}

BridgeResponse BridgeClient::invokeHttp(const BridgeEnvironment& environment,
    const QString& operation,
    const QJsonObject& body,
    const QJsonObject& query,
    const QJsonValue& identity,
    std::atomic_bool* cancel) const
{
    BridgeResponse response;
    if (operation != QStringLiteral("identity")
        && !isReadOperation(operation)
        && !isWriteOperation(operation)) {
        response.error = QStringLiteral("不支持的操作。");
        response.code = QStringLiteral("invalid_operation");
        return response;
    }
    QString hostError;
    const QString host = resolvedHost(environment, &hostError);
    if (host.isEmpty()) {
        response.error = hostError;
        response.code = QStringLiteral("invalid_host");
        return response;
    }
    if (environment.port < 1 || environment.port > 65535) {
        response.error = QStringLiteral("端口必须是 1 至 65535 的整数。");
        response.code = QStringLiteral("invalid");
        return response;
    }

    const QString prefix = QStringLiteral("cj-unified-loader-test/v1/loras/");
    QString relative = prefix + operation;
    const bool get = operation == QStringLiteral("identity")
        || operation == QStringLiteral("library")
        || operation == QStringLiteral("cover");

    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(host);
    url.setPort(environment.port);
    if (operation == QStringLiteral("cover")) {
        const QString key = body.value(QStringLiteral("key")).toString();
        if (!QRegularExpression(QStringLiteral("\\A[0-9a-f]{64}\\.png\\z")).match(key).hasMatch()) {
            response.error = QStringLiteral("封面标识无效。");
            response.code = QStringLiteral("invalid");
            return response;
        }
        url.setPath(QStringLiteral("/") + prefix + QStringLiteral("covers/") + key);
    } else if (operation == QStringLiteral("library")) {
        url.setPath(QStringLiteral("/") + relative);
        QUrlQuery parameters;
        static const QStringList allowed = {
            QStringLiteral("category"), QStringLiteral("q"), QStringLiteral("offset"),
            QStringLiteral("limit"), QStringLiteral("refresh"),
        };
        for (const QString& key : allowed) {
            if (!query.contains(key))
                continue;
            const QJsonValue value = query.value(key);
            if (value.isBool())
                parameters.addQueryItem(key, value.toBool() ? QStringLiteral("true") : QStringLiteral("false"));
            else if (value.isDouble())
                parameters.addQueryItem(key, QString::number(value.toInteger()));
            else if (value.isString())
                parameters.addQueryItem(key, value.toString());
        }
        url.setQuery(parameters);
    } else {
        url.setPath(QStringLiteral("/") + relative);
    }

    HttpRequest request;
    request.url = url;
    request.method = get ? QByteArrayLiteral("GET") : QByteArrayLiteral("POST");
    if (operation != QStringLiteral("identity") && !identity.isUndefined() && !identity.isNull()) {
        const QByteArray header = identityHeader(identity);
        if (header.isEmpty()) {
            response.error = QStringLiteral("资料库身份格式无效。");
            response.code = QStringLiteral("invalid");
            return response;
        }
        request.headers.append({QByteArrayLiteral("X-CJ-LoRA-Identity"), header});
    }
    if (!get) {
        if (operation == QStringLiteral("covers")) {
            const QByteArray encoded = body.value(QStringLiteral("data")).toString().toLatin1();
            const QByteArray bytes = QByteArray::fromBase64(encoded);
            if (bytes.isEmpty() || bytes.size() > timeouts_.maxCoverBytes) {
                response.error = bytes.isEmpty()
                    ? QStringLiteral("封面数据无效。")
                    : QStringLiteral("封面过大，请选择较小图片。");
                response.code = QStringLiteral("invalid");
                return response;
            }
            request.body = bytes;
            request.headers.append({QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/octet-stream")});
        } else {
            request.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
            request.headers.append({QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json; charset=utf-8")});
        }
    }

    const HttpOutcome outcome = http_.send(request, cancel, timeouts_.http);
    response.cancelled = outcome.cancelled;
    response.timedOut = outcome.timedOut;
    response.transportFailed = outcome.transportFailed;
    response.httpStatus = outcome.status;
    if (outcome.cancelled) {
        response.code = QStringLiteral("cancelled");
        response.error = QStringLiteral("操作已取消。");
        response.uncertainWrite = !get;
        return response;
    }
    if (outcome.timedOut) {
        response.code = QStringLiteral("timeout");
        response.uncertainWrite = !get;
        response.error = response.uncertainWrite
            ? QStringLiteral("在线服务超时，写入结果尚未确认；草稿已保留，请刷新核对。")
            : QStringLiteral("在线服务超时。");
        return response;
    }
    if (outcome.transportFailed || outcome.error.size() > 0) {
        response.transportFailed = true;
        response.code = QStringLiteral("connection_error");
        response.uncertainWrite = !get;
        response.error = response.uncertainWrite
            ? QStringLiteral("在线服务通信中断，写入结果尚未确认；草稿已保留，请刷新核对。")
            : QStringLiteral("在线服务通信中断。");
        return response;
    }
    if (outcome.body.size() > timeouts_.maxResponseBytes) {
        response.transportFailed = true;
        response.code = QStringLiteral("response_too_large");
        response.error = QStringLiteral("在线服务响应超过安全大小限制。");
        return response;
    }

    if (operation == QStringLiteral("cover") && outcome.status >= 200 && outcome.status < 300) {
        response.ok = true;
        response.result = QJsonObject{
            {QStringLiteral("data"), QString::fromLatin1(outcome.body.toBase64())},
            {QStringLiteral("mime"), QStringLiteral("image/png")},
        };
        return response;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(outcome.body, &parseError);
    if (outcome.status >= 200 && outcome.status < 300) {
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            response.transportFailed = true;
            response.code = QStringLiteral("connection_error");
            response.error = QStringLiteral("在线服务返回了无效的 JSON 结果。");
            return response;
        }
        response.ok = true;
        response.result = document.object();
        return response;
    }

    response.ok = false;
    response.code = outcome.status == 409 ? QStringLiteral("conflict") : QStringLiteral("http_%1").arg(outcome.status);
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
        const QJsonObject error = document.object();
        response.error = error.value(QStringLiteral("error")).toString(
            QStringLiteral("在线操作失败，草稿已保留。"));
    } else {
        response.error = QStringLiteral("在线操作失败，草稿已保留。");
    }
    response.uncertainWrite = !get && outcome.status >= 500;
    return response;
}

ProcessOutcome DefaultProcessPort::run(const ProcessInvocation& invocation,
    std::atomic_bool* cancel,
    std::chrono::milliseconds timeout)
{
    ProcessOutcome outcome;
    QProcess process;
    process.setProgram(invocation.executable);
    process.setArguments(invocation.arguments);
    if (!invocation.workingDirectory.isEmpty())
        process.setWorkingDirectory(invocation.workingDirectory);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (auto it = invocation.environment.cbegin(); it != invocation.environment.cend(); ++it)
        environment.insert(it.key(), it.value());
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::SeparateChannels);

    WindowsJob job;
#if defined(_WIN32)
    if (!job.valid()) {
        outcome.startFailed = true;
        outcome.error = QStringLiteral("unable to create process job object");
        return outcome;
    }
#endif

    process.start();
    if (!process.waitForStarted(10'000)) {
        outcome.startFailed = true;
        outcome.error = process.errorString();
        return outcome;
    }
#if defined(_WIN32)
    job.assign(process.processId());
#endif

    QElapsedTimer elapsed;
    elapsed.start();
    qsizetype inputOffset = 0;
    bool writeClosed = false;
    const qint64 maximumOutput = 32LL * 1024 * 1024;
    QByteArray standardOutput;
    QByteArray standardError;
    auto stopChild = [&]() {
        job.terminate();
        process.kill();
        process.waitForFinished(5'000);
    };
    while (process.state() != QProcess::NotRunning) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed) && invocation.cancelOnRequest) {
            outcome.cancelled = true;
            stopChild();
            break;
        }
        if (timeout.count() > 0 && elapsed.elapsed() >= timeout.count()) {
            outcome.timedOut = true;
            stopChild();
            break;
        }
        if (!writeClosed) {
            if (inputOffset < invocation.standardInput.size()) {
                const qsizetype written = process.write(
                    invocation.standardInput.constData() + inputOffset,
                    invocation.standardInput.size() - inputOffset);
                if (written > 0)
                    inputOffset += written;
                else if (process.state() != QProcess::NotRunning) {
                    if (!process.waitForBytesWritten(20) && process.state() == QProcess::NotRunning)
                        break;
                }
            }
            if (inputOffset >= invocation.standardInput.size()) {
                process.closeWriteChannel();
                writeClosed = true;
            }
        }
        if (process.waitForReadyRead(20)) {
            standardOutput += process.readAllStandardOutput();
            standardError += process.readAllStandardError();
            if (standardOutput.size() + standardError.size() > maximumOutput) {
                outcome.outputTooLarge = true;
                stopChild();
                break;
            }
        }
        standardOutput += process.readAllStandardOutput();
        standardError += process.readAllStandardError();
        if (standardOutput.size() + standardError.size() > maximumOutput) {
            outcome.outputTooLarge = true;
            stopChild();
            break;
        }
    }
    standardOutput += process.readAllStandardOutput();
    standardError += process.readAllStandardError();
    if (process.state() != QProcess::NotRunning) {
        stopChild();
    }
    outcome.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    outcome.standardOutput = standardOutput;
    outcome.standardError = standardError;
    if (outcome.timedOut || outcome.cancelled || outcome.outputTooLarge) {
        outcome.exitCode = -1;
    }
    return outcome;
}

HttpOutcome DefaultHttpPort::send(const HttpRequest& request,
    std::atomic_bool* cancel,
    std::chrono::milliseconds timeout)
{
    HttpOutcome outcome;
    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest networkRequest(request.url);
    networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    for (const auto& header : request.headers)
        networkRequest.setRawHeader(header.first, header.second);

    QNetworkReply* reply = request.method == QByteArrayLiteral("GET")
        ? manager.get(networkRequest)
        : manager.post(networkRequest, request.body);
    QEventLoop loop;
    QTimer deadline;
    QTimer cancellation;
    bool timedOut = false;
    bool cancelled = false;
    deadline.setSingleShot(true);
    cancellation.setInterval(25);
    QObject::connect(&deadline, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        loop.quit();
    });
    QObject::connect(&cancellation, &QTimer::timeout, &loop, [&] {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            cancelled = true;
            loop.quit();
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (timeout.count() > 0)
        deadline.start(static_cast<int>(std::min<qint64>(timeout.count(), std::numeric_limits<int>::max())));
    cancellation.start();
    loop.exec();
    cancellation.stop();
    deadline.stop();

    if (cancelled) {
        reply->abort();
        outcome.cancelled = true;
    } else if (timedOut) {
        reply->abort();
        outcome.timedOut = true;
    }
    outcome.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    outcome.body = reply->readAll();
    if (outcome.status == 0 && !outcome.cancelled && !outcome.timedOut) {
        outcome.transportFailed = true;
        outcome.error = reply->errorString();
    } else if (outcome.status >= 200 && outcome.status < 300 && reply->error() != QNetworkReply::NoError
        && !outcome.cancelled && !outcome.timedOut) {
        outcome.transportFailed = true;
        outcome.error = reply->errorString();
    }
    reply->deleteLater();
    return outcome;
}

LocalEnvironment::LocalEnvironment(std::function<bool()> offlineAccess)
    : offlineAccess_(std::move(offlineAccess))
{
}

int LocalEnvironment::currentProcessId() const
{
    return static_cast<int>(QCoreApplication::applicationPid());
}

bool LocalEnvironment::canProvideOfflineProof(const QString& comfyPath) const
{
    if (comfyPath.trimmed().isEmpty())
        return false;
    return offlineAccess_ && offlineAccess_();
}

bool LocalEnvironment::isListening(const QString& host, int port, QString* error) const
{
    QString resolved;
    if (!resolveLocalHost(host, &resolved, error))
        return false;
    if (port < 1 || port > 65535) {
        if (error != nullptr)
            *error = QStringLiteral("端口必须是 1 至 65535 的整数。");
        return false;
    }
    return portIsListening(QHostAddress(resolved), port);
}

std::unique_ptr<EnvironmentLease> LocalEnvironment::acquireEnvironmentLease(
    const QString& comfyPath,
    std::chrono::milliseconds timeout,
    std::atomic_bool* cancel,
    QString* error)
{
#if defined(_WIN32)
    const QString lockPath = QDir(normalizedPath(comfyPath))
        .filePath(QStringLiteral(".chuangjie-lora-environment.lock"));
    auto lease = std::make_unique<LocalLease>();
    lease->handle_ = CreateFileW(
        reinterpret_cast<LPCWSTR>(lockPath.utf16()),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (lease->handle_ == INVALID_HANDLE_VALUE) {
        if (error != nullptr)
            *error = QStringLiteral("无法打开资料库环境锁。");
        return {};
    }
    LARGE_INTEGER size{};
    if (GetFileSizeEx(lease->handle_, &size) && size.QuadPart == 0) {
        const char zero = '\0';
        DWORD written = 0;
        if (!WriteFile(lease->handle_, &zero, 1, &written, nullptr) || written != 1
            || !FlushFileBuffers(lease->handle_)) {
            if (error != nullptr)
                *error = QStringLiteral("无法初始化资料库环境锁。");
            return {};
        }
    }
    QElapsedTimer elapsed;
    elapsed.start();
    while (true) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            if (error != nullptr)
                *error = QStringLiteral("操作已取消。");
            return {};
        }
        OVERLAPPED overlapped{};
        if (LockFileEx(lease->handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                0, 1, 0, &overlapped)) {
            lease->locked = true;
            return lease;
        }
        if (timeout.count() > 0 && elapsed.elapsed() >= timeout.count()) {
            if (error != nullptr)
                *error = QStringLiteral("资料库事务尚未结束，请等待保存或恢复完成后重试。");
            return {};
        }
        QThread::msleep(25);
    }
#else
    Q_UNUSED(comfyPath);
    Q_UNUSED(timeout);
    Q_UNUSED(cancel);
    if (error != nullptr)
        *error = QStringLiteral("当前平台不支持资料库环境锁。");
    return {};
#endif
}

} // namespace cj::business::models
