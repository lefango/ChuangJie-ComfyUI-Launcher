#include "config_schema.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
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

QByteArray readBytes(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "unable to read fixture file");
    const QByteArray bytes = file.readAll();
    require(file.error() == QFileDevice::NoError, "unable to read all fixture bytes");
    return bytes;
}

void writeBytes(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "unable to write fixture file");
    require(file.write(bytes) == bytes.size(), "unable to write all fixture bytes");
    file.close();
    require(file.error() == QFileDevice::NoError, "unable to close fixture file");
}

QString pathIn(const QTemporaryDir& temporary, const QString& group, const QString& leaf)
{
    const QString directory = QDir(temporary.path()).filePath(group + QStringLiteral("-配置 fixture 中文"));
    require(QDir().mkpath(directory), "unable to create Unicode fixture directory");
    return QDir(directory).filePath(leaf);
}

QJsonObject validSettings()
{
    return {
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("Profiles"), QJsonArray{}},
        {QStringLiteral("Network"), QJsonObject{}},
    };
}

void requireOk(const QJsonObject& result, const char* message)
{
    require(result.value(QStringLiteral("ok")).toBool(), message);
}

void requireError(const QJsonObject& result, const QString& code, const char* message)
{
    require(!result.value(QStringLiteral("ok")).toBool(), message);
    require(result.value(QStringLiteral("code")).toString() == code, "unexpected schema error code");
    require(!result.value(QStringLiteral("message")).toString().isEmpty(), "schema error has no message");
}

void testMissingAndDefaults(const QTemporaryDir& temporary)
{
    const QString missingPath = pathIn(temporary, QStringLiteral("missing"), QStringLiteral("settings.json"));
    const QJsonObject missing = cj::config::load(missingPath);
    requireOk(missing, "missing configuration load failed");
    require(!missing.value(QStringLiteral("exists")).toBool(), "missing configuration reported as present");
    require(missing.value(QStringLiteral("settings")).isObject(), "missing configuration has no default settings object");

    const QJsonObject settings = missing.value(QStringLiteral("settings")).toObject();
    require(settings.value(QStringLiteral("SchemaVersion")).toInt() == 1, "default schema version is incorrect");
    require(settings.value(QStringLiteral("Profiles")).isArray() && settings.value(QStringLiteral("Profiles")).toArray().isEmpty(),
            "default profiles are not an empty array");
    require(settings.value(QStringLiteral("Network")).isObject(), "default network settings are missing");
    require(settings.value(QStringLiteral("Ai")).isObject(), "default AI settings are missing");
    require(settings.value(QStringLiteral("Ai")).toObject().value(QStringLiteral("Configs")).isArray(),
            "default AI configs are not an array");
}

void testBomCaseAndNestedLegacyFields(const QTemporaryDir& temporary)
{
    const QString path = pathIn(temporary, QStringLiteral("case-bom"), QStringLiteral("旧配置-大小写.json"));
    const QByteArray original = QByteArray("\xef\xbb\xbf") +
        QByteArrayLiteral(R"json({"sChEmAvErSiOn":1,"pRoFiLeS":[{"iD":"profile-1","nAmE":"兼容配置","lAuNcH":{"pOrT":8189}}],"aCtIvEpRoFiLeId":"profile-1","nEtWoRk":{},"aI":{"cOnFiGs":null,"dEfAuLtId":"provider-1"},"lOcAlAi":{"Model":"旧模型","Nested":{"enabled":true}},"UnknownField":"discard"})json");
    writeBytes(path, original);

    const QJsonObject loaded = cj::config::load(path);
    requireOk(loaded, "BOM configuration load failed");
    require(loaded.value(QStringLiteral("exists")).toBool(), "existing configuration reported as missing");
    const QJsonObject settings = loaded.value(QStringLiteral("settings")).toObject();
    const QJsonArray profiles = settings.value(QStringLiteral("Profiles")).toArray();
    require(profiles.size() == 1, "profile was not read case-insensitively");
    const QJsonObject profile = profiles.first().toObject();
    require(profile.value(QStringLiteral("Name")).toString() == QStringLiteral("兼容配置"), "profile name did not retain its value");
    require(settings.value(QStringLiteral("ActiveProfileId")).toString() == QStringLiteral("profile-1"),
            "non-null active profile id was rejected or lost");
    require(profile.value(QStringLiteral("Launch")).isObject(), "nested launch defaults are missing");
    require(profile.value(QStringLiteral("Launch")).toObject().value(QStringLiteral("Port")).toInt() == 8189,
            "nested legacy launch field was not retained");
    require(profile.value(QStringLiteral("Launch")).toObject().value(QStringLiteral("Host")).toString() == QStringLiteral("127.0.0.1"),
            "missing nested launch field did not receive its default");
    const QJsonObject localAi = settings.value(QStringLiteral("LocalAi")).toObject();
    require(localAi.value(QStringLiteral("Model")).toString() == QStringLiteral("旧模型"), "legacy LocalAi field was lost");
    require(localAi.value(QStringLiteral("Nested")).toObject().value(QStringLiteral("enabled")).toBool(),
            "nested legacy LocalAi field was lost");
    require(settings.value(QStringLiteral("Ai")).toObject().value(QStringLiteral("Configs")).isArray() &&
                settings.value(QStringLiteral("Ai")).toObject().value(QStringLiteral("Configs")).toArray().isEmpty(),
            "null AI configs did not receive the empty-array default");
    require(settings.value(QStringLiteral("Ai")).toObject().value(QStringLiteral("DefaultId")).toString() ==
                QStringLiteral("provider-1"),
            "non-null AI default id was rejected or lost");
    require(!settings.contains(QStringLiteral("UnknownField")), "unknown top-level field was retained");
}

void testInvalidSchemaPreservesOriginalBytes(const QTemporaryDir& temporary)
{
    const QString path = pathIn(temporary, QStringLiteral("invalid-schema"), QStringLiteral("settings.json"));
    const QByteArray original = QByteArray("\xef\xbb\xbf") +
        QByteArrayLiteral(R"json({"SchemaVersion":1,"Profiles":null,"Network":{"PipIndexUrl":17}})json");
    writeBytes(path, original);

    const QJsonObject loaded = cj::config::load(path);
    requireError(loaded, QStringLiteral("invalid_config"), "null profiles were accepted");
    require(readBytes(path) == original, "invalid configuration bytes were changed by load");

    const QString wrongTypePath = pathIn(temporary, QStringLiteral("wrong-type"), QStringLiteral("settings.json"));
    writeBytes(wrongTypePath, QByteArrayLiteral(R"json({"SchemaVersion":"1","Profiles":[],"Network":{}})json"));
    requireError(cj::config::load(wrongTypePath), QStringLiteral("invalid_config"), "wrong schema field type was accepted");

    const QString duplicateCasePath = pathIn(temporary, QStringLiteral("duplicate-case"), QStringLiteral("settings.json"));
    const QByteArray duplicateCaseBytes =
        QByteArrayLiteral(R"json({"SchemaVersion":1,"SCHEMAVERSION":1,"Profiles":[],"Network":{}})json");
    writeBytes(duplicateCasePath, duplicateCaseBytes);
    requireError(cj::config::load(duplicateCasePath), QStringLiteral("invalid_config"),
                 "case-insensitive duplicate schema fields were accepted");
    require(readBytes(duplicateCasePath) == duplicateCaseBytes,
            "duplicate-field configuration bytes were changed by load");

    const QString malformedPath = pathIn(temporary, QStringLiteral("malformed"), QStringLiteral("settings.json"));
    const QByteArray malformed = QByteArray("\xef\xbb\xbf{broken json");
    writeBytes(malformedPath, malformed);
    requireError(cj::config::load(malformedPath), QStringLiteral("invalid_config"), "malformed JSON was accepted");
    require(readBytes(malformedPath) == malformed, "malformed configuration bytes were changed by load");

    const QString unsupportedVersionPath = pathIn(temporary, QStringLiteral("unsupported-version"), QStringLiteral("settings.json"));
    writeBytes(unsupportedVersionPath, QByteArrayLiteral(R"json({"SchemaVersion":2,"Profiles":[],"Network":{}})json"));
    requireError(cj::config::load(unsupportedVersionPath), QStringLiteral("invalid_config"), "unsupported schema version was accepted");

    const QString nullNetworkPath = pathIn(temporary, QStringLiteral("null-network"), QStringLiteral("settings.json"));
    writeBytes(nullNetworkPath, QByteArrayLiteral(R"json({"SchemaVersion":1,"Profiles":[],"Network":null})json"));
    requireError(cj::config::load(nullNetworkPath), QStringLiteral("invalid_config"), "null network settings were accepted");

    const QString nullBooleanPath = pathIn(temporary, QStringLiteral("null-bool"), QStringLiteral("settings.json"));
    writeBytes(nullBooleanPath, QByteArrayLiteral(R"json({"SchemaVersion":1,"Profiles":[],"Network":{},"AutoUpdatePlugins":null})json"));
    requireError(cj::config::load(nullBooleanPath), QStringLiteral("invalid_config"), "null boolean setting was accepted");

    const QString nullIntegerPath = pathIn(temporary, QStringLiteral("null-integer"), QStringLiteral("settings.json"));
    writeBytes(nullIntegerPath, QByteArrayLiteral(R"json({"SchemaVersion":1,"Profiles":[{"Launch":{"Port":null}}],"Network":{}})json"));
    requireError(cj::config::load(nullIntegerPath), QStringLiteral("invalid_config"), "null nested integer setting was accepted");
}

void testSaveWithoutExistingFile(const QTemporaryDir& temporary)
{
    const QString path = pathIn(temporary, QStringLiteral("initial-save"), QStringLiteral("new-settings.json"));
    QJsonObject settings = validSettings();
    settings.insert(QStringLiteral("BrowserPath"), QStringLiteral("工具/浏览器.exe"));

    const QJsonObject saved = cj::config::save(path, settings);
    requireOk(saved, "initial schema save failed");
    require(QFile::exists(path), "initial save did not create target");
    require(!QFile::exists(path + QStringLiteral(".bak")), "initial save unexpectedly created a backup");
    require(QDir(QFileInfo(path).absolutePath()).entryList({QStringLiteral("new-settings.json.*")}, QDir::Files).isEmpty(),
            "initial save left a temporary file");

    const QJsonObject loaded = cj::config::load(path);
    requireOk(loaded, "saved configuration did not load");
    require(loaded.value(QStringLiteral("settings")).toObject().value(QStringLiteral("BrowserPath")).toString() ==
                QStringLiteral("工具/浏览器.exe"),
            "saved Unicode setting changed");
}

void testSaveBackupAndBackupFailure(const QTemporaryDir& temporary)
{
    const QString path = pathIn(temporary, QStringLiteral("replacement-save"), QStringLiteral("existing-settings.json"));
    const QByteArray oldBytes = QByteArray("\xef\xbb\xbf") + QByteArrayLiteral(R"json({"old":"原始字节"})json");
    writeBytes(path, oldBytes);
    writeBytes(path + QStringLiteral(".bak"), QByteArrayLiteral(R"json({"stale":"backup"})json"));

    QJsonObject next = validSettings();
    next.insert(QStringLiteral("LaunchDestination"), QStringLiteral("browser"));
    requireOk(cj::config::save(path, next), "replacement schema save failed");
    require(readBytes(path + QStringLiteral(".bak")) == oldBytes, "backup did not preserve exact original bytes");
    require(!readBytes(path).startsWith(QByteArray("\xef\xbb\xbf")), "new saved content unexpectedly contains a BOM");
    requireOk(cj::config::load(path), "replacement target is not valid after save");

    const QString blockedPath = pathIn(temporary, QStringLiteral("backup-blocked"), QStringLiteral("backup-blocked.json"));
    const QByteArray blockedOriginal = QByteArray("\xef\xbb\xbf") + QByteArrayLiteral(R"json({"protected":true})json");
    writeBytes(blockedPath, blockedOriginal);
    require(QDir().mkdir(blockedPath + QStringLiteral(".bak")), "unable to create backup blocker directory");
    const QJsonObject failed = cj::config::save(blockedPath, next);
    requireError(failed, QStringLiteral("backup_failed"), "save unexpectedly succeeded when backup path was a directory");
    require(readBytes(blockedPath) == blockedOriginal, "failed backup changed target bytes");

    const QFileInfoList entries = QDir(QFileInfo(blockedPath).absolutePath())
                                      .entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    require(entries.size() == 2, "backup failure left an unexpected temporary entry");
    for (const QFileInfo& entry : entries) {
        require(entry.fileName() == QStringLiteral("backup-blocked.json") ||
                    entry.fileName() == QStringLiteral("backup-blocked.json.bak"),
                "backup failure left an unexpected temporary entry");
    }
}

} // namespace

int main()
{
    try {
        QTemporaryDir temporary;
        require(temporary.isValid(), "unable to create unique temporary directory");
        testMissingAndDefaults(temporary);
        testBomCaseAndNestedLegacyFields(temporary);
        testInvalidSchemaPreservesOriginalBytes(temporary);
        testSaveWithoutExistingFile(temporary);
        testSaveBackupAndBackupFailure(temporary);
        std::cout << "all config schema tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "config schema test failure: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
