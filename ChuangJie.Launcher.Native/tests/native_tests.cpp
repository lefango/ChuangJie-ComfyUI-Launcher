#include "chuangjie_launcher_native.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QTemporaryDir>

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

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

int main()
{
    try {
        testAbi();
        QTemporaryDir temporary;
        require(temporary.isValid(), "unable to create temporary test directory");
        testConfigReadAndMissing(temporary);
        testConfigSaveBackupAndFailure(temporary);
        testProcessPreparation();
        testAbiErrors();
        std::cout << "all native tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "native test failure: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
