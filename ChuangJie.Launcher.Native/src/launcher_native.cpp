#include "chuangjie_launcher_native.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>
#include <QStringList>

#include <cstdlib>
#include <cstring>

namespace {

constexpr std::uint32_t kAbiVersion = 1;

QJsonObject errorResponse(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    };
}

QJsonObject successResponse()
{
    return QJsonObject{{QStringLiteral("ok"), true}};
}

bool isAbsolutePath(const QString& path)
{
    return !path.isEmpty() && QFileInfo(path).isAbsolute();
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

QJsonObject readConfig(const QJsonObject& request)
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

QJsonObject saveConfig(const QJsonObject& request)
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
    const QString parentPath = targetInfo.absolutePath();
    if (!QDir().mkpath(parentPath)) {
        return errorResponse(QStringLiteral("io_error"), QStringLiteral("unable to create configuration directory"));
    }

    const QByteArray content = contentValue.toString().toUtf8();
    QSaveFile replacement(path);
    QString writeError;
    if (!writeSaveFile(replacement, content, &writeError)) {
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

struct EnvironmentEntry {
    QString name;
    QString value;
};

int findEnvironmentEntry(const QList<EnvironmentEntry>& entries, const QString& name)
{
    for (int i = 0; i < entries.size(); ++i) {
        if (entries.at(i).name.compare(name, Qt::CaseInsensitive) == 0) {
            return i;
        }
    }
    return -1;
}

QJsonObject prepareProcess(const QJsonObject& request)
{
    const QJsonValue argumentsValue = request.value(QStringLiteral("arguments"));
    if (!argumentsValue.isArray()) {
        return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("arguments must be an array"));
    }

    QStringList arguments;
    const QJsonArray argumentsArray = argumentsValue.toArray();
    arguments.reserve(argumentsArray.size());
    for (const QJsonValue& value : argumentsArray) {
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
            const QString name = it.key();
            if (name.isEmpty()) {
                return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment names must not be empty"));
            }
            const QJsonValue value = it.value();
            const int existing = findEnvironmentEntry(environment, name);
            if (value.isNull()) {
                if (existing >= 0) {
                    environment.removeAt(existing);
                }
                continue;
            }
            if (!value.isString()) {
                return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment values must be strings or null"));
            }
            if (existing >= 0) {
                environment[existing].value = value.toString();
            } else {
                environment.append({name, value.toString()});
            }
        }
    }

    QJsonArray outputArguments;
    for (const QString& argument : arguments) {
        outputArguments.append(argument);
    }
    QJsonObject outputEnvironment;
    for (const EnvironmentEntry& entry : environment) {
        outputEnvironment.insert(entry.name, entry.value);
    }

    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("arguments"), outputArguments},
        {QStringLiteral("environment"), outputEnvironment},
        {QStringLiteral("pipInstall"), pipInstall},
    };
}

QJsonObject invokeRequest(const char* request)
{
    if (request == nullptr) {
        return errorResponse(QStringLiteral("invalid_request"), QStringLiteral("request must be a UTF-8 JSON object"));
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray(request), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return errorResponse(QStringLiteral("invalid_request"), QStringLiteral("request must be a UTF-8 JSON object"));
    }

    const QJsonObject requestObject = document.object();
    const QJsonValue operationValue = requestObject.value(QStringLiteral("op"));
    if (!operationValue.isString()) {
        return errorResponse(QStringLiteral("invalid_operation"), QStringLiteral("op must be a string"));
    }

    const QString operation = operationValue.toString();
    if (operation == QStringLiteral("config.read")) {
        return readConfig(requestObject);
    }
    if (operation == QStringLiteral("config.save")) {
        return saveConfig(requestObject);
    }
    if (operation == QStringLiteral("process.prepare")) {
        return prepareProcess(requestObject);
    }
    return errorResponse(QStringLiteral("invalid_operation"), QStringLiteral("unsupported operation"));
}

void* allocateResponse(const QJsonObject& response, std::size_t* responseSize)
{
    const QByteArray bytes = QJsonDocument(response).toJson(QJsonDocument::Compact);
    void* memory = std::malloc(static_cast<std::size_t>(bytes.size()) + 1U);
    if (memory == nullptr) {
        if (responseSize != nullptr) {
            *responseSize = 0;
        }
        return nullptr;
    }
    std::memcpy(memory, bytes.constData(), static_cast<std::size_t>(bytes.size()));
    static_cast<char*>(memory)[bytes.size()] = '\0';
    if (responseSize != nullptr) {
        *responseSize = static_cast<std::size_t>(bytes.size());
    }
    return memory;
}

} // namespace

extern "C" {

std::uint32_t CJ_LAUNCHER_NATIVE_CALL cj_launcher_abi_version()
{
    return kAbiVersion;
}

void* CJ_LAUNCHER_NATIVE_CALL cj_launcher_invoke(const char* request, std::size_t* responseSize)
{
    if (responseSize != nullptr) {
        *responseSize = 0;
    }
    try {
        return allocateResponse(invokeRequest(request), responseSize);
    } catch (...) {
        return allocateResponse(
            errorResponse(QStringLiteral("internal_error"), QStringLiteral("native request failed")),
            responseSize
        );
    }
}

void CJ_LAUNCHER_NATIVE_CALL cj_launcher_free(void* pointer)
{
    std::free(pointer);
}

} // extern "C"
