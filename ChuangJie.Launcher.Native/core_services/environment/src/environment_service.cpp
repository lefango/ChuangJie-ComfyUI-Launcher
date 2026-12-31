#include "cj/core/environment.hpp"

#include "environment_detail.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <memory>
#include <mutex>

namespace cj::environment {
namespace {

const QStringList kOperationNames{
    QStringLiteral("environment.capabilities"),
    QStringLiteral("environment.detect"),
    QStringLiteral("environment.import"),
    QStringLiteral("environment.create"),
    QStringLiteral("environment.edit"),
    QStringLiteral("environment.switch"),
    QStringLiteral("environment.list"),
    QStringLiteral("environment.snapshot"),
    QStringLiteral("environment.restore"),
    QStringLiteral("environment.component.rollback"),
};

std::mutex& executorMutex()
{
    static std::mutex mutex;
    return mutex;
}

WorkflowExecutor& executorStorage()
{
    static WorkflowExecutor executor;
    return executor;
}

WorkflowExecutor currentExecutor()
{
    std::lock_guard lock(executorMutex());
    return executorStorage();
}

QJsonObject withOperation(QJsonObject response, const QString& operation)
{
    if (response.value(QStringLiteral("code")).isString()
        && response.value(QStringLiteral("code")).toString() == QStringLiteral("internal_error")) {
        response.insert(QStringLiteral("operation"), operation);
        return response;
    }
    response.insert(QStringLiteral("operation"), operation);
    response.insert(QStringLiteral("abiVersion"), kAbiVersion);
    return response;
}

QString valueKey(const QString& name)
{
    return name;
}

bool duplicateField(const QJsonObject& object, const QString& name)
{
    bool duplicate = false;
    detail::field(object, name, &duplicate);
    return duplicate;
}

void setKnownField(QJsonObject* object, const QString& canonicalName, const QJsonValue& value)
{
    QString selected = canonicalName;
    for (auto it = object->constBegin(); it != object->constEnd(); ++it) {
        if (it.key().compare(canonicalName, Qt::CaseInsensitive) == 0) {
            selected = it.key();
            break;
        }
    }
    object->insert(selected, value);
}

QJsonObject defaultSettings()
{
    return QJsonObject{
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("Profiles"), QJsonArray{}},
        {QStringLiteral("ActiveProfileId"), QJsonValue(QJsonValue::Null)},
    };
}

class SettingsLock final {
public:
    explicit SettingsLock(const QString& settingsPath)
        : lock_(settingsPath + QStringLiteral(".lock"))
    {
        lock_.setStaleLockTime(30000);
    }

    bool acquire(int timeoutMs, QString* code, QString* message)
    {
        if (lock_.tryLock(timeoutMs)) return true;
        *code = QStringLiteral("settings_lock_timeout");
        *message = QStringLiteral(
            "无法获得 settings.json 的跨进程锁；该锁只与其他遵守同一协议的 Native 进程互斥。");
        return false;
    }

private:
    QLockFile lock_;
};

bool settingsPathFrom(const QJsonObject& request, QString* settingsPath, int* lockTimeoutMs,
                      QString* code, QString* message)
{
    *lockTimeoutMs = 10000;
    if (!detail::readRequiredString(request, QStringLiteral("SettingsPath"), settingsPath, message)
        || !detail::requireAbsolutePath(*settingsPath, QStringLiteral("settingsPath"), message)) {
        *code = QStringLiteral("invalid_path");
        return false;
    }
    *settingsPath = detail::cleanAbsolutePath(*settingsPath);
    const QFileInfo info(*settingsPath);
    if (info.exists() && !info.isFile()) {
        *code = QStringLiteral("io_error");
        *message = QStringLiteral("settingsPath is not a file");
        return false;
    }
    if (!detail::readOptionalInt(request, QStringLiteral("LockTimeoutMs"), lockTimeoutMs, message)
        || *lockTimeoutMs < 0 || *lockTimeoutMs > 120000) {
        *code = QStringLiteral("invalid_arguments");
        if (message->isEmpty()) *message = QStringLiteral("lockTimeoutMs must be in 0-120000");
        return false;
    }
    return true;
}

bool parseRawSettings(const QJsonObject& raw, QJsonObject* settings, bool* exists,
                      QString* code, QString* message)
{
    if (!exists || !*exists) {
        *settings = defaultSettings();
        return true;
    }
    const QStringList watched{
        QStringLiteral("SchemaVersion"),
        QStringLiteral("Profiles"),
        QStringLiteral("ActiveProfileId"),
    };
    for (const QString& name : watched) {
        if (duplicateField(raw, name)) {
            *code = QStringLiteral("invalid_config");
            *message = QStringLiteral("settings contains duplicate %1 properties").arg(name);
            return false;
        }
    }
    const QJsonValue schema = detail::field(raw, QStringLiteral("SchemaVersion"));
    if (!schema.isUndefined()) {
        if (!schema.isDouble() || schema.toDouble() != 1.0) {
            *code = QStringLiteral("invalid_config");
            *message = QStringLiteral("settings.SchemaVersion must be 1");
            return false;
        }
    }
    const QJsonValue profiles = detail::field(raw, QStringLiteral("Profiles"));
    if (!profiles.isUndefined() && !profiles.isArray()) {
        *code = QStringLiteral("invalid_config");
        *message = QStringLiteral("settings.Profiles must be an array");
        return false;
    }
    const QJsonValue active = detail::field(raw, QStringLiteral("ActiveProfileId"));
    if (!active.isUndefined() && !active.isString() && !active.isNull()) {
        *code = QStringLiteral("invalid_config");
        *message = QStringLiteral("settings.ActiveProfileId must be a string or null");
        return false;
    }
    *settings = raw;
    if (schema.isUndefined()) setKnownField(settings, QStringLiteral("SchemaVersion"), 1);
    if (profiles.isUndefined()) {
        setKnownField(settings, QStringLiteral("Profiles"), QJsonArray{});
    }
    if (active.isUndefined()) {
        setKnownField(settings, QStringLiteral("ActiveProfileId"), QJsonValue(QJsonValue::Null));
    }
    return true;
}

bool loadSettingsLocked(const QString& settingsPath, QJsonObject* settings, bool* exists,
                        QString* code, QString* message)
{
    QJsonObject raw;
    if (!detail::readObjectFile(settingsPath, &raw, exists, code, message)) return false;
    return parseRawSettings(raw, settings, exists, code, message);
}

bool writeSettingsLocked(const QString& settingsPath, const QJsonObject& settings,
                         bool* backupWritten, QString* code, QString* message)
{
    *backupWritten = false;
    const QStringList watched{
        QStringLiteral("SchemaVersion"),
        QStringLiteral("Profiles"),
        QStringLiteral("ActiveProfileId"),
    };
    for (const QString& name : watched) {
        if (duplicateField(settings, name)) {
            *code = QStringLiteral("invalid_config");
            *message = QStringLiteral("settings contains duplicate %1 properties").arg(name);
            return false;
        }
    }
    QJsonObject output = settings;
    const QJsonValue schema = detail::field(output, QStringLiteral("SchemaVersion"));
    if (!schema.isDouble() || schema.toDouble() != 1.0) {
        *code = QStringLiteral("invalid_config");
        *message = QStringLiteral("settings.SchemaVersion must be 1");
        return false;
    }
    const QJsonValue profiles = detail::field(output, QStringLiteral("Profiles"));
    if (!profiles.isArray()) {
        *code = QStringLiteral("invalid_config");
        *message = QStringLiteral("settings.Profiles must be an array");
        return false;
    }

    const QFileInfo info(settingsPath);
    if (!QDir().mkpath(info.absolutePath())) {
        *code = QStringLiteral("io_error");
        *message = QStringLiteral("unable to create settings directory");
        return false;
    }

    if (info.exists()) {
        QFile original(settingsPath);
        if (!original.open(QIODevice::ReadOnly)) {
            *code = QStringLiteral("io_error");
            *message = QStringLiteral("unable to read existing settings for backup");
            return false;
        }
        const QByteArray oldBytes = original.readAll();
        if (original.error() != QFileDevice::NoError) {
            *code = QStringLiteral("io_error");
            *message = QStringLiteral("unable to read existing settings for backup");
            return false;
        }
        original.close();

        QSaveFile backup(settingsPath + QStringLiteral(".bak"));
        backup.setDirectWriteFallback(false);
        if (!backup.open(QIODevice::WriteOnly)) {
            *code = QStringLiteral("backup_failed");
            *message = QStringLiteral("unable to open settings backup");
            return false;
        }
        if (backup.write(oldBytes) != oldBytes.size() || !backup.flush()) {
            backup.cancelWriting();
            *code = QStringLiteral("backup_failed");
            *message = QStringLiteral("unable to write settings backup");
            return false;
        }
        if (!backup.commit()) {
            *code = QStringLiteral("backup_failed");
            *message = QStringLiteral("unable to commit settings backup");
            return false;
        }
        *backupWritten = true;
    }

    QSaveFile replacement(settingsPath);
    replacement.setDirectWriteFallback(false);
    if (!replacement.open(QIODevice::WriteOnly)) {
        *code = QStringLiteral("io_error");
        *message = QStringLiteral("unable to open settings output");
        return false;
    }
    const QByteArray bytes = QJsonDocument(output).toJson(QJsonDocument::Indented);
    if (replacement.write(bytes) != bytes.size() || !replacement.flush()) {
        replacement.cancelWriting();
        *code = QStringLiteral("io_error");
        *message = QStringLiteral("unable to write settings output");
        return false;
    }
    if (!replacement.commit()) {
        *code = QStringLiteral("commit_failed");
        *message = QStringLiteral("unable to replace settings; original file was preserved");
        return false;
    }
    return true;
}

QJsonObject settingsFailure(const QString& operation, const QString& code,
                            const QString& message)
{
    QJsonObject response = detail::errorResponse(code, message);
    response.insert(QStringLiteral("operation"), operation);
    return response;
}

std::unique_ptr<SettingsLock> acquireSettingsLock(const QJsonObject& request,
                                                  const QString& operation,
                                                  QString* settingsPath,
                                                  QJsonObject* failure,
                                                  bool createParent = true)
{
    int lockTimeoutMs = 10000;
    QString code;
    QString message;
    if (!settingsPathFrom(request, settingsPath, &lockTimeoutMs, &code, &message)) {
        *failure = settingsFailure(operation, code, message);
        return {};
    }
    if (createParent) {
        const QString parent = QFileInfo(*settingsPath).absolutePath();
        if (!QDir().mkpath(parent)) {
            *failure = settingsFailure(
                operation, QStringLiteral("io_error"),
                QStringLiteral("unable to create the settings parent directory"));
            return {};
        }
    } else if (!QFileInfo(*settingsPath).exists()) {
        *failure = settingsFailure(operation, QStringLiteral("settings_not_found"),
                                   QStringLiteral("settings.json does not exist"));
        return {};
    }
    auto lock = std::make_unique<SettingsLock>(*settingsPath);
    if (!lock->acquire(lockTimeoutMs, &code, &message)) {
        *failure = settingsFailure(operation, code, message);
        return {};
    }
    return lock;
}

int matchingProfileByComfy(const QJsonObject& settings, const QString& comfyPath)
{
    const QJsonArray profiles = detail::profileArray(settings);
    for (qsizetype index = 0; index < profiles.size(); ++index) {
        if (!profiles.at(index).isObject()) continue;
        if (detail::samePath(
                detail::stringField(profiles.at(index).toObject(), QStringLiteral("ComfyPath")),
                comfyPath)) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool profileIdentityMatches(const QJsonObject& left, const QJsonObject& right)
{
    const QString leftComfy = detail::stringField(left, QStringLiteral("ComfyPath"));
    const QString rightComfy = detail::stringField(right, QStringLiteral("ComfyPath"));
    if (!leftComfy.isEmpty() && !rightComfy.isEmpty() && !detail::samePath(leftComfy, rightComfy)) {
        return false;
    }
    const QString leftRoot = detail::stringField(left, QStringLiteral("RootPath"));
    const QString rightRoot = detail::stringField(right, QStringLiteral("RootPath"));
    if (!leftRoot.isEmpty() && !rightRoot.isEmpty() && !detail::samePath(leftRoot, rightRoot)) {
        return false;
    }
    return true;
}

QJsonObject operationDetect(const QJsonObject& request)
{
    QString code;
    QString message;
    QJsonObject profile = detail::detectProfile(request, &code, &message);
    if (profile.isEmpty()) return detail::errorResponse(code, message);
    QJsonObject response = profile;
    response.insert(QStringLiteral("operation"), QStringLiteral("environment.detect"));
    response.insert(QStringLiteral("abiVersion"), kAbiVersion);
    return response;
}

QJsonObject operationImport(const QJsonObject& request, const ProgressCallback& progress,
                            const CancelledCallback& cancelled)
{
    if (cancelled && cancelled()) {
        return detail::errorResponse(QStringLiteral("cancelled"),
                                     QStringLiteral("environment import was cancelled"));
    }
    if (progress) {
        progress(QJsonObject{{QStringLiteral("operation"), QStringLiteral("environment.import")},
                             {QStringLiteral("stage"), QStringLiteral("detecting")}});
    }
    QString code;
    QString message;
    QJsonObject detected = detail::detectProfile(request, &code, &message);
    if (detected.isEmpty()) return detail::errorResponse(code, message);

    QJsonObject profile = detected.value(QStringLiteral("profile")).toObject();
    const QString rootPath = detail::stringField(profile, QStringLiteral("RootPath"));
    const QString comfyPath = detail::stringField(profile, QStringLiteral("ComfyPath"));
    bool imported = false;
    const QJsonObject preference = detail::importDrawThingPreference(
        rootPath, comfyPath, &profile, &imported, &code, &message);
    if (preference.isEmpty()) return detail::errorResponse(code, message);

    if (detail::field(request, QStringLiteral("SettingsPath")).isUndefined()) {
        QJsonObject response{
            {QStringLiteral("ok"), true},
            {QStringLiteral("operation"), QStringLiteral("environment.import")},
            {QStringLiteral("abiVersion"), kAbiVersion},
            {QStringLiteral("persisted"), false},
            {QStringLiteral("sourceModified"), false},
            {QStringLiteral("imported"), imported},
            {QStringLiteral("kind"), detected.value(QStringLiteral("kind"))},
            {QStringLiteral("profile"), profile},
            {QStringLiteral("preference"), preference},
        };
        return response;
    }

    QString settingsPath;
    QJsonObject failure;
    auto lock = acquireSettingsLock(request, QStringLiteral("environment.import"), &settingsPath,
                                    &failure);
    if (!lock) return failure;
    QJsonObject settings;
    bool settingsExisted = false;
    if (!loadSettingsLocked(settingsPath, &settings, &settingsExisted, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.import"), code, message);
    }

    const int existingIndex = matchingProfileByComfy(settings, comfyPath);
    bool portAdjusted = false;
    QString profileId;
    if (existingIndex >= 0) {
        const QJsonObject existing = detail::profileArray(settings).at(existingIndex).toObject();
        profileId = detail::stringField(existing, QStringLiteral("Id"));
        QJsonObject importedProfile = detail::mergeProfile(existing, profile);
        importedProfile.insert(QStringLiteral("Name"),
                               detail::stringField(existing, QStringLiteral("Name")));
        detail::ensureUniquePort(&importedProfile, settings, profileId, &portAdjusted);
        profile = importedProfile;
        QJsonArray profiles = detail::profileArray(settings);
        profiles.replace(existingIndex, profile);
        setKnownField(&settings, QStringLiteral("Profiles"), profiles);
    } else {
        profileId = detail::stringField(profile, QStringLiteral("Id"));
        detail::ensureUniquePort(&profile, settings, profileId, &portAdjusted);
        QJsonArray profiles = detail::profileArray(settings);
        profiles.append(profile);
        setKnownField(&settings, QStringLiteral("Profiles"), profiles);
    }
    setKnownField(&settings, QStringLiteral("ActiveProfileId"), profileId);
    bool backupWritten = false;
    if (!writeSettingsLocked(settingsPath, settings, &backupWritten, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.import"), code, message);
    }

    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.import")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("persisted"), true},
        {QStringLiteral("settingsExisted"), settingsExisted},
        {QStringLiteral("sourceModified"), false},
        {QStringLiteral("imported"), imported},
        {QStringLiteral("kind"), detected.value(QStringLiteral("kind"))},
        {QStringLiteral("profile"), profile},
        {QStringLiteral("activeProfileId"), profileId},
        {QStringLiteral("portAdjusted"), portAdjusted},
        {QStringLiteral("backupWritten"), backupWritten},
        {QStringLiteral("backupPath"),
         backupWritten ? settingsPath + QStringLiteral(".bak") : QString()},
        {QStringLiteral("preference"), preference},
    };
}

QJsonObject operationList(const QJsonObject& request)
{
    QString settingsPath;
    QJsonObject failure;
    auto lock = acquireSettingsLock(request, QStringLiteral("environment.list"), &settingsPath,
                                    &failure, false);
    if (!lock) {
        if (failure.value(QStringLiteral("code")).toString()
            == QStringLiteral("settings_not_found")) {
            return QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("operation"), QStringLiteral("environment.list")},
                {QStringLiteral("abiVersion"), kAbiVersion},
                {QStringLiteral("settingsExists"), false},
                {QStringLiteral("settingsPath"), settingsPath},
                {QStringLiteral("profiles"), QJsonArray{}},
                {QStringLiteral("activeProfileId"), QJsonValue(QJsonValue::Null)},
                {QStringLiteral("portsUnique"), true},
            };
        }
        return failure;
    }
    QJsonObject settings;
    bool exists = false;
    QString code;
    QString message;
    if (!loadSettingsLocked(settingsPath, &settings, &exists, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.list"), code, message);
    }

    QJsonArray profiles;
    QSet<int> ports;
    bool portsUnique = true;
    for (const QJsonValue& value : detail::profileArray(settings)) {
        if (!value.isObject()) continue;
        const QJsonObject profile = detail::canonicalProfile(value.toObject());
        profiles.append(profile);
        const QJsonValue launchValue = detail::field(profile, QStringLiteral("Launch"));
        const int port = launchValue.isObject()
            ? detail::intField(launchValue.toObject(), QStringLiteral("Port"), 0)
            : 0;
        if (port >= 1 && port <= 65535) {
            if (ports.contains(port)) portsUnique = false;
            ports.insert(port);
        }
    }
    QString active = detail::stringField(settings, QStringLiteral("ActiveProfileId"));
    if (!active.isEmpty() && detail::findProfileIndex(settings, active) < 0) active.clear();
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.list")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("settingsExists"), exists},
        {QStringLiteral("settingsPath"), settingsPath},
        {QStringLiteral("profiles"), profiles},
        {QStringLiteral("activeProfileId"), active.isEmpty() ? QJsonValue(QJsonValue::Null)
                                                             : QJsonValue(active)},
        {QStringLiteral("portsUnique"), portsUnique},
    };
}

QJsonObject operationEdit(const QJsonObject& request)
{
    QString settingsPath;
    QJsonObject failure;
    auto lock = acquireSettingsLock(request, QStringLiteral("environment.edit"), &settingsPath,
                                    &failure);
    if (!lock) return failure;
    QJsonObject settings;
    bool exists = false;
    QString code;
    QString message;
    if (!loadSettingsLocked(settingsPath, &settings, &exists, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.edit"), code, message);
    }
    if (!exists) {
        return settingsFailure(QStringLiteral("environment.edit"),
                               QStringLiteral("settings_not_found"),
                               QStringLiteral("settings.json does not exist"));
    }

    QString profileId;
    if (!detail::readRequiredString(request, QStringLiteral("ProfileId"), &profileId, &message)) {
        return settingsFailure(QStringLiteral("environment.edit"),
                               QStringLiteral("invalid_arguments"), message);
    }
    const QJsonValue updateValue = detail::field(request, QStringLiteral("Profile"));
    if (!updateValue.isObject()) {
        return settingsFailure(QStringLiteral("environment.edit"),
                               QStringLiteral("invalid_arguments"),
                               QStringLiteral("Profile must be an object"));
    }
    const int profileIndex = detail::findProfileIndex(settings, profileId);
    if (profileIndex < 0) {
        return settingsFailure(QStringLiteral("environment.edit"),
                               QStringLiteral("profile_not_found"),
                               QStringLiteral("profile was not found in settings"));
    }
    const QJsonObject update = updateValue.toObject();
    const QString updateId = detail::stringField(update, QStringLiteral("Id"));
    if (!updateId.isEmpty() && updateId != profileId) {
        return settingsFailure(QStringLiteral("environment.edit"),
                               QStringLiteral("profile_identity_conflict"),
                               QStringLiteral("Profile.Id must match ProfileId"));
    }

    QJsonObject current = detail::profileArray(settings).at(profileIndex).toObject();
    QJsonObject merged = detail::mergeProfile(current, update);
    merged.insert(QStringLiteral("Id"), profileId);
    for (const QString& fieldName : {QStringLiteral("RootPath"), QStringLiteral("ComfyPath"),
                                     QStringLiteral("PythonPath")}) {
        const QString value = detail::stringField(merged, fieldName);
        if (!value.isEmpty()
            && !detail::requireAbsolutePath(value, fieldName, &message)) {
            return settingsFailure(QStringLiteral("environment.edit"),
                                   QStringLiteral("invalid_path"), message);
        }
    }
    const QJsonObject launch = merged.value(QStringLiteral("Launch")).toObject();
    const int port = detail::intField(launch, QStringLiteral("Port"), 0);
    if (port < 1 || port > 65535) {
        return settingsFailure(QStringLiteral("environment.edit"),
                               QStringLiteral("invalid_arguments"),
                               QStringLiteral("Launch.Port must be in 1-65535"));
    }
    for (const QJsonValue& value : detail::profileArray(settings)) {
        if (!value.isObject()) continue;
        const QJsonObject other = value.toObject();
        if (detail::stringField(other, QStringLiteral("Id")) == profileId) continue;
        const QJsonValue otherLaunch = detail::field(other, QStringLiteral("Launch"));
        if (otherLaunch.isObject()
            && detail::intField(otherLaunch.toObject(), QStringLiteral("Port"), 0) == port) {
            return settingsFailure(QStringLiteral("environment.edit"),
                                   QStringLiteral("environment_port_conflict"),
                                   QStringLiteral("another profile already uses port %1")
                                       .arg(port));
        }
    }

    QJsonArray profiles = detail::profileArray(settings);
    profiles.replace(profileIndex, merged);
    setKnownField(&settings, QStringLiteral("Profiles"), profiles);
    bool backupWritten = false;
    if (!writeSettingsLocked(settingsPath, settings, &backupWritten, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.edit"), code, message);
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.edit")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("profile"), merged},
        {QStringLiteral("activeProfileId"),
         detail::field(settings, QStringLiteral("ActiveProfileId"))},
        {QStringLiteral("backupWritten"), backupWritten},
        {QStringLiteral("backupPath"),
         backupWritten ? settingsPath + QStringLiteral(".bak") : QString()},
    };
}

QJsonObject operationSwitch(const QJsonObject& request)
{
    QString settingsPath;
    QJsonObject failure;
    auto lock = acquireSettingsLock(request, QStringLiteral("environment.switch"), &settingsPath,
                                    &failure);
    if (!lock) return failure;
    QJsonObject settings;
    bool exists = false;
    QString code;
    QString message;
    if (!loadSettingsLocked(settingsPath, &settings, &exists, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.switch"), code, message);
    }
    QString profileId;
    if (!detail::readRequiredString(request, QStringLiteral("ProfileId"), &profileId, &message)) {
        return settingsFailure(QStringLiteral("environment.switch"),
                               QStringLiteral("invalid_arguments"), message);
    }
    const int index = detail::findProfileIndex(settings, profileId);
    if (index < 0) {
        return settingsFailure(QStringLiteral("environment.switch"),
                               QStringLiteral("profile_not_found"),
                               QStringLiteral("profile was not found in settings"));
    }
    QJsonObject selected = detail::profileArray(settings).at(index).toObject();
    const int port = detail::intField(
        selected.value(QStringLiteral("Launch")).toObject(), QStringLiteral("Port"), 0);
    for (const QJsonValue& value : detail::profileArray(settings)) {
        if (!value.isObject()) continue;
        const QJsonObject other = value.toObject();
        if (detail::stringField(other, QStringLiteral("Id")) == profileId) continue;
        const QJsonValue otherLaunch = detail::field(other, QStringLiteral("Launch"));
        if (port >= 1 && otherLaunch.isObject()
            && detail::intField(otherLaunch.toObject(), QStringLiteral("Port"), 0) == port) {
            return settingsFailure(QStringLiteral("environment.switch"),
                                   QStringLiteral("environment_port_conflict"),
                                   QStringLiteral("profile port %1 conflicts with another profile")
                                       .arg(port));
        }
    }
    setKnownField(&settings, QStringLiteral("ActiveProfileId"), profileId);
    bool backupWritten = false;
    if (!writeSettingsLocked(settingsPath, settings, &backupWritten, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.switch"), code, message);
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.switch")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("activeProfileId"), profileId},
        {QStringLiteral("profile"), detail::canonicalProfile(selected)},
        {QStringLiteral("backupWritten"), backupWritten},
        {QStringLiteral("backupPath"),
         backupWritten ? settingsPath + QStringLiteral(".bak") : QString()},
    };
}

bool isSensitiveArgumentFlag(const QString& argument)
{
    QString name = argument;
    const qsizetype equals = name.indexOf(QLatin1Char('='));
    if (equals >= 0) name = name.left(equals);
    name = name.toLower();
    static const QStringList sensitive{
        QStringLiteral("--token"),
        QStringLiteral("--api-key"),
        QStringLiteral("--apikey"),
        QStringLiteral("--hf-token"),
        QStringLiteral("--huggingface-token"),
        QStringLiteral("--auth-token"),
        QStringLiteral("--password"),
        QStringLiteral("--proxy"),
        QStringLiteral("--proxy-auth"),
        QStringLiteral("--credential"),
    };
    return sensitive.contains(name);
}

QJsonArray sanitizedArguments(const QJsonArray& input, int* redacted)
{
    *redacted = 0;
    QJsonArray result;
    for (qsizetype index = 0; index < input.size(); ++index) {
        if (!input.at(index).isString()) continue;
        const QString argument = input.at(index).toString();
        if (isSensitiveArgumentFlag(argument)) {
            const qsizetype equals = argument.indexOf(QLatin1Char('='));
            if (equals >= 0) {
                result.append(argument.left(equals + 1) + QStringLiteral("<redacted>"));
            } else {
                result.append(argument);
                result.append(QStringLiteral("<redacted>"));
                if (index + 1 < input.size()) ++index;
            }
            ++*redacted;
            continue;
        }
        result.append(argument);
    }
    return result;
}

QJsonObject snapshotProfile(const QJsonObject& source, bool includeExtraArguments,
                            int* redactedArguments)
{
    *redactedArguments = 0;
    const QJsonObject profile = detail::canonicalProfile(source);
    QJsonObject launch;
    const QJsonObject sourceLaunch = profile.value(QStringLiteral("Launch")).toObject();
    for (const QString& key : detail::launchDefaults().keys()) {
        if (key == QStringLiteral("ExtraArguments")) {
            if (!includeExtraArguments) {
                launch.insert(key, QJsonArray{});
                continue;
            }
            const QJsonValue arguments = detail::field(sourceLaunch, key);
            launch.insert(key, sanitizedArguments(
                                    arguments.isArray() ? arguments.toArray() : QJsonArray{},
                                    redactedArguments));
            continue;
        }
        const QJsonValue value = detail::field(sourceLaunch, key);
        if (!value.isUndefined()) launch.insert(key, value);
    }
    QJsonObject result;
    for (const QString& key : {QStringLiteral("Id"), QStringLiteral("Name"),
                               QStringLiteral("RootPath"), QStringLiteral("ComfyPath"),
                               QStringLiteral("PythonPath"), QStringLiteral("GitPath"),
                               QStringLiteral("InstanceRoot")}) {
        const QJsonValue value = detail::field(profile, key);
        if (!value.isUndefined()) result.insert(key, value);
    }
    result.insert(QStringLiteral("Launch"), detail::canonicalLaunch(launch));
    return result;
}

QJsonObject operationSnapshot(const QJsonObject& request, const ProgressCallback& progress,
                              const CancelledCallback& cancelled)
{
    if (cancelled && cancelled()) {
        return detail::errorResponse(QStringLiteral("cancelled"),
                                     QStringLiteral("environment snapshot was cancelled"));
    }
    QString settingsPath;
    QJsonObject failure;
    auto lock = acquireSettingsLock(request, QStringLiteral("environment.snapshot"),
                                    &settingsPath, &failure, false);
    if (!lock) return failure;
    QJsonObject settings;
    bool exists = false;
    QString code;
    QString message;
    if (!loadSettingsLocked(settingsPath, &settings, &exists, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.snapshot"), code, message);
    }
    if (!exists) {
        return settingsFailure(QStringLiteral("environment.snapshot"),
                               QStringLiteral("settings_not_found"),
                               QStringLiteral("settings.json does not exist"));
    }
    if (progress) {
        progress(QJsonObject{{QStringLiteral("operation"), QStringLiteral("environment.snapshot")},
                             {QStringLiteral("stage"), QStringLiteral("building")}});
    }

    bool allProfiles = detail::boolField(request, QStringLiteral("AllProfiles"), false);
    bool includeExtraArguments =
        detail::boolField(request, QStringLiteral("IncludeExtraArguments"), true);
    QString requestedId;
    if (!detail::readOptionalString(request, QStringLiteral("ProfileId"), &requestedId, &message)) {
        return settingsFailure(QStringLiteral("environment.snapshot"),
                               QStringLiteral("invalid_arguments"), message);
    }
    QJsonArray selected;
    int redactedArguments = 0;
    if (allProfiles) {
        for (const QJsonValue& value : detail::profileArray(settings)) {
            if (!value.isObject()) continue;
            int redacted = 0;
            selected.append(snapshotProfile(value.toObject(), includeExtraArguments, &redacted));
            redactedArguments += redacted;
        }
    } else {
        QString profileId = requestedId;
        if (profileId.isEmpty()) {
            profileId = detail::stringField(settings, QStringLiteral("ActiveProfileId"));
        }
        const QJsonObject profile = detail::findProfile(settings, profileId);
        if (profile.isEmpty()) {
            return settingsFailure(QStringLiteral("environment.snapshot"),
                                   QStringLiteral("profile_not_found"),
                                   QStringLiteral("active or requested profile was not found"));
        }
        selected.append(snapshotProfile(profile, includeExtraArguments, &redactedArguments));
    }
    if (selected.isEmpty()) {
        return settingsFailure(QStringLiteral("environment.snapshot"),
                               QStringLiteral("profile_not_found"),
                               QStringLiteral("settings contains no exportable profiles"));
    }
    QString activeId = detail::stringField(settings, QStringLiteral("ActiveProfileId"));
    if (!allProfiles && !requestedId.isEmpty()) activeId = requestedId;
    QJsonObject snapshot{
        {QStringLiteral("schema"), QStringLiteral("ChuangJie.EnvironmentSnapshot")},
        {QStringLiteral("schemaVersion"), kSnapshotVersion},
        {QStringLiteral("createdAt"),
         QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("activeProfileId"),
         activeId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(activeId)},
        {QStringLiteral("profiles"), selected},
        {QStringLiteral("secretsIncluded"), false},
        {QStringLiteral("excludedSettings"),
         QJsonArray{QStringLiteral("Ai"), QStringLiteral("Network"), QStringLiteral("BrowserPath"),
                    QStringLiteral("PreviousComponents"), QStringLiteral("DependencyAuditStamps")}},
    };

    QString snapshotPath;
    if (!detail::readOptionalString(request, QStringLiteral("SnapshotPath"), &snapshotPath,
                                    &message)) {
        return settingsFailure(QStringLiteral("environment.snapshot"),
                               QStringLiteral("invalid_arguments"), message);
    }
    if (!snapshotPath.isEmpty()) {
        if (!detail::requireAbsolutePath(snapshotPath, QStringLiteral("snapshotPath"), &message)) {
            return settingsFailure(QStringLiteral("environment.snapshot"),
                                   QStringLiteral("invalid_path"), message);
        }
        snapshotPath = detail::cleanAbsolutePath(snapshotPath);
        if (detail::samePath(snapshotPath, settingsPath)
            || detail::samePath(snapshotPath, settingsPath + QStringLiteral(".bak"))) {
            return settingsFailure(QStringLiteral("environment.snapshot"),
                                   QStringLiteral("invalid_path"),
                                   QStringLiteral("snapshotPath must not overwrite settings or its backup"));
        }
        if (!detail::writeJsonAtomic(snapshotPath, snapshot, &code, &message)) {
            return settingsFailure(QStringLiteral("environment.snapshot"), code, message);
        }
    }

    QJsonObject response{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.snapshot")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("snapshot"), snapshot},
        {QStringLiteral("exported"), !snapshotPath.isEmpty()},
        {QStringLiteral("snapshotPath"), snapshotPath},
        {QStringLiteral("redactedArguments"), redactedArguments},
        {QStringLiteral("secretsIncluded"), false},
    };
    return response;
}

bool loadSnapshot(const QJsonObject& request, QJsonObject* snapshot, QString* code,
                  QString* message)
{
    const QJsonValue inlineValue = detail::field(request, QStringLiteral("Snapshot"));
    if (inlineValue.isObject()) {
        *snapshot = inlineValue.toObject();
        return true;
    }
    QString snapshotPath;
    if (!detail::readRequiredString(request, QStringLiteral("SnapshotPath"), &snapshotPath,
                                    message)
        || !detail::requireAbsolutePath(snapshotPath, QStringLiteral("snapshotPath"), message)) {
        *code = QStringLiteral("invalid_arguments");
        return false;
    }
    bool exists = false;
    if (!detail::readObjectFile(snapshotPath, snapshot, &exists, code, message)) return false;
    if (!exists) {
        *code = QStringLiteral("snapshot_not_found");
        *message = QStringLiteral("environment snapshot file does not exist");
        return false;
    }
    return true;
}

QJsonObject operationRestore(const QJsonObject& request, const CancelledCallback& cancelled)
{
    if (cancelled && cancelled()) {
        return detail::errorResponse(QStringLiteral("cancelled"),
                                     QStringLiteral("environment restore was cancelled"));
    }
    QJsonObject snapshot;
    QString code;
    QString message;
    if (!loadSnapshot(request, &snapshot, &code, &message)) {
        return detail::errorResponse(code, message);
    }
    const qsizetype schemaVersion =
        detail::field(snapshot, QStringLiteral("schemaVersion")).toInteger(-1);
    if (schemaVersion != kSnapshotVersion) {
        return detail::errorResponse(QStringLiteral("invalid_config"),
                                     QStringLiteral("unsupported environment snapshot version"));
    }
    const QJsonValue profilesValue = detail::field(snapshot, QStringLiteral("profiles"));
    if (!profilesValue.isArray() || profilesValue.toArray().isEmpty()) {
        return detail::errorResponse(QStringLiteral("invalid_config"),
                                     QStringLiteral("snapshot must contain at least one profile"));
    }

    QString requestedId;
    if (!detail::readOptionalString(request, QStringLiteral("ProfileId"), &requestedId,
                                    &message)) {
        return detail::errorResponse(QStringLiteral("invalid_arguments"), message);
    }
    QJsonObject snapshotProfileValue;
    for (const QJsonValue& value : profilesValue.toArray()) {
        if (!value.isObject()) continue;
        const QJsonObject candidate = value.toObject();
        const QString candidateId = detail::stringField(candidate, QStringLiteral("Id"));
        if (requestedId.isEmpty() || candidateId == requestedId) {
            snapshotProfileValue = candidate;
            break;
        }
    }
    if (snapshotProfileValue.isEmpty()) {
        return detail::errorResponse(QStringLiteral("profile_mismatch"),
                                     QStringLiteral("requested profile is not present in snapshot"));
    }
    const QString snapshotId =
        detail::stringField(snapshotProfileValue, QStringLiteral("Id"));
    if (!requestedId.isEmpty() && snapshotId != requestedId) {
        return detail::errorResponse(QStringLiteral("profile_mismatch"),
                                     QStringLiteral("requested profile does not match snapshot profile"));
    }

    QString settingsPath;
    QJsonObject failure;
    auto lock = acquireSettingsLock(request, QStringLiteral("environment.restore"),
                                    &settingsPath, &failure);
    if (!lock) return failure;
    QJsonObject settings;
    bool exists = false;
    if (!loadSettingsLocked(settingsPath, &settings, &exists, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.restore"), code, message);
    }

    int ignoredRedactions = 0;
    const QJsonObject incoming =
        snapshotProfile(snapshotProfileValue, true, &ignoredRedactions);
    const QString snapshotComfy = detail::stringField(incoming, QStringLiteral("ComfyPath"));
    if (snapshotComfy.isEmpty()
        || !detail::requireAbsolutePath(snapshotComfy, QStringLiteral("snapshot.ComfyPath"),
                                        &message)) {
        return settingsFailure(QStringLiteral("environment.restore"),
                               QStringLiteral("invalid_path"),
                               message.isEmpty()
                                   ? QStringLiteral("snapshot profile is missing ComfyPath")
                                   : message);
    }

    const int existingIndex = detail::findProfileIndex(settings, snapshotId);
    QJsonArray profiles = detail::profileArray(settings);
    bool created = false;
    QJsonObject restored;
    if (existingIndex >= 0) {
        const QJsonObject existing = profiles.at(existingIndex).toObject();
        if (!profileIdentityMatches(existing, incoming)) {
            return settingsFailure(
                QStringLiteral("environment.restore"),
                QStringLiteral("profile_identity_conflict"),
                QStringLiteral("snapshot profile does not match the existing profile identity"));
        }
        restored = detail::mergeProfile(existing, incoming);
        restored.insert(QStringLiteral("Id"), snapshotId);
    } else {
        const int samePathIndex = matchingProfileByComfy(settings, snapshotComfy);
        if (samePathIndex >= 0) {
            return settingsFailure(
                QStringLiteral("environment.restore"),
                QStringLiteral("profile_identity_conflict"),
                QStringLiteral("another unrelated profile already uses this ComfyUI path"));
        }
        restored = incoming;
        restored.insert(QStringLiteral("Id"), snapshotId);
        created = true;
    }

    const int restoredPort = detail::intField(
        restored.value(QStringLiteral("Launch")).toObject(), QStringLiteral("Port"), 0);
    bool portConflict = false;
    for (const QJsonValue& value : profiles) {
        if (!value.isObject()) continue;
        const QJsonObject other = value.toObject();
        if (detail::stringField(other, QStringLiteral("Id")) == snapshotId) continue;
        const QJsonValue launch = detail::field(other, QStringLiteral("Launch"));
        if (launch.isObject()
            && detail::intField(launch.toObject(), QStringLiteral("Port"), 0) == restoredPort) {
            portConflict = true;
            break;
        }
    }
    const bool requireExactPort =
        detail::boolField(request, QStringLiteral("RequireExactPort"), false);
    bool portAdjusted = false;
    if (portConflict) {
        if (requireExactPort) {
            return settingsFailure(
                QStringLiteral("environment.restore"),
                QStringLiteral("environment_port_conflict"),
                QStringLiteral("snapshot port conflicts with another profile"));
        }
        detail::ensureUniquePort(&restored, settings, snapshotId, &portAdjusted);
    }
    if (created) profiles.append(restored);
    else profiles.replace(existingIndex, restored);
    setKnownField(&settings, QStringLiteral("Profiles"), profiles);

    bool selectProfile = detail::boolField(request, QStringLiteral("Select"), false);
    const QString currentActive =
        detail::stringField(settings, QStringLiteral("ActiveProfileId"));
    if (selectProfile || currentActive.isEmpty()) {
        setKnownField(&settings, QStringLiteral("ActiveProfileId"), snapshotId);
    }
    bool backupWritten = false;
    if (!writeSettingsLocked(settingsPath, settings, &backupWritten, &code, &message)) {
        return settingsFailure(QStringLiteral("environment.restore"), code, message);
    }
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.restore")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("created"), created},
        {QStringLiteral("profile"), detail::canonicalProfile(restored)},
        {QStringLiteral("activeProfileId"),
         detail::field(settings, QStringLiteral("ActiveProfileId"))},
        {QStringLiteral("portAdjusted"), portAdjusted},
        {QStringLiteral("backupWritten"), backupWritten},
        {QStringLiteral("backupPath"),
         backupWritten ? settingsPath + QStringLiteral(".bak") : QString()},
    };
}

QJsonObject createPlan(const QJsonObject& request, QJsonObject* profile,
                       QString* ownershipToken, QString* workflowId,
                       QString* code, QString* message)
{
    QString targetRoot;
    if (!detail::readRequiredString(request, QStringLiteral("TargetRoot"), &targetRoot, message)
        || !detail::requireAbsolutePath(targetRoot, QStringLiteral("targetRoot"), message)) {
        *code = QStringLiteral("invalid_path");
        return {};
    }
    targetRoot = detail::cleanAbsolutePath(targetRoot);
    const QFileInfo targetInfo(targetRoot);
    if (targetInfo.exists()) {
        if (!targetInfo.isDir()) {
            *code = QStringLiteral("target_not_empty");
            *message = QStringLiteral("目标路径不是空目录，请选择新的环境目录。");
            return {};
        }
        const QFileInfoList entries =
            QDir(targetRoot).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
        if (!entries.isEmpty()) {
            *code = QStringLiteral("target_not_empty");
            *message = QStringLiteral("目标目录不是空目录，请选择新的环境目录。");
            return {};
        }
    }

    QString name = detail::stringField(request, QStringLiteral("Name"),
                                       QStringLiteral("ComfyUI 独立环境"));
    QString seedPython;
    if (!detail::readOptionalString(request, QStringLiteral("SeedPython"), &seedPython, message)
        || (!seedPython.isEmpty()
            && !detail::requireAbsolutePath(seedPython, QStringLiteral("seedPython"), message))) {
        *code = QStringLiteral("invalid_path");
        return {};
    }
    QString gitPath = detail::stringField(request, QStringLiteral("GitPath"),
                                          QStringLiteral("git"));
    QString repository = detail::stringField(
        request, QStringLiteral("Repository"),
        QStringLiteral("https://github.com/Comfy-Org/ComfyUI.git"));
    if (repository.trimmed().isEmpty()) {
        *code = QStringLiteral("invalid_arguments");
        *message = QStringLiteral("Repository must not be empty");
        return {};
    }
    QString launcherRoot;
    QString instanceRoot;
    if (!detail::readOptionalString(request, QStringLiteral("LauncherRoot"), &launcherRoot, message)
        || !detail::readOptionalString(request, QStringLiteral("InstanceRoot"), &instanceRoot,
                                       message)) {
        *code = QStringLiteral("invalid_arguments");
        return {};
    }
    if (!launcherRoot.isEmpty()
        && !detail::requireAbsolutePath(launcherRoot, QStringLiteral("launcherRoot"), message)) {
        *code = QStringLiteral("invalid_path");
        return {};
    }
    if (!instanceRoot.isEmpty()
        && !detail::requireAbsolutePath(instanceRoot, QStringLiteral("instanceRoot"), message)) {
        *code = QStringLiteral("invalid_path");
        return {};
    }
    *ownershipToken = detail::stringField(request, QStringLiteral("OwnershipToken"));
    if (ownershipToken->isEmpty()) {
        *ownershipToken = QUuid::createUuid().toString(QUuid::Id128);
    }
    QString id;
    if (!detail::readOptionalString(request, QStringLiteral("ProfileId"), &id, message)) {
        *code = QStringLiteral("invalid_arguments");
        return {};
    }
    if (id.isEmpty()) id = QUuid::createUuid().toString(QUuid::Id128);
    if (id.size() > 128 || id.contains(QLatin1Char('/')) || id.contains(QLatin1Char('\\'))) {
        *code = QStringLiteral("invalid_arguments");
        *message = QStringLiteral("profileId must be a short identifier without path separators");
        return {};
    }
    *workflowId = QStringLiteral("env-create-") + id;

    if (instanceRoot.isEmpty() && !launcherRoot.isEmpty()) {
        instanceRoot = QDir(detail::cleanAbsolutePath(launcherRoot))
                           .filePath(QStringLiteral("tools/envs/") + id);
    }
    QJsonObject created{
        {QStringLiteral("Id"), id},
        {QStringLiteral("Name"), name},
        {QStringLiteral("RootPath"), targetRoot},
        {QStringLiteral("ComfyPath"), QDir(targetRoot).filePath(QStringLiteral("ComfyUI"))},
        {QStringLiteral("PythonPath"),
         QDir(targetRoot).filePath(QStringLiteral(".venv/Scripts/python.exe"))},
        {QStringLiteral("GitPath"), gitPath},
        {QStringLiteral("Launch"), detail::launchDefaults()},
    };
    if (!instanceRoot.isEmpty()) {
        created.insert(QStringLiteral("InstanceRoot"), detail::cleanAbsolutePath(instanceRoot));
    }
    *profile = detail::canonicalProfile(created);
    return QJsonObject{
        {QStringLiteral("plan"), *profile},
        {QStringLiteral("repository"), repository},
        {QStringLiteral("seedPython"), seedPython},
        {QStringLiteral("gitPath"), gitPath},
        {QStringLiteral("launcherRoot"), detail::cleanAbsolutePath(launcherRoot)},
        {QStringLiteral("instanceRoot"),
         instanceRoot.isEmpty() ? QString()
                                : detail::cleanAbsolutePath(instanceRoot)},
        {QStringLiteral("catalog"),
         QJsonObject{
             {QStringLiteral("comfyuiVersion"), QStringLiteral("0.46.0")},
             {QStringLiteral("pythonVersion"), QStringLiteral("3.13.11")},
             {QStringLiteral("torchVersion"), QStringLiteral("2.14.0+cu130")},
             {QStringLiteral("torchVisionVersion"), QStringLiteral("0.29.0+cu130")},
             {QStringLiteral("torchAudioVersion"), QStringLiteral("2.11.0+cu130")},
             {QStringLiteral("cudaVersion"), QStringLiteral("13.0")},
             {QStringLiteral("gitVersion"), QStringLiteral("2.39.2.windows.1")},
         }},
        {QStringLiteral("ownershipToken"), *ownershipToken},
    };
}

QJsonObject rollbackDescriptor(const QJsonObject& workflowResult, const QString& token)
{
    const QJsonValue rollbackValue = detail::field(workflowResult, QStringLiteral("Rollback"));
    const QJsonObject rollback = rollbackValue.isObject() ? rollbackValue.toObject()
                                                          : QJsonObject{};
    const bool indicatedOwned =
        detail::boolField(rollback, QStringLiteral("Owned"), false)
        || detail::boolField(workflowResult, QStringLiteral("Owned"), false);
    const QString resultToken = detail::stringField(rollback, QStringLiteral("Token"));
    const bool confirmed = indicatedOwned && resultToken == token;
    return QJsonObject{
        {QStringLiteral("owned"), confirmed},
        {QStringLiteral("executorConfirmed"), confirmed},
        {QStringLiteral("token"), token},
        {QStringLiteral("preservedPaths"), detail::field(rollback, QStringLiteral("PreservedPaths")).toArray()},
        {QStringLiteral("rule"),
         QStringLiteral(
             "Only the executor may remove entries it created after verifying its saved ownership token; "
             "environment never deletes target files.")},
    };
}

QJsonObject invokeCreateRollback(const WorkflowExecutor& executor, const QJsonObject& plan,
                                 const QJsonObject& workflowResult, const QString& workflowId,
                                 const QString& token, const QString& reason,
                                 const ProgressCallback& progress)
{
    if (!executor) {
        return QJsonObject{{QStringLiteral("ok"), false},
                           {QStringLiteral("code"), QStringLiteral("workflow_executor_missing")},
                           {QStringLiteral("message"),
                            QStringLiteral("no executor is available for environment.rollback")}};
    }
    QJsonObject rollback = rollbackDescriptor(workflowResult, token);
    rollback.insert(QStringLiteral("reason"), reason);
    QJsonObject rollbackRequest = plan;
    rollbackRequest.insert(QStringLiteral("rollback"), rollback);
    rollbackRequest.insert(QStringLiteral("reason"), reason);
    rollbackRequest.insert(QStringLiteral("ownershipToken"), token);
    const WorkflowContext context{
        QStringLiteral("environment.rollback"),
        workflowId,
        token,
        workflowId + QStringLiteral("-rollback"),
        rollbackRequest,
        progress,
        {},
    };
    if (progress) {
        progress(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("environment.rollback")},
            {QStringLiteral("stage"), QStringLiteral("rollback")},
            {QStringLiteral("workflowId"), workflowId},
            {QStringLiteral("ownershipToken"), token},
            {QStringLiteral("reason"), reason},
        });
    }
    try {
        QJsonObject result = executor(context);
        if (!result.value(QStringLiteral("ok")).isBool()) {
            return QJsonObject{
                {QStringLiteral("ok"), false},
                {QStringLiteral("code"), QStringLiteral("invalid_rollback_result")},
                {QStringLiteral("message"),
                 QStringLiteral("executor rollback must return an object with a boolean ok field")},
                {QStringLiteral("workflowResult"), result},
            };
        }
        return result;
    } catch (const std::exception& error) {
        return QJsonObject{
            {QStringLiteral("ok"), false},
            {QStringLiteral("code"), QStringLiteral("rollback_failed")},
            {QStringLiteral("message"),
             QStringLiteral("rollback executor failed: %1").arg(QString::fromUtf8(error.what()))},
        };
    } catch (...) {
        return QJsonObject{
            {QStringLiteral("ok"), false},
            {QStringLiteral("code"), QStringLiteral("rollback_failed")},
            {QStringLiteral("message"), QStringLiteral("rollback executor failed")},
        };
    }
}

QJsonObject createFailureWithRollback(
    const WorkflowExecutor& executor, const QJsonObject& plan,
    const QJsonObject& workflowResult, const QString& workflowId, const QString& token,
    const QString& code, const QString& message, bool attemptRollback,
    const ProgressCallback& progress)
{
    QJsonObject response = detail::errorResponse(code, message);
    response.insert(QStringLiteral("workflowId"), workflowId);
    response.insert(QStringLiteral("ownershipToken"), token);
    response.insert(QStringLiteral("workflowResult"), workflowResult);
    QJsonObject descriptor = rollbackDescriptor(workflowResult, token);
    if (attemptRollback) {
        const QJsonObject rollbackResult = invokeCreateRollback(
            executor, plan, workflowResult, workflowId, token,
            QStringLiteral("%1: %2").arg(code, message), progress);
        const bool rollbackOk = rollbackResult.value(QStringLiteral("ok")).toBool();
        response.insert(QStringLiteral("rollbackAttempted"), true);
        response.insert(QStringLiteral("rollbackResult"), rollbackResult);
        response.insert(QStringLiteral("rollbackFailed"), !rollbackOk);
        descriptor.insert(QStringLiteral("attempted"), true);
        descriptor.insert(QStringLiteral("succeeded"), rollbackOk);
        if (rollbackResult.contains(QStringLiteral("removed"))) {
            descriptor.insert(QStringLiteral("removed"),
                              rollbackResult.value(QStringLiteral("removed")));
        }
        if (!rollbackOk) {
            descriptor.insert(QStringLiteral("failureCode"),
                              rollbackResult.value(QStringLiteral("code")));
            descriptor.insert(QStringLiteral("failureMessage"),
                              rollbackResult.value(QStringLiteral("message")));
        }
    } else {
        response.insert(QStringLiteral("rollbackAttempted"), false);
        response.insert(QStringLiteral("rollbackFailed"), false);
        descriptor.insert(QStringLiteral("attempted"), false);
    }
    response.insert(QStringLiteral("rollback"), descriptor);
    return response;
}

QJsonObject operationCreate(const QJsonObject& request, const ProgressCallback& progress,
                            const CancelledCallback& cancelled, WorkflowExecutor executor)
{
    if (cancelled && cancelled()) {
        return detail::errorResponse(QStringLiteral("cancelled"),
                                     QStringLiteral("environment creation was cancelled"));
    }
    QString code;
    QString message;
    QJsonObject profile;
    QString ownershipToken;
    QString workflowId;
    QJsonObject plan = createPlan(request, &profile, &ownershipToken, &workflowId, &code, &message);
    if (plan.isEmpty()) return detail::errorResponse(code, message);

    if (!executor) executor = currentExecutor();
    if (!executor) {
        QJsonObject response = detail::errorResponse(
            QStringLiteral("workflow_executor_missing"),
            QStringLiteral("First-install execution is owned by the package workflow executor."));
        response.insert(QStringLiteral("plan"), plan);
        response.insert(QStringLiteral("ownershipToken"), ownershipToken);
        response.insert(QStringLiteral("workflowId"), workflowId);
        return response;
    }

    const QString operationId = workflowId;
    const WorkflowContext context{
        QStringLiteral("environment.create"),
        workflowId,
        ownershipToken,
        operationId,
        plan,
        progress,
        cancelled,
    };
    if (progress) {
        progress(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("environment.create")},
            {QStringLiteral("stage"), QStringLiteral("workflow")},
            {QStringLiteral("workflowId"), workflowId},
            {QStringLiteral("ownershipToken"), ownershipToken},
        });
    }
    QJsonObject workflowResult;
    try {
        workflowResult = executor(context);
    } catch (const std::exception& error) {
        return createFailureWithRollback(
            executor, plan, {}, workflowId, ownershipToken,
            QStringLiteral("workflow_failed"),
            QStringLiteral("environment workflow failed: %1")
                .arg(QString::fromUtf8(error.what())),
            false, progress);
    } catch (...) {
        return createFailureWithRollback(
            executor, plan, {}, workflowId, ownershipToken,
            QStringLiteral("workflow_failed"),
            QStringLiteral("environment workflow failed"), false, progress);
    }
    if (!workflowResult.value(QStringLiteral("ok")).isBool()) {
        return createFailureWithRollback(
            executor, plan, workflowResult, workflowId, ownershipToken,
            QStringLiteral("invalid_workflow_result"),
            QStringLiteral("executor must return an object with a boolean ok field"),
            false, progress);
    }
    if (!workflowResult.value(QStringLiteral("ok")).toBool()) {
        const QString failureCode = detail::stringField(
            workflowResult, QStringLiteral("code"), QStringLiteral("workflow_failed"));
        const QString failureMessage = detail::stringField(
            workflowResult, QStringLiteral("message"),
            QStringLiteral("environment workflow failed"));
        const bool confirmedOwnership =
            rollbackDescriptor(workflowResult, ownershipToken)
                .value(QStringLiteral("owned")).toBool();
        return createFailureWithRollback(
            executor, plan, workflowResult, workflowId, ownershipToken,
            failureCode, failureMessage, confirmedOwnership, progress);
    }
    if (cancelled && cancelled()) {
        return createFailureWithRollback(
            executor, plan, workflowResult, workflowId, ownershipToken,
            QStringLiteral("cancelled"), QStringLiteral("environment creation was cancelled"),
            true, progress);
    }

    const QString plannedProfileId = detail::stringField(profile, QStringLiteral("Id"));
    const QJsonValue returnedProfile = detail::field(workflowResult, QStringLiteral("Profile"));
    if (returnedProfile.isObject()) {
        profile = detail::mergeProfile(profile, returnedProfile.toObject());
    }
    profile.insert(QStringLiteral("Id"), plannedProfileId);

    QString settingsPath;
    const bool persist = !detail::field(request, QStringLiteral("SettingsPath")).isUndefined();
    bool persisted = false;
    bool portAdjusted = false;
    bool backupWritten = false;
    if (persist) {
        QJsonObject failure;
        auto lock = acquireSettingsLock(request, QStringLiteral("environment.create"),
                                        &settingsPath, &failure);
        if (!lock) {
            return createFailureWithRollback(
                executor, plan, workflowResult, workflowId, ownershipToken,
                failure.value(QStringLiteral("code")).toString(QStringLiteral("io_error")),
                failure.value(QStringLiteral("message")).toString(
                    QStringLiteral("unable to acquire settings lock")),
                true, progress);
        }
        QJsonObject settings;
        bool exists = false;
        if (!loadSettingsLocked(settingsPath, &settings, &exists, &code, &message)) {
            return createFailureWithRollback(
                executor, plan, workflowResult, workflowId, ownershipToken,
                code, message, true, progress);
        }
        const QString newId = detail::stringField(profile, QStringLiteral("Id"));
        if (detail::findProfileIndex(settings, newId) >= 0) {
            return createFailureWithRollback(
                executor, plan, workflowResult, workflowId, ownershipToken,
                QStringLiteral("duplicate_profile_id"),
                QStringLiteral("该环境 profile Id 已存在于 settings.json"),
                true, progress);
        }
        const int existingIndex =
            matchingProfileByComfy(settings, detail::stringField(profile, QStringLiteral("ComfyPath")));
        if (existingIndex >= 0) {
            return createFailureWithRollback(
                executor, plan, workflowResult, workflowId, ownershipToken,
                QStringLiteral("profile_identity_conflict"),
                QStringLiteral("该 ComfyUI 路径已登记为其他环境 profile"),
                true, progress);
        }
        detail::ensureUniquePort(&profile, settings, newId, &portAdjusted);
        QJsonArray profiles = detail::profileArray(settings);
        profiles.append(profile);
        setKnownField(&settings, QStringLiteral("Profiles"), profiles);
        setKnownField(&settings, QStringLiteral("ActiveProfileId"), newId);
        if (!writeSettingsLocked(settingsPath, settings, &backupWritten, &code, &message)) {
            return createFailureWithRollback(
                executor, plan, workflowResult, workflowId, ownershipToken,
                code, message, true, progress);
        }
        persisted = true;
    }

    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.create")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("profile"), profile},
        {QStringLiteral("ownershipToken"), ownershipToken},
        {QStringLiteral("workflowId"), workflowId},
        {QStringLiteral("workflowResult"), workflowResult},
        {QStringLiteral("persisted"), persisted},
        {QStringLiteral("settingsPath"), settingsPath},
        {QStringLiteral("portAdjusted"), portAdjusted},
        {QStringLiteral("backupWritten"), backupWritten},
    };
}

bool profilePathsMatch(const QJsonObject& left, const QJsonObject& right, const QStringList& fields)
{
    return std::all_of(fields.cbegin(), fields.cend(), [&](const QString& key) {
        const QString a = detail::stringField(left, key);
        const QString b = detail::stringField(right, key);
        return a == b || (!a.isEmpty() && !b.isEmpty() && detail::samePath(a, b));
    });
}

QJsonObject transitionComponentProfile(const QJsonObject& request, const QJsonObject& original,
    const QJsonObject& prepared, bool rollback, const CancelledCallback& cancelled)
{
    const QString operation = rollback ? QStringLiteral("environment.component.rollback")
                                       : QStringLiteral("environment.component.commit");
    if (cancelled && cancelled())
        return settingsFailure(operation, QStringLiteral("cancelled"), QStringLiteral("component transition cancelled"));
    QString settingsPath;
    QJsonObject failure;
    auto lock = acquireSettingsLock(request, operation, &settingsPath, &failure);
    if (!lock) return failure;
    QString profileId;
    QString message;
    if (!detail::readRequiredString(request, QStringLiteral("ProfileId"), &profileId, &message))
        return settingsFailure(operation, QStringLiteral("invalid_arguments"), message);
    QJsonObject settings;
    bool exists = false;
    QString code;
    if (!loadSettingsLocked(settingsPath, &settings, &exists, &code, &message))
        return settingsFailure(operation, code, message);
    if (profileId != detail::stringField(settings, QStringLiteral("ActiveProfileId")))
        return settingsFailure(operation, QStringLiteral("component_conflict"), QStringLiteral("active profile changed"));
    auto profiles = detail::profileArray(settings);
    const int index = detail::findProfileIndex(settings, profileId);
    if (index < 0)
        return settingsFailure(operation, QStringLiteral("profile_not_found"), QStringLiteral("active profile was not found"));
    const auto current = profiles.at(index).toObject();
    bool duplicate = false;
    const auto history = detail::field(settings, QStringLiteral("PreviousComponents"), &duplicate);
    if (duplicate || (!history.isUndefined() && !history.isNull() && !history.isObject()))
        return settingsFailure(operation, QStringLiteral("invalid_settings"), QStringLiteral("PreviousComponents must be an object"));
    auto previous = history.toObject();
    const auto replacement = rollback ? previous.value(profileId).toObject() : prepared;
    if (replacement.isEmpty())
        return settingsFailure(operation, QStringLiteral("component_candidate_missing"), QStringLiteral("component profile is unavailable"));
    const QStringList layout{QStringLiteral("RootPath"), QStringLiteral("ComfyPath")};
    const QStringList tools{QStringLiteral("PythonPath"), QStringLiteral("GitPath")};
    if (detail::stringField(replacement, QStringLiteral("Id")) != profileId
        || !profilePathsMatch(current, replacement, layout)
        || (!rollback && (detail::stringField(original, QStringLiteral("Id")) != profileId
            || !profilePathsMatch(current, original, layout) || !profilePathsMatch(current, original, tools))))
        return settingsFailure(operation, QStringLiteral("component_conflict"), QStringLiteral("profile identity or component paths changed"));
    const QString python = detail::stringField(replacement, QStringLiteral("PythonPath"));
    const QString git = detail::stringField(replacement, QStringLiteral("GitPath"));
    if (!QDir::isAbsolutePath(python) || !QFileInfo(python).isFile()
        || (QDir::isAbsolutePath(git) && !QFileInfo(git).isFile()))
        return settingsFailure(operation, QStringLiteral("component_tool_missing"), QStringLiteral("component executable is unavailable"));
    if (profilePathsMatch(current, replacement, tools))
        return settingsFailure(operation, QStringLiteral("component_conflict"), QStringLiteral("component profile is already selected"));

    auto updated = current;
    for (const QString& key : tools)
        setKnownField(&updated, key, detail::stringField(replacement, key));
    profiles[index] = updated;
    previous.insert(profileId, current);
    setKnownField(&settings, QStringLiteral("Profiles"), profiles);
    setKnownField(&settings, QStringLiteral("PreviousComponents"), previous);
    if (cancelled && cancelled())
        return settingsFailure(operation, QStringLiteral("cancelled"), QStringLiteral("component transition cancelled"));
    bool backupWritten = false;
    if (!writeSettingsLocked(settingsPath, settings, &backupWritten, &code, &message))
        return settingsFailure(operation, code, message);
    return withOperation({{QStringLiteral("ok"), true}, {QStringLiteral("profile"), detail::canonicalProfile(updated)},
        {QStringLiteral("backupWritten"), backupWritten}}, operation);
}

QJsonObject operationCapabilities()
{
    QJsonArray operationsValue;
    for (const QString& operation : kOperationNames) operationsValue.append(operation);
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("operation"), QStringLiteral("environment.capabilities")},
        {QStringLiteral("abiVersion"), kAbiVersion},
        {QStringLiteral("snapshotVersion"), kSnapshotVersion},
        {QStringLiteral("operations"), operationsValue},
        {QStringLiteral("workflowExecutorRegistered"), static_cast<bool>(currentExecutor())},
        {QStringLiteral("settingsCaseInsensitive"), true},
        {QStringLiteral("settingsLock"), QStringLiteral("QLockFile")},
        {QStringLiteral("snapshotSecretsExcluded"), true},
        {QStringLiteral("interop"),
         QJsonObject{
             {QStringLiteral("settingsJson"),
              QStringLiteral("Preserves unknown fields and matches AppSettings PascalCase case-insensitively.")},
             {QStringLiteral("settingsBackup"),
              QStringLiteral("Original settings bytes are atomically written to settings.json.bak in place.")},
             {QStringLiteral("crossImplementationLock"),
              QStringLiteral("QLockFile serializes cooperating Native writers; C# ConfigStore does not share this lock.")},
         }},
    };
}

QJsonObject dispatch(const QString& operation, const QJsonObject& request,
                     const ProgressCallback& progress, const CancelledCallback& cancelled,
                     WorkflowExecutor executor)
{
    if (operation == QStringLiteral("environment.capabilities")) {
        return operationCapabilities();
    }
    if (operation == QStringLiteral("environment.detect")) {
        return operationDetect(request);
    }
    if (operation == QStringLiteral("environment.import")) {
        return operationImport(request, progress, cancelled);
    }
    if (operation == QStringLiteral("environment.create")) {
        return operationCreate(request, progress, cancelled, std::move(executor));
    }
    if (operation == QStringLiteral("environment.edit")) {
        return operationEdit(request);
    }
    if (operation == QStringLiteral("environment.switch")) {
        return operationSwitch(request);
    }
    if (operation == QStringLiteral("environment.list")) {
        return operationList(request);
    }
    if (operation == QStringLiteral("environment.snapshot")) {
        return operationSnapshot(request, progress, cancelled);
    }
    if (operation == QStringLiteral("environment.restore")) {
        return operationRestore(request, cancelled);
    }
    if (operation == QStringLiteral("environment.component.rollback")) {
        return transitionComponentProfile(request, {}, {}, true, cancelled);
    }
    return detail::errorResponse(QStringLiteral("invalid_operation"),
                                 QStringLiteral("unsupported environment operation"));
}

} // namespace

QJsonObject commitComponentProfile(const QJsonObject& request, const QJsonObject& original,
    const QJsonObject& prepared, CancelledCallback cancelled)
{
    return transitionComponentProfile(request, original, prepared, false, cancelled);
}

QStringList operations()
{
    return kOperationNames;
}

QJsonObject capabilities()
{
    return operationCapabilities();
}

void setWorkflowExecutor(WorkflowExecutor executor)
{
    std::lock_guard lock(executorMutex());
    executorStorage() = std::move(executor);
}

void clearWorkflowExecutor()
{
    std::lock_guard lock(executorMutex());
    executorStorage() = {};
}

QJsonObject invoke(const QString& operation, const QJsonObject& request,
                   ProgressCallback progress, CancelledCallback cancelled, WorkflowExecutor executor)
{
    if (operation.trimmed().isEmpty()) {
        return detail::errorResponse(QStringLiteral("invalid_operation"),
                                     QStringLiteral("operation must not be empty"));
    }
    try {
        return withOperation(dispatch(operation, request, progress, cancelled, std::move(executor)), operation);
    } catch (const std::exception& error) {
        return withOperation(
            detail::errorResponse(QStringLiteral("internal_error"),
                                  QStringLiteral("environment control failed: %1")
                                      .arg(QString::fromUtf8(error.what()))),
            operation);
    } catch (...) {
        return withOperation(
            detail::errorResponse(QStringLiteral("internal_error"),
                                  QStringLiteral("environment control failed")),
            operation);
    }
}

QJsonObject invoke(const QJsonObject& request, ProgressCallback progress,
                   CancelledCallback cancelled)
{
    const QJsonValue operation = detail::field(request, QStringLiteral("op"));
    if (!operation.isString()) {
        return detail::errorResponse(QStringLiteral("invalid_operation"),
                                     QStringLiteral("op must be a string"));
    }
    return invoke(operation.toString(), request, std::move(progress), std::move(cancelled));
}

} // namespace cj::environment
