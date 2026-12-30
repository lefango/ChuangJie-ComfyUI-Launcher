#include "chuangjie_launcher_native.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTemporaryDir>

#include <cstdlib>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

#if defined(_WIN32)
#    include <Windows.h>
#endif

QString processFixturePath;

namespace {

qint64 readProcessId(const QString& path);
void waitForProcessExit(qint64 processId);

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

QJsonObject invoke(const QJsonObject& request)
{
    const QByteArray requestBytes = QJsonDocument(request).toJson(QJsonDocument::Compact);
    std::size_t responseSize = 0;
    void* response = cj_launcher_invoke(requestBytes.constData(), &responseSize);
    require(response != nullptr, "native invocation returned no response");
    const QByteArray responseBytes(static_cast<const char*>(response), static_cast<qsizetype>(responseSize));
    require(static_cast<const char*>(response)[responseSize] == '\0', "response is not NUL terminated");
    cj_launcher_free(response);

    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(responseBytes, &error);
    require(error.error == QJsonParseError::NoError && document.isObject(), "response is not an object");
    return document.object();
}

QString pathFor(const QTemporaryDir& temporary, const QString& leaf)
{
    const QString directory = QDir(temporary.path()).filePath(QStringLiteral("配置测试-中文"));
    require(QDir().mkpath(directory), "unable to create Unicode test directory");
    return QDir(directory).filePath(leaf);
}

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "unable to read test file");
    const QByteArray bytes = file.readAll();
    require(file.error() == QFileDevice::NoError, "unable to read all test bytes");
    return bytes;
}

void testAbi()
{
    require(cj_launcher_abi_version() == 1, "unexpected ABI version");
}

void testConfigReadAndMissing(const QTemporaryDir& temporary)
{
    const QString missingPath = pathFor(temporary, QStringLiteral("missing.json"));
    const QJsonObject missing = invoke({
        {QStringLiteral("op"), QStringLiteral("config.read")},
        {QStringLiteral("path"), missingPath},
    });
    require(missing.value(QStringLiteral("ok")).toBool(), "missing read failed");
    require(!missing.value(QStringLiteral("exists")).toBool(), "missing file reported as existing");
    require(missing.value(QStringLiteral("content")).isNull(), "missing file has content");

    const QString bomPath = pathFor(temporary, QStringLiteral("旧配置.json"));
    QFile file(bomPath);
    require(file.open(QIODevice::WriteOnly), "unable to create BOM config");
    const QByteArray bomContent = QByteArray("\xef\xbb\xbf{\"名称\":\"创界\"}");
    require(file.write(bomContent) == bomContent.size(), "unable to write BOM config");
    file.close();
    require(file.error() == QFileDevice::NoError, "unable to close BOM config");

    const QJsonObject read = invoke({
        {QStringLiteral("op"), QStringLiteral("config.read")},
        {QStringLiteral("path"), bomPath},
    });
    require(read.value(QStringLiteral("ok")).toBool(), "BOM read failed");
    require(read.value(QStringLiteral("exists")).toBool(), "BOM file reported as missing");
    require(read.value(QStringLiteral("content")).toString() == QStringLiteral("{\"名称\":\"创界\"}"), "BOM was not removed");
}

void testConfigSaveBackupAndFailure(const QTemporaryDir& temporary)
{
    const QString path = pathFor(temporary, QStringLiteral("保存配置.json"));
    const QByteArray oldContent = QByteArray("\xef\xbb\xbf{\"old\":true}");
    {
        QFile file(path);
        require(file.open(QIODevice::WriteOnly), "unable to create original config");
        require(file.write(oldContent) == oldContent.size(), "unable to write original config");
    }

    const QString newContent = QStringLiteral("{\"new\":\"值\",\"spacing\": [1, 2]}");
    const QJsonObject saved = invoke({
        {QStringLiteral("op"), QStringLiteral("config.save")},
        {QStringLiteral("path"), path},
        {QStringLiteral("content"), newContent},
    });
    require(saved.value(QStringLiteral("ok")).toBool(), "config save failed");
    require(readBytes(path) == newContent.toUtf8(), "saved content changed");
    require(readBytes(path + QStringLiteral(".bak")) == oldContent, "backup did not preserve original bytes");

    const QByteArray beforeFailure = readBytes(path);
    const QJsonObject failure = invoke({
        {QStringLiteral("op"), QStringLiteral("config.save")},
        {QStringLiteral("path"), QDir(temporary.path()).filePath(QStringLiteral("配置测试-中文"))},
        {QStringLiteral("content"), QStringLiteral("{\"must\":\"fail\"}")},
    });
    require(!failure.value(QStringLiteral("ok")).toBool(), "directory save unexpectedly succeeded");
    require(!failure.value(QStringLiteral("code")).toString().isEmpty(), "failure has no code");
    require(readBytes(path) == beforeFailure, "failed save changed the original file");
}

void testProcessPreparation()
{
    const QJsonObject prepared = invoke({
        {QStringLiteral("op"), QStringLiteral("process.prepare")},
        {QStringLiteral("arguments"), QJsonArray{
            QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"), QStringLiteral("包"),
        }},
        {QStringLiteral("environment"), QJsonObject{
            {QStringLiteral("pythonioencoding"), QJsonValue::Null},
            {QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("0")},
            {QStringLiteral("CustomEnv"), QStringLiteral("值")},
        }},
    });
    require(prepared.value(QStringLiteral("ok")).toBool(), "process preparation failed");
    require(prepared.value(QStringLiteral("pipInstall")).toBool(), "pip install was not detected");
    const QJsonArray arguments = prepared.value(QStringLiteral("arguments")).toArray();
    require(arguments.size() == 6, "pip progress arguments have unexpected size");
    require(arguments.at(3).toString() == QStringLiteral("--progress-bar"), "progress flag was not injected");
    require(arguments.at(4).toString() == QStringLiteral("raw"), "progress mode was not injected");
    const QJsonObject environment = prepared.value(QStringLiteral("environment")).toObject();
    require(!environment.contains(QStringLiteral("PYTHONIOENCODING")), "case-insensitive environment removal failed");
    require(environment.value(QStringLiteral("PYTHONUNBUFFERED")).toString() == QStringLiteral("0"), "environment override failed");
    require(environment.value(QStringLiteral("PYTHONDONTWRITEBYTECODE")).toString() == QStringLiteral("1"), "default environment missing");
    require(environment.value(QStringLiteral("CustomEnv")).toString() == QStringLiteral("值"), "custom environment missing");

    const QJsonObject explicitProgress = invoke({
        {QStringLiteral("op"), QStringLiteral("process.prepare")},
        {QStringLiteral("arguments"), QJsonArray{
            QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"), QStringLiteral("--progress-bar"), QStringLiteral("ascii"),
        }},
    });
    require(explicitProgress.value(QStringLiteral("arguments")).toArray().size() == 5, "existing progress flag was duplicated");

    const QJsonObject invalidEnvironment = invoke({
        {QStringLiteral("op"), QStringLiteral("process.prepare")},
        {QStringLiteral("arguments"), QJsonArray{}},
        {QStringLiteral("environment"), QJsonObject{{QStringLiteral("BAD"), 1}}},
    });
    require(!invalidEnvironment.value(QStringLiteral("ok")).toBool(), "invalid environment was accepted");
}

void testProcessRunShortCommands(const QTemporaryDir& temporary)
{
    require(!processFixturePath.isEmpty(), "process fixture path was not supplied");
    require(QFile::exists(processFixturePath), "process fixture executable does not exist");
    const QString workingDirectory = pathFor(temporary, QStringLiteral("工作目录"));
    require(QDir().mkpath(workingDirectory), "unable to create process working directory");

    const bool hadRemovedVariable = qEnvironmentVariableIsSet("CJ_FIXTURE_REMOVED");
    const QByteArray previousRemovedValue = qgetenv("CJ_FIXTURE_REMOVED");
    qputenv("CJ_FIXTURE_REMOVED", "inherited");
    const QJsonObject inspected = invoke({
        {QStringLiteral("op"), QStringLiteral("process.run")},
        {QStringLiteral("operationId"), QStringLiteral("native-short-inspect")},
        {QStringLiteral("executable"), processFixturePath},
        {QStringLiteral("arguments"), QJsonArray{
            QStringLiteral("inspect"), QString(), QStringLiteral("中文 参数"), QStringLiteral("有 空格"),
            QStringLiteral("引号 \"内容\""), QStringLiteral("尾反斜杠\\"),
        }},
        {QStringLiteral("workingDirectory"), workingDirectory},
        {QStringLiteral("environment"), QJsonObject{
            {QStringLiteral("CJ_FIXTURE_VALUE"), QStringLiteral("环境 值")},
            {QStringLiteral("CJ_FIXTURE_REMOVED"), QJsonValue::Null},
        }},
    });
    if (hadRemovedVariable) {
        qputenv("CJ_FIXTURE_REMOVED", previousRemovedValue);
    } else {
        qunsetenv("CJ_FIXTURE_REMOVED");
    }

    require(inspected.value(QStringLiteral("ok")).toBool(), "short process invocation failed");
    require(inspected.value(QStringLiteral("exitCode")).toInt(-1) == 0, "short process exit code changed");
    require(!inspected.value(QStringLiteral("timedOut")).toBool(), "short process unexpectedly timed out");
    require(!inspected.value(QStringLiteral("cancelled")).toBool(), "short process unexpectedly cancelled");
    const QJsonDocument childOutput = QJsonDocument::fromJson(
        inspected.value(QStringLiteral("standardOutput")).toString().toUtf8());
    require(childOutput.isObject(), "fixture did not return its argument report");
    const QJsonObject report = childOutput.object();
    require(QDir::cleanPath(QDir::fromNativeSeparators(report.value(QStringLiteral("WorkingDirectory")).toString()))
            == QDir::cleanPath(QDir::fromNativeSeparators(workingDirectory)),
        "working directory did not reach the child");
    require(report.value(QStringLiteral("FixtureValue")).toString() == QStringLiteral("环境 值"),
        "environment value did not reach the child");
    require(report.value(QStringLiteral("FixtureRemoved")).isNull(),
        "removed environment value reached the child");
    const QJsonArray receivedArguments = report.value(QStringLiteral("Arguments")).toArray();
    const QJsonArray expectedArguments{
        QString(), QStringLiteral("中文 参数"), QStringLiteral("有 空格"),
        QStringLiteral("引号 \"内容\""), QStringLiteral("尾反斜杠\\"),
    };
    require(receivedArguments == expectedArguments, "argv items were combined or changed");

    const QJsonObject emitted = invoke({
        {QStringLiteral("op"), QStringLiteral("process.run")},
        {QStringLiteral("operationId"), QStringLiteral("native-short-emit")},
        {QStringLiteral("executable"), processFixturePath},
        {QStringLiteral("arguments"), QJsonArray{
            QStringLiteral("emit"), QStringLiteral("标准输出值"), QStringLiteral("标准错误值"), QStringLiteral("23"),
        }},
    });
    require(emitted.value(QStringLiteral("ok")).toBool(), "emit process invocation failed");
    require(emitted.value(QStringLiteral("exitCode")).toInt(-1) == 23, "nonzero exit code was not preserved");
    if (!emitted.value(QStringLiteral("standardOutput")).toString().contains(QStringLiteral("标准输出值"))) {
        std::cerr << "emit response: " << QJsonDocument(emitted).toJson(QJsonDocument::Compact).constData() << '\n';
    }
    require(emitted.value(QStringLiteral("standardOutput")).toString().contains(QStringLiteral("标准输出值")),
        "stdout did not reach the result");
    require(emitted.value(QStringLiteral("standardError")).toString().contains(QStringLiteral("标准错误值")),
        "stderr did not reach the result");

    const QJsonObject missingExecutable = invoke({
        {QStringLiteral("op"), QStringLiteral("process.run")},
        {QStringLiteral("operationId"), QStringLiteral("native-missing-executable")},
        {QStringLiteral("executable"), QDir(temporary.path()).filePath(QStringLiteral("不存在的程序.exe"))},
        {QStringLiteral("arguments"), QJsonArray{}},
    });
    require(!missingExecutable.value(QStringLiteral("ok")).toBool(), "missing executable unexpectedly started");
    require(missingExecutable.value(QStringLiteral("code")).toString() == QStringLiteral("process_start_failed"),
        "missing executable returned an unexpected error");

    const QString timeoutPidPath = pathFor(temporary, QStringLiteral("process-timeout.pid"));
    const QJsonObject timedOut = invoke({
        {QStringLiteral("op"), QStringLiteral("process.run")},
        {QStringLiteral("operationId"), QStringLiteral("native-short-timeout")},
        {QStringLiteral("executable"), processFixturePath},
        {QStringLiteral("arguments"), QJsonArray{QStringLiteral("hold"), timeoutPidPath}},
        {QStringLiteral("timeoutMs"), 2000},
    });
    require(timedOut.value(QStringLiteral("ok")).toBool(), "timed process invocation failed");
    require(timedOut.value(QStringLiteral("timedOut")).toBool(), "process timeout was not reported");
    require(QFile::exists(timeoutPidPath), "timed fixture did not report its PID");
    waitForProcessExit(readProcessId(timeoutPidPath));
}

quint16 unusedLoopbackPort()
{
    return static_cast<quint16>(QRandomGenerator::global()->bounded(20000U, 65000U));
}

QJsonObject launchRequest(const QString& executable, quint16 port, const QJsonArray& arguments,
    const QJsonObject& environment, qint64 readyTimeoutMs)
{
    return QJsonObject{
        {QStringLiteral("op"), QStringLiteral("launch.start")},
        {QStringLiteral("executable"), executable},
        {QStringLiteral("arguments"), arguments},
        {QStringLiteral("workingDirectory"), QFileInfo(executable).absolutePath()},
        {QStringLiteral("environment"), environment},
        {QStringLiteral("host"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("port"), static_cast<int>(port)},
        {QStringLiteral("readyTimeoutMs"), readyTimeoutMs},
    };
}

QJsonObject waitForLaunchState(const QString& sessionId, const QString& expectedState, int timeoutMs)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    QJsonObject status;
    while (std::chrono::steady_clock::now() < deadline) {
        status = invoke({
            {QStringLiteral("op"), QStringLiteral("launch.status")},
            {QStringLiteral("sessionId"), sessionId},
        });
        if (status.value(QStringLiteral("state")).toString() == expectedState) {
            return status;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return status;
}

bool isProcessRunning(qint64 processId)
{
#if defined(_WIN32)
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(processId));
    if (process == nullptr) {
        return false;
    }
    DWORD exitCode = 0;
    const bool running = GetExitCodeProcess(process, &exitCode) && exitCode == STILL_ACTIVE;
    CloseHandle(process);
    return running;
#else
    Q_UNUSED(processId);
    return false;
#endif
}

void waitForProcessExit(qint64 processId)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline && isProcessRunning(processId)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    require(!isProcessRunning(processId), "owned launch process tree did not exit");
}

qint64 readProcessId(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "unable to read fixture PID file");
    bool valid = false;
    const qint64 processId = QString::fromUtf8(file.readAll()).trimmed().toLongLong(&valid);
    require(valid && processId > 0, "fixture PID file is invalid");
    return processId;
}

void testLaunchService(const QTemporaryDir& temporary)
{
    require(!processFixturePath.isEmpty(), "process fixture path was not supplied");
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("launch-fixture"));
    require(QDir().mkpath(root), "unable to create launch fixture directory");

    const QString parentPidPath = QDir(root).filePath(QStringLiteral("launch-parent.pid"));
    const QString childPidPath = QDir(root).filePath(QStringLiteral("launch-child.pid"));
    const QString unrelatedPidPath = QDir(root).filePath(QStringLiteral("unrelated.pid"));
    QTcpServer occupiedListener;
    require(occupiedListener.listen(QHostAddress::LocalHost, 0), "unable to reserve occupied-port fixture listener");
    const quint16 occupiedPort = occupiedListener.serverPort();
    const QJsonObject occupied = invoke(launchRequest(
        processFixturePath,
        occupiedPort,
        QJsonArray{QStringLiteral("-u"), QStringLiteral("--port"), QString::number(occupiedPort)},
        QJsonObject{},
        5000));
    require(!occupied.value(QStringLiteral("ok")).toBool(), "Native launch adopted an occupied port");
    require(occupied.value(QStringLiteral("code")).toString() == QStringLiteral("address_in_use"),
        "occupied port returned an unexpected error");

    QProcess unrelatedProcess;
    unrelatedProcess.setProgram(processFixturePath);
    unrelatedProcess.setArguments({QStringLiteral("hold"), unrelatedPidPath});
    unrelatedProcess.start();
    require(unrelatedProcess.waitForStarted(5000), "unrelated fixture process did not start");
    const auto unrelatedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!QFile::exists(unrelatedPidPath) && std::chrono::steady_clock::now() < unrelatedDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    require(QFile::exists(unrelatedPidPath), "unrelated fixture did not report its PID");
    const qint64 unrelatedPid = readProcessId(unrelatedPidPath);
    const quint16 port = unusedLoopbackPort();
    const QJsonObject started = invoke(launchRequest(
        processFixturePath,
        port,
        QJsonArray{QStringLiteral("-u"), QStringLiteral("--port"), QString::number(port)},
        QJsonObject{
            {QStringLiteral("CJ_FIXTURE_READY_DELAY_MS"), QStringLiteral("100")},
            {QStringLiteral("CJ_FIXTURE_PARENT_PID_FILE"), parentPidPath},
            {QStringLiteral("CJ_FIXTURE_CHILD_PID_FILE"), childPidPath},
        },
        5000));
    require(started.value(QStringLiteral("ok")).toBool(), "long launch did not start");
    const QString sessionId = started.value(QStringLiteral("sessionId")).toString();
    require(!sessionId.isEmpty(), "launch did not return a session ID");
    require(started.value(QStringLiteral("pid")).isDouble(), "launch did not report its process ID");
    const QJsonObject running = waitForLaunchState(sessionId, QStringLiteral("running"), 7000);
    require(running.value(QStringLiteral("state")).toString() == QStringLiteral("running"),
        "launch did not reach HTTP ready state");
    require(running.value(QStringLiteral("address")).toString().contains(QString::number(port)),
        "launch status did not report its HTTP address");
    require(QFile::exists(parentPidPath) && QFile::exists(childPidPath),
        "fixture did not create parent and child PID files");
    const qint64 childPid = readProcessId(childPidPath);
    const QJsonObject runningRelease = invoke({
        {QStringLiteral("op"), QStringLiteral("launch.release")},
        {QStringLiteral("sessionId"), sessionId},
    });
    require(!runningRelease.value(QStringLiteral("ok")).toBool()
            && runningRelease.value(QStringLiteral("code")).toString() == QStringLiteral("session_running"),
        "running launch session was released");

    const QJsonObject logs = invoke({
        {QStringLiteral("op"), QStringLiteral("launch.logs")},
        {QStringLiteral("sessionId"), sessionId},
        {QStringLiteral("cursor"), 0},
        {QStringLiteral("limit"), 100},
    });
    require(logs.value(QStringLiteral("ok")).toBool(), "launch logs request failed");
    bool sawStartupLog = false;
    for (const QJsonValue& value : logs.value(QStringLiteral("entries")).toArray()) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("stream")).toString() == QStringLiteral("stdout")
            && entry.value(QStringLiteral("text")).toString().contains(QStringLiteral("fixture server starting"))) {
            sawStartupLog = true;
        }
    }
    require(sawStartupLog, "launch logs did not include fixture startup output");

    const QJsonObject stopped = invoke({
        {QStringLiteral("op"), QStringLiteral("launch.stop")},
        {QStringLiteral("sessionId"), sessionId},
    });
    require(stopped.value(QStringLiteral("ok")).toBool(), "launch stop failed");
    require(stopped.value(QStringLiteral("state")).toString() == QStringLiteral("stopped"),
        "launch did not reach stopped state");
    waitForProcessExit(childPid);
    require(isProcessRunning(unrelatedPid), "launch stop terminated an unrelated process");
    unrelatedProcess.kill();
    unrelatedProcess.waitForFinished(5000);
    const QJsonObject released = invoke({
        {QStringLiteral("op"), QStringLiteral("launch.release")},
        {QStringLiteral("sessionId"), sessionId},
    });
    require(released.value(QStringLiteral("ok")).toBool(), "stopped launch session was not released");

    const QString timeoutChildPath = QDir(root).filePath(QStringLiteral("timeout-child.pid"));
    const quint16 timeoutPort = unusedLoopbackPort();
    const QJsonObject timeoutStart = invoke(launchRequest(
        processFixturePath,
        timeoutPort,
        QJsonArray{QStringLiteral("-u"), QStringLiteral("--port"), QString::number(timeoutPort)},
        QJsonObject{
            {QStringLiteral("CJ_FIXTURE_READY_DELAY_MS"), QStringLiteral("5000")},
            {QStringLiteral("CJ_FIXTURE_CHILD_PID_FILE"), timeoutChildPath},
        },
        700));
    require(timeoutStart.value(QStringLiteral("ok")).toBool(), "timeout fixture did not start");
    const QString timeoutSession = timeoutStart.value(QStringLiteral("sessionId")).toString();
    const QJsonObject failed = waitForLaunchState(timeoutSession, QStringLiteral("failed"), 6000);
    require(failed.value(QStringLiteral("errorCode")).toString() == QStringLiteral("readiness_timeout"),
        "launch readiness timeout returned an unexpected error");
    if (QFile::exists(timeoutChildPath)) {
        waitForProcessExit(readProcessId(timeoutChildPath));
    }
    require(invoke({
        {QStringLiteral("op"), QStringLiteral("launch.release")},
        {QStringLiteral("sessionId"), timeoutSession},
    }).value(QStringLiteral("ok")).toBool(), "timed-out launch session was not released");

    const quint16 crashPort = unusedLoopbackPort();
    const QJsonObject crashStart = invoke(launchRequest(
        processFixturePath, crashPort,
        QJsonArray{QStringLiteral("crash"), QStringLiteral("fixture launch failure"), QStringLiteral("19")},
        QJsonObject{}, 5000));
    require(crashStart.value(QStringLiteral("ok")).toBool(), "crash fixture did not start");
    const QString crashSession = crashStart.value(QStringLiteral("sessionId")).toString();
    const QJsonObject crashed = waitForLaunchState(crashSession, QStringLiteral("failed"), 6000);
    require(crashed.value(QStringLiteral("errorCode")).toString() == QStringLiteral("process_exited"),
        "unexpected launch exception state");
    const QJsonObject crashLogs = invoke({
        {QStringLiteral("op"), QStringLiteral("launch.logs")},
        {QStringLiteral("sessionId"), crashSession},
    });
    bool sawCrashLog = false;
    for (const QJsonValue& value : crashLogs.value(QStringLiteral("entries")).toArray()) {
        if (value.toObject().value(QStringLiteral("text")).toString().contains(QStringLiteral("fixture launch failure"))) {
            sawCrashLog = true;
        }
    }
    require(sawCrashLog, "launch failure output was not available through logs");
    require(invoke({
        {QStringLiteral("op"), QStringLiteral("launch.release")},
        {QStringLiteral("sessionId"), crashSession},
    }).value(QStringLiteral("ok")).toBool(), "failed launch session was not released");
}

void testAbiErrors()
{
    std::size_t responseSize = 0;
    void* response = cj_launcher_invoke(nullptr, &responseSize);
    require(response != nullptr && responseSize > 0, "null request has no error response");
    cj_launcher_free(response);

    const QJsonObject invalid = invoke({{QStringLiteral("op"), QStringLiteral("unknown")}});
    require(!invalid.value(QStringLiteral("ok")).toBool(), "unknown operation was accepted");
    require(!invalid.value(QStringLiteral("code")).toString().isEmpty(), "unknown operation has no code");
}

} // namespace

int main(int argc, char* argv[])
{
    try {
        if (argc > 1) {
            processFixturePath = QString::fromLocal8Bit(argv[1]);
        }
        testAbi();
        QTemporaryDir temporary;
        require(temporary.isValid(), "unable to create temporary test directory");
        testConfigReadAndMissing(temporary);
        testConfigSaveBackupAndFailure(temporary);
        testProcessPreparation();
        testProcessRunShortCommands(temporary);
        testLaunchService(temporary);
        testAbiErrors();
        std::cout << "all native tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "native test failure: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
