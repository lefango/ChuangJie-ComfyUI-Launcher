#include "config_schema.hpp"

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLockFile>
#include <QSaveFile>
#include <QUuid>

#include <cmath>
#include <limits>

namespace cj::config {
namespace {

QJsonObject error(const QString& code, const QString& message)
{
    return {{QStringLiteral("ok"), false}, {QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
}

QJsonValue property(const QJsonObject& object, const QString& name)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) return it.value();
    }
    return QJsonValue(QJsonValue::Undefined);
}

QString id()
{
    return QUuid::createUuid().toString(QUuid::Id128);
}

QJsonObject launchDefaults()
{
    return {
        {QStringLiteral("Host"), QStringLiteral("127.0.0.1")}, {QStringLiteral("Port"), 8188},
        {QStringLiteral("Device"), QStringLiteral("auto")}, {QStringLiteral("VramMode"), QStringLiteral("auto")},
        {QStringLiteral("Attention"), QStringLiteral("auto")}, {QStringLiteral("Precision"), QStringLiteral("auto")},
        {QStringLiteral("PreviewMethod"), QStringLiteral("none")}, {QStringLiteral("DisableCustomNodes"), false},
        {QStringLiteral("EnableCors"), false}, {QStringLiteral("DisableCudaMalloc"), false},
        {QStringLiteral("DisableSmartMemory"), false}, {QStringLiteral("Deterministic"), false},
        {QStringLiteral("VaePrecision"), QStringLiteral("auto")}, {QStringLiteral("UnetPrecision"), QStringLiteral("auto")},
        {QStringLiteral("ExtraModelPaths"), QStringLiteral("")}, {QStringLiteral("InputDirectory"), QStringLiteral("")},
        {QStringLiteral("OutputDirectory"), QStringLiteral("")}, {QStringLiteral("TempDirectory"), QStringLiteral("")},
        {QStringLiteral("ExtraArguments"), QJsonArray{}},
    };
}

QJsonObject profileDefaults()
{
    return {
        {QStringLiteral("Id"), id()}, {QStringLiteral("Name"), QStringLiteral("ComfyUI")},
        {QStringLiteral("RootPath"), QStringLiteral("")}, {QStringLiteral("ComfyPath"), QStringLiteral("")},
        {QStringLiteral("PythonPath"), QStringLiteral("")}, {QStringLiteral("GitPath"), QStringLiteral("git")},
        {QStringLiteral("Launch"), launchDefaults()},
    };
}

QJsonObject networkDefaults()
{
    return {
        {QStringLiteral("Mirrors"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("ProxyAddress"), QStringLiteral("")},
        {QStringLiteral("PipIndexUrl"), QStringLiteral("https://pypi.org/simple")},
        {QStringLiteral("GitMirrorPrefix"), QStringLiteral("")},
        {QStringLiteral("HuggingFaceEndpoint"), QStringLiteral("")},
    };
}

QJsonObject providerDefaults()
{
    return {
        {QStringLiteral("Id"), id()}, {QStringLiteral("Name"), QStringLiteral("新配置")},
        {QStringLiteral("ApiBase"), QStringLiteral("")}, {QStringLiteral("Model"), QStringLiteral("")},
        {QStringLiteral("ApiKey"), QStringLiteral("")}, {QStringLiteral("Timeout"), 30},
        {QStringLiteral("MaxTokens"), 2048}, {QStringLiteral("Temperature"), 0.7},
        {QStringLiteral("SystemPrompt"), QStringLiteral("")}, {QStringLiteral("Enabled"), true},
    };
}

QJsonObject aiDefaults()
{
    return {{QStringLiteral("Configs"), QJsonArray{}}, {QStringLiteral("DefaultId"), QJsonValue(QJsonValue::Null)}};
}

QJsonObject settingsDefaults()
{
    return {
        {QStringLiteral("SchemaVersion"), 1}, {QStringLiteral("Profiles"), QJsonArray{}},
        {QStringLiteral("ActiveProfileId"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("Theme"), QStringLiteral("Gold")}, {QStringLiteral("Complexity"), QStringLiteral("专业")},
        {QStringLiteral("BrowserPath"), QStringLiteral("")}, {QStringLiteral("AutoOpenBrowser"), true},
        {QStringLiteral("LaunchDestination"), QStringLiteral("canvas")}, {QStringLiteral("AutoUpdatePlugins"), true},
        {QStringLiteral("Network"), networkDefaults()}, {QStringLiteral("Ai"), aiDefaults()},
        {QStringLiteral("PreviousComponents"), QJsonObject{}}, {QStringLiteral("DependencyAuditStamps"), QJsonObject{}},
    };
}

bool integer(const QJsonValue& value)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    return std::isfinite(number) && std::trunc(number) == number
        && number >= static_cast<double>(std::numeric_limits<int>::min())
        && number <= static_cast<double>(std::numeric_limits<int>::max());
}

bool scalarMatches(const QJsonValue& value, const QJsonValue& fallback)
{
    if (fallback.isString() || fallback.isNull()) return value.isString() || value.isNull();
    if (value.isNull()) return false;
    if (fallback.isBool()) return value.isBool();
    if (fallback.isDouble()) return integer(fallback) ? integer(value) : value.isDouble();
    return false;
}

bool normalizeObject(const QJsonValue& input, const QJsonObject& defaults, QJsonObject* output);

bool normalizeValue(const QString& name, const QJsonValue& value, const QJsonValue& fallback,
                    QJsonValue* output)
{
    if (name == QStringLiteral("Profiles")) {
        if (!value.isArray()) return false;
        QJsonArray result;
        for (const QJsonValue& item : value.toArray()) {
            if (item.isNull()) { result.append(item); continue; }
            QJsonObject normalized;
            if (!normalizeObject(item, profileDefaults(), &normalized)) return false;
            result.append(normalized);
        }
        *output = result;
        return true;
    }
    if (name == QStringLiteral("Network")) {
        QJsonObject normalized;
        if (!normalizeObject(value, networkDefaults(), &normalized)) return false;
        *output = normalized;
        return true;
    }
    if (name == QStringLiteral("Ai")) {
        if (value.isNull()) { *output = aiDefaults(); return true; }
        QJsonObject normalized;
        if (!normalizeObject(value, aiDefaults(), &normalized)) return false;
        *output = normalized;
        return true;
    }
    if (name == QStringLiteral("Launch")) {
        if (value.isNull()) { *output = value; return true; }
        QJsonObject normalized;
        if (!normalizeObject(value, launchDefaults(), &normalized)) return false;
        *output = normalized;
        return true;
    }
    if (name == QStringLiteral("Configs")) {
        if (value.isNull()) { *output = QJsonArray{}; return true; }
        if (!value.isArray()) return false;
        QJsonArray result;
        for (const QJsonValue& item : value.toArray()) {
            if (item.isNull()) { result.append(item); continue; }
            QJsonObject normalized;
            if (!normalizeObject(item, providerDefaults(), &normalized)) return false;
            result.append(normalized);
        }
        *output = result;
        return true;
    }
    if (name == QStringLiteral("PreviousComponents")) {
        if (value.isNull()) { *output = value; return true; }
        if (!value.isObject()) return false;
        QJsonObject result;
        const QJsonObject source = value.toObject();
        for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
            if (it.value().isNull()) { result.insert(it.key(), it.value()); continue; }
            QJsonObject item;
            if (!normalizeObject(it.value(), profileDefaults(), &item)) return false;
            result.insert(it.key(), item);
        }
        *output = result;
        return true;
    }
    if (name == QStringLiteral("Mirrors")) {
        if (value.isNull()) { *output = value; return true; }
        if (!value.isObject()) return false;
        const QJsonObject source = value.toObject();
        for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
            if (!it.value().isString() && !it.value().isNull()) {
                return false;
            }
        }
        *output = source;
        return true;
    }
    if (name == QStringLiteral("ExtraArguments")) {
        if (value.isNull()) { *output = value; return true; }
        if (!value.isArray()) return false;
        for (const QJsonValue& item : value.toArray()) {
            if (!item.isString() && !item.isNull()) {
                return false;
            }
        }
        *output = value;
        return true;
    }
    if (name == QStringLiteral("DependencyAuditStamps")) {
        if (value.isNull()) { *output = value; return true; }
        if (!value.isObject()) return false;
        const QJsonObject source = value.toObject();
        for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
            if (!it.value().isString() && !it.value().isNull()) {
                return false;
            }
        }
        *output = source;
        return true;
    }
    if (value.isObject() || value.isArray() || !scalarMatches(value, fallback)) {
        return false;
    }
    *output = value;
    return true;
}

bool normalizeObject(const QJsonValue& input, const QJsonObject& defaults, QJsonObject* output)
{
    if (!input.isObject()) return false;
    const QJsonObject source = input.toObject();
    QJsonObject result;
    for (auto it = defaults.constBegin(); it != defaults.constEnd(); ++it) {
        QJsonValue value(QJsonValue::Undefined);
        int matchingProperties = 0;
        for (auto sourceIt = source.constBegin(); sourceIt != source.constEnd(); ++sourceIt) {
            if (sourceIt.key().compare(it.key(), Qt::CaseInsensitive) == 0) {
                value = sourceIt.value();
                ++matchingProperties;
            }
        }
        if (matchingProperties > 1) return false;
        if (value.isUndefined()) {
            result.insert(it.key(), it.value());
            continue;
        }
        QJsonValue normalized;
        if (!normalizeValue(it.key(), value, it.value(), &normalized)) return false;
        result.insert(it.key(), normalized);
    }
    *output = result;
    return true;
}

bool normalizeSettings(const QJsonObject& input, QJsonObject* output)
{
    QJsonObject normalized;
    if (!normalizeObject(input, settingsDefaults(), &normalized)) return false;
    const QJsonValue schema = normalized.value(QStringLiteral("SchemaVersion"));
    if (!integer(schema) || schema.toInt() != 1) return false;
    const QJsonValue localAi = property(input, QStringLiteral("LocalAi"));
    if (!localAi.isUndefined()) {
        int matchingProperties = 0;
        for (auto it = input.constBegin(); it != input.constEnd(); ++it) {
            if (it.key().compare(QStringLiteral("LocalAi"), Qt::CaseInsensitive) == 0) ++matchingProperties;
        }
        if (matchingProperties > 1) return false;
        normalized.insert(QStringLiteral("LocalAi"), localAi);
    }
    *output = normalized;
    return true;
}

QByteArray withoutBom(const QByteArray& bytes)
{
    if (bytes.startsWith(QByteArray::fromHex(QByteArrayLiteral("efbbbf")))) return bytes.sliced(3);
    return bytes;
}

QString revisionForBytes(const QByteArray& bytes)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString readRawRevision(const QString& path)
{
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray bytes = file.readAll();
    return file.error() == QFileDevice::NoError ? revisionForBytes(bytes) : QString{};
}

bool writeAtomic(QSaveFile& file, const QByteArray& bytes)
{
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) return false;
    return file.write(bytes) == bytes.size() && file.flush();
}

QJsonObject readRawObject(const QString& path)
{
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return {};
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(withoutBom(bytes), &parseError);
    return parseError.error == QJsonParseError::NoError && document.isObject()
        ? document.object()
        : QJsonObject{};
}

QString caseInsensitiveKey(const QJsonObject& object, const QString& wanted)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(wanted, Qt::CaseInsensitive) == 0) {
            return it.key();
        }
    }
    return {};
}

QJsonObject mergeProfileObject(const QJsonObject& existing, const QJsonObject& candidate)
{
    QJsonObject merged = existing;
    for (auto it = candidate.constBegin(); it != candidate.constEnd(); ++it) {
        if (it.key().compare(QStringLiteral("Launch"), Qt::CaseInsensitive) == 0
            && it.value().isObject()) {
            const QString existingLaunchKey = caseInsensitiveKey(existing, QStringLiteral("Launch"));
            QJsonObject launch = existingLaunchKey.isEmpty()
                ? QJsonObject{}
                : existing.value(existingLaunchKey).toObject();
            const QJsonObject candidateLaunch = it.value().toObject();
            for (auto launchIt = candidateLaunch.constBegin();
                 launchIt != candidateLaunch.constEnd(); ++launchIt) {
                const QString oldKey = caseInsensitiveKey(launch, launchIt.key());
                if (!oldKey.isEmpty()) {
                    launch.remove(oldKey);
                }
                launch.insert(launchIt.key(), launchIt.value());
            }
            const QString mergedLaunchKey = caseInsensitiveKey(merged, QStringLiteral("Launch"));
            if (!mergedLaunchKey.isEmpty()) {
                merged.remove(mergedLaunchKey);
            }
            merged.insert(QStringLiteral("Launch"), launch);
            continue;
        }
        const QString oldKey = caseInsensitiveKey(merged, it.key());
        if (!oldKey.isEmpty()) {
            merged.remove(oldKey);
        }
        merged.insert(it.key(), it.value());
    }
    return merged;
}

QJsonObject mergeSettingsForSave(const QJsonObject& existingRaw, const QJsonObject& candidate)
{
    QJsonObject merged = existingRaw.isEmpty() ? candidate : existingRaw;

    // AI settings are owned by AiSettingsStore. Re-reading the file under the
    // shared lock prevents a stale UI snapshot from deleting newer AI fields.
    for (const QString& preserved : {QStringLiteral("Ai"), QStringLiteral("LocalAi")}) {
        const QString existingKey = caseInsensitiveKey(existingRaw, preserved);
        const QString candidateKey = caseInsensitiveKey(candidate, preserved);
        if (!existingKey.isEmpty()) {
            if (!candidateKey.isEmpty()) {
                merged.remove(candidateKey);
            }
            merged.insert(existingKey, existingRaw.value(existingKey));
        } else if (!candidateKey.isEmpty()) {
            merged.insert(preserved, candidate.value(candidateKey));
        }
    }

    for (auto it = candidate.constBegin(); it != candidate.constEnd(); ++it) {
        if (it.key().compare(QStringLiteral("Ai"), Qt::CaseInsensitive) == 0
            || it.key().compare(QStringLiteral("LocalAi"), Qt::CaseInsensitive) == 0) {
            continue;
        }
        if (it.key().compare(QStringLiteral("Profiles"), Qt::CaseInsensitive) == 0
            && it.value().isArray()) {
            QHash<QString, QJsonObject> existingProfiles;
            const QString existingProfilesKey =
                caseInsensitiveKey(existingRaw, QStringLiteral("Profiles"));
            if (!existingProfilesKey.isEmpty()) {
                for (const QJsonValue& value :
                     existingRaw.value(existingProfilesKey).toArray()) {
                    const QJsonObject profile = value.toObject();
                    const QString id = caseInsensitiveKey(profile, QStringLiteral("Id"));
                    if (!id.isEmpty() && !profile.value(id).toString().isEmpty()) {
                        existingProfiles.insert(profile.value(id).toString(), profile);
                    }
                }
            }
            QJsonArray profiles;
            for (const QJsonValue& value : it.value().toArray()) {
                const QJsonObject profile = value.toObject();
                const QString id = caseInsensitiveKey(profile, QStringLiteral("Id"));
                const QString profileId = id.isEmpty() ? QString{} : profile.value(id).toString();
                profiles.append(existingProfiles.contains(profileId)
                    ? mergeProfileObject(existingProfiles.value(profileId), profile)
                    : profile);
            }
            const QString oldKey = caseInsensitiveKey(merged, it.key());
            if (!oldKey.isEmpty()) {
                merged.remove(oldKey);
            }
            merged.insert(it.key(), profiles);
            continue;
        }
        const QString oldKey = caseInsensitiveKey(merged, it.key());
        if (!oldKey.isEmpty()) {
            merged.remove(oldKey);
        }
        merged.insert(it.key(), it.value());
    }
    return merged;
}

} // namespace

QJsonObject load(const QString& path)
{
    const QFileInfo info(path);
    if (!info.isAbsolute()) return error(QStringLiteral("invalid_path"), QStringLiteral("path must be absolute"));
    if (!info.exists()) {
        return {{QStringLiteral("ok"), true}, {QStringLiteral("exists"), false},
                {QStringLiteral("settings"), settingsDefaults()},
                {QStringLiteral("revision"), QString{}}};
    }
    if (!info.isFile()) return error(QStringLiteral("io_error"), QStringLiteral("configuration target is not a file"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return error(QStringLiteral("io_error"), QStringLiteral("unable to read configuration"));
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) return error(QStringLiteral("io_error"), QStringLiteral("unable to read configuration"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(withoutBom(bytes), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return error(QStringLiteral("invalid_config"), QStringLiteral("configuration must be a valid JSON object"));
    }
    QJsonObject settings;
    if (!normalizeSettings(document.object(), &settings)) {
        return error(QStringLiteral("invalid_config"), QStringLiteral("configuration fields do not match schema version 1"));
    }
    return {{QStringLiteral("ok"), true}, {QStringLiteral("exists"), true},
            {QStringLiteral("settings"), settings},
            {QStringLiteral("revision"), revisionForBytes(bytes)}};
}

QJsonObject save(const QString& path, const QJsonObject& input)
{
    return save(path, input, {});
}

QJsonObject save(
    const QString& path,
    const QJsonObject& input,
    const QString& expectedRevision)
{
    const QFileInfo info(path);
    if (!info.isAbsolute()) return error(QStringLiteral("invalid_path"), QStringLiteral("path must be absolute"));
    QJsonObject normalized;
    if (!normalizeSettings(input, &normalized)) {
        return error(QStringLiteral("invalid_config"), QStringLiteral("configuration fields do not match schema version 1"));
    }
    if (!QDir().mkpath(info.absolutePath())) {
        return error(QStringLiteral("io_error"), QStringLiteral("unable to create configuration directory"));
    }
    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(5000)) {
        return error(QStringLiteral("busy"), QStringLiteral("configuration is currently being saved"));
    }
    const QJsonObject existingRaw = readRawObject(path);
    const QString currentRevision = readRawRevision(path);
    if (!expectedRevision.isNull() && currentRevision != expectedRevision) {
        QJsonObject conflict = error(
            QStringLiteral("settings_conflict"),
            QStringLiteral("settings changed while this snapshot was being edited"));
        conflict.insert(QStringLiteral("revision"), currentRevision);
        conflict.insert(QStringLiteral("settings"), existingRaw);
        return conflict;
    }
    const QJsonObject merged = mergeSettingsForSave(existingRaw, normalized);
    QSaveFile replacement(path);
    const QByteArray content = QJsonDocument(merged).toJson(QJsonDocument::Indented);
    if (!writeAtomic(replacement, content)) {
        replacement.cancelWriting();
        return error(QStringLiteral("io_error"), QStringLiteral("unable to write configuration"));
    }
    if (QFileInfo(path).exists()) {
        if (!QFileInfo(path).isFile()) {
            replacement.cancelWriting();
            return error(QStringLiteral("io_error"), QStringLiteral("configuration target is not a file"));
        }
        QFile original(path);
        if (!original.open(QIODevice::ReadOnly)) {
            replacement.cancelWriting();
            return error(QStringLiteral("io_error"), QStringLiteral("unable to read existing configuration"));
        }
        const QByteArray oldBytes = original.readAll();
        if (original.error() != QFileDevice::NoError) {
            replacement.cancelWriting();
            return error(QStringLiteral("io_error"), QStringLiteral("unable to read existing configuration"));
        }
        original.close();
        QSaveFile backup(path + QStringLiteral(".bak"));
        if (!writeAtomic(backup, oldBytes)) {
            backup.cancelWriting();
            replacement.cancelWriting();
            return error(QStringLiteral("backup_failed"), QStringLiteral("unable to write configuration backup"));
        }
        if (!backup.commit()) {
            replacement.cancelWriting();
            return error(QStringLiteral("backup_failed"), QStringLiteral("unable to commit configuration backup"));
        }
    }
    if (!replacement.commit()) return error(QStringLiteral("commit_failed"), QStringLiteral("unable to replace configuration"));
    const QByteArray savedBytes = QJsonDocument(merged).toJson(QJsonDocument::Indented);
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("revision"), revisionForBytes(savedBytes)}};
}

} // namespace cj::config
