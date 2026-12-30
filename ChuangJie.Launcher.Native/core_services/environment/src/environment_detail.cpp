#include "environment_detail.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <algorithm>

namespace cj::environment::detail {
namespace {

const QStringList kProfileFields{
    QStringLiteral("Id"),
    QStringLiteral("Name"),
    QStringLiteral("RootPath"),
    QStringLiteral("ComfyPath"),
    QStringLiteral("PythonPath"),
    QStringLiteral("GitPath"),
    QStringLiteral("Launch"),
    QStringLiteral("InstanceRoot"),
};

QStringList pythonCandidates(const QString& root, const QString& comfy)
{
    const QString parent = QFileInfo(comfy).absolutePath();
    QStringList result;
#if defined(Q_OS_WIN)
    const QString executable = QStringLiteral("python.exe");
    result = {
        QDir(root).filePath(QStringLiteral("python/python.exe")),
        QDir(root).filePath(QStringLiteral("python_embeded/python.exe")),
        QDir(root).filePath(QStringLiteral("python_embedded/python.exe")),
        QDir(comfy).filePath(QStringLiteral("venv/Scripts/python.exe")),
        QDir(root).filePath(QStringLiteral(".venv/Scripts/python.exe")),
        QDir(parent).filePath(QStringLiteral("python/python.exe")),
        QDir(parent).filePath(QStringLiteral("python_embeded/python.exe")),
        QDir(parent).filePath(QStringLiteral(".venv/Scripts/python.exe")),
    };
#else
    const QString executable = QStringLiteral("python");
    result = {
        QDir(root).filePath(QStringLiteral("python/bin/python")),
        QDir(root).filePath(QStringLiteral("python_embeded/bin/python")),
        QDir(root).filePath(QStringLiteral("python_embedded/bin/python")),
        QDir(comfy).filePath(QStringLiteral("venv/bin/python")),
        QDir(root).filePath(QStringLiteral(".venv/bin/python")),
        QDir(parent).filePath(QStringLiteral("python/bin/python")),
        QDir(parent).filePath(QStringLiteral("python_embeded/bin/python")),
        QDir(parent).filePath(QStringLiteral(".venv/bin/python")),
    };
#endif
    Q_UNUSED(executable)
    return result;
}

QStringList gitCandidates(const QString& root, const QString& comfy)
{
    const QString parent = QFileInfo(comfy).absolutePath();
#if defined(Q_OS_WIN)
    return {
        QDir(root).filePath(QStringLiteral("git/cmd/git.exe")),
        QDir(root).filePath(QStringLiteral("git/bin/git.exe")),
        QDir(parent).filePath(QStringLiteral("git/cmd/git.exe")),
        QDir(parent).filePath(QStringLiteral("git/bin/git.exe")),
    };
#else
    return {
        QDir(root).filePath(QStringLiteral("git/bin/git")),
        QDir(parent).filePath(QStringLiteral("git/bin/git")),
    };
#endif
}

QString findOnPath(const QString& executable)
{
    const QString pathValue = QProcessEnvironment::systemEnvironment()
                                  .value(QStringLiteral("PATH"));
    const QStringList directories = pathValue.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    for (const QString& directory : directories) {
        QString clean = directory.trimmed();
        if (clean.size() >= 2 && clean.startsWith(QLatin1Char('"'))
            && clean.endsWith(QLatin1Char('"'))) {
            clean = clean.mid(1, clean.size() - 2);
        }
        const QString candidate = QDir(clean).filePath(executable);
        if (QFileInfo(candidate).isFile()) return QDir::cleanPath(candidate);
    }
    return {};
}

QString normalizedKey(const QString& path)
{
    QString key = QDir::cleanPath(QDir::fromNativeSeparators(path));
#if defined(Q_OS_WIN)
    key = key.toLower();
#endif
    return key;
}

bool isDrawThingRoot(const QString& root, const QString& comfy)
{
    const QStringList markers{
        QDir(root).filePath(QStringLiteral(".launcher/preference.json")),
        QDir(comfy).filePath(QStringLiteral(".launcher/preference.json")),
        QDir(root).filePath(QStringLiteral("绘世启动器.exe")),
        QDir(root).filePath(QStringLiteral("launcher/绘世启动器.exe")),
    };
    for (const QString& marker : markers) {
        if (QFileInfo::exists(marker)) return true;
    }
    return false;
}

bool isPortableRoot(const QString& root, const QString& comfy)
{
    const QString parent = QFileInfo(comfy).absolutePath();
    const QStringList markers{
        QDir(root).filePath(QStringLiteral("python_embeded")),
        QDir(root).filePath(QStringLiteral("python_embedded")),
        QDir(root).filePath(QStringLiteral("python")),
        QDir(parent).filePath(QStringLiteral("python_embeded")),
        QDir(parent).filePath(QStringLiteral("python_embedded")),
    };
    for (const QString& marker : markers) {
        if (QFileInfo::exists(marker)) return true;
    }
    return false;
}

QJsonObject preferenceFile(const QString& root, const QString& comfy)
{
    const QStringList candidates{
        QDir(root).filePath(QStringLiteral(".launcher/preference.json")),
        QDir(comfy).filePath(QStringLiteral(".launcher/preference.json")),
        QDir(root).filePath(QStringLiteral("launcher/preference.json")),
    };
    for (const QString& candidate : candidates) {
        if (QFileInfo::exists(candidate)) return QJsonObject{{QStringLiteral("path"), candidate}};
    }
    return {};
}

} // namespace

QJsonObject errorResponse(const QString& code, const QString& message)
{
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    };
}

QJsonObject okResponse()
{
    return QJsonObject{{QStringLiteral("ok"), true}};
}

QJsonValue field(const QJsonObject& object, const QString& name, bool* duplicate)
{
    QJsonValue found(QJsonValue::Undefined);
    bool seen = false;
    bool repeated = false;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) != 0) continue;
        if (seen) {
            repeated = true;
            break;
        }
        found = it.value();
        seen = true;
    }
    if (duplicate != nullptr) *duplicate = repeated;
    return repeated ? QJsonValue(QJsonValue::Undefined) : found;
}

QString stringField(const QJsonObject& object, const QString& name, const QString& fallback)
{
    const QJsonValue value = field(object, name);
    return value.isString() ? value.toString() : fallback;
}

bool boolField(const QJsonObject& object, const QString& name, bool fallback)
{
    const QJsonValue value = field(object, name);
    return value.isBool() ? value.toBool() : fallback;
}

int intField(const QJsonObject& object, const QString& name, int fallback)
{
    const QJsonValue value = field(object, name);
    return value.isDouble() ? value.toInt(fallback) : fallback;
}

bool readRequiredString(const QJsonObject& object, const QString& name, QString* output,
                        QString* error, bool allowEmpty)
{
    bool duplicate = false;
    const QJsonValue value = field(object, name, &duplicate);
    if (duplicate) {
        *error = QStringLiteral("%1 appears more than once with different casing").arg(name);
        return false;
    }
    if (value.isUndefined()) {
        *error = QStringLiteral("%1 is required").arg(name);
        return false;
    }
    if (!value.isString()) {
        *error = QStringLiteral("%1 must be a string").arg(name);
        return false;
    }
    *output = value.toString();
    if (!allowEmpty && output->trimmed().isEmpty()) {
        *error = QStringLiteral("%1 must not be empty").arg(name);
        return false;
    }
    return true;
}

bool readOptionalString(const QJsonObject& object, const QString& name, QString* output,
                        QString* error)
{
    bool duplicate = false;
    const QJsonValue value = field(object, name, &duplicate);
    if (duplicate) {
        *error = QStringLiteral("%1 appears more than once with different casing").arg(name);
        return false;
    }
    if (value.isUndefined()) return true;
    if (!value.isString()) {
        *error = QStringLiteral("%1 must be a string").arg(name);
        return false;
    }
    *output = value.toString();
    return true;
}

bool readOptionalBool(const QJsonObject& object, const QString& name, bool* output,
                      QString* error)
{
    bool duplicate = false;
    const QJsonValue value = field(object, name, &duplicate);
    if (duplicate) {
        *error = QStringLiteral("%1 appears more than once with different casing").arg(name);
        return false;
    }
    if (value.isUndefined()) return true;
    if (!value.isBool()) {
        *error = QStringLiteral("%1 must be a boolean").arg(name);
        return false;
    }
    *output = value.toBool();
    return true;
}

bool readOptionalInt(const QJsonObject& object, const QString& name, int* output,
                     QString* error)
{
    bool duplicate = false;
    const QJsonValue value = field(object, name, &duplicate);
    if (duplicate) {
        *error = QStringLiteral("%1 appears more than once with different casing").arg(name);
        return false;
    }
    if (value.isUndefined()) return true;
    if (!value.isDouble()) {
        *error = QStringLiteral("%1 must be an integer").arg(name);
        return false;
    }
    const double number = value.toDouble();
    if (number != static_cast<double>(static_cast<int>(number))) {
        *error = QStringLiteral("%1 must be an integer").arg(name);
        return false;
    }
    *output = static_cast<int>(number);
    return true;
}

QString cleanAbsolutePath(const QString& path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}

bool requireAbsolutePath(const QString& path, const QString& fieldName, QString* error)
{
    if (path.trimmed().isEmpty() || !QFileInfo(path).isAbsolute()) {
        *error = QStringLiteral("%1 must be an absolute path").arg(fieldName);
        return false;
    }
    return true;
}

QString pathKey(const QString& path)
{
    if (path.trimmed().isEmpty() || !QFileInfo(path).isAbsolute()) return {};
    return normalizedKey(QFileInfo(path).absoluteFilePath());
}

bool samePath(const QString& left, const QString& right)
{
    const QString leftKey = pathKey(left);
    const QString rightKey = pathKey(right);
    return !leftKey.isEmpty() && !rightKey.isEmpty() && leftKey == rightKey;
}

QJsonObject launchDefaults()
{
    return QJsonObject{
        {QStringLiteral("Host"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("Port"), 8188},
        {QStringLiteral("Device"), QStringLiteral("auto")},
        {QStringLiteral("VramMode"), QStringLiteral("auto")},
        {QStringLiteral("Attention"), QStringLiteral("auto")},
        {QStringLiteral("Precision"), QStringLiteral("auto")},
        {QStringLiteral("PreviewMethod"), QStringLiteral("none")},
        {QStringLiteral("DisableCustomNodes"), false},
        {QStringLiteral("EnableCors"), false},
        {QStringLiteral("DisableCudaMalloc"), false},
        {QStringLiteral("DisableSmartMemory"), false},
        {QStringLiteral("Deterministic"), false},
        {QStringLiteral("VaePrecision"), QStringLiteral("auto")},
        {QStringLiteral("UnetPrecision"), QStringLiteral("auto")},
        {QStringLiteral("ExtraModelPaths"), QStringLiteral("")},
        {QStringLiteral("InputDirectory"), QStringLiteral("")},
        {QStringLiteral("OutputDirectory"), QStringLiteral("")},
        {QStringLiteral("TempDirectory"), QStringLiteral("")},
        {QStringLiteral("ExtraArguments"), QJsonArray{}},
    };
}

QJsonObject canonicalLaunch(const QJsonObject& source)
{
    const QJsonObject defaults = launchDefaults();
    static const QStringList fields{
        QStringLiteral("Host"),
        QStringLiteral("Port"),
        QStringLiteral("Device"),
        QStringLiteral("VramMode"),
        QStringLiteral("Attention"),
        QStringLiteral("Precision"),
        QStringLiteral("PreviewMethod"),
        QStringLiteral("DisableCustomNodes"),
        QStringLiteral("EnableCors"),
        QStringLiteral("DisableCudaMalloc"),
        QStringLiteral("DisableSmartMemory"),
        QStringLiteral("Deterministic"),
        QStringLiteral("VaePrecision"),
        QStringLiteral("UnetPrecision"),
        QStringLiteral("ExtraModelPaths"),
        QStringLiteral("InputDirectory"),
        QStringLiteral("OutputDirectory"),
        QStringLiteral("TempDirectory"),
        QStringLiteral("ExtraArguments"),
    };
    QJsonObject result;
    for (const QString& key : fields) {
        bool duplicate = false;
        const QJsonValue value = field(source, key, &duplicate);
        result.insert(key, duplicate || value.isUndefined() ? defaults.value(key) : value);
    }
    for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
        const bool known = std::any_of(fields.cbegin(), fields.cend(), [&it](const QString& key) {
            return it.key().compare(key, Qt::CaseInsensitive) == 0;
        });
        if (!known) result.insert(it.key(), it.value());
    }
    return result;
}

QJsonObject canonicalProfile(const QJsonObject& source)
{
    static const QStringList fields{
        QStringLiteral("Id"),
        QStringLiteral("Name"),
        QStringLiteral("RootPath"),
        QStringLiteral("ComfyPath"),
        QStringLiteral("PythonPath"),
        QStringLiteral("GitPath"),
        QStringLiteral("Launch"),
        QStringLiteral("InstanceRoot"),
    };
    const QStringList stringDefaults{
        QStringLiteral("Name"),
        QStringLiteral("RootPath"),
        QStringLiteral("ComfyPath"),
        QStringLiteral("PythonPath"),
        QStringLiteral("GitPath"),
    };
    QJsonObject result;
    for (const QString& key : fields) {
        bool duplicate = false;
        const QJsonValue value = field(source, key, &duplicate);
        if (key == QStringLiteral("Launch")) {
            result.insert(key, canonicalLaunch(duplicate || !value.isObject()
                                                   ? QJsonObject{}
                                                   : value.toObject()));
            continue;
        }
        if (key == QStringLiteral("InstanceRoot")) {
            if (!duplicate && value.isString()) result.insert(key, value);
            continue;
        }
        if (duplicate || !value.isString()) {
            if (key == QStringLiteral("Id")) {
                result.insert(key, QUuid::createUuid().toString(QUuid::Id128));
            } else if (key == QStringLiteral("GitPath")) {
                result.insert(key, QStringLiteral("git"));
            } else {
                result.insert(key, value.isString() ? value : QJsonValue(QString()));
            }
            continue;
        }
        result.insert(key, value);
    }
    if (stringField(result, QStringLiteral("Name")).isEmpty()) {
        result.insert(QStringLiteral("Name"), QStringLiteral("ComfyUI"));
    }
    if (stringField(result, QStringLiteral("GitPath")).isEmpty()) {
        result.insert(QStringLiteral("GitPath"), QStringLiteral("git"));
    }
    for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
        const bool known = std::any_of(fields.cbegin(), fields.cend(), [&it](const QString& key) {
            return it.key().compare(key, Qt::CaseInsensitive) == 0;
        });
        if (!known) result.insert(it.key(), it.value());
    }
    return result;
}

QJsonObject mergeProfile(const QJsonObject& existing, const QJsonObject& update)
{
    QJsonObject result = canonicalProfile(existing);
    for (const QString& key : kProfileFields) {
        bool duplicate = false;
        const QJsonValue value = field(update, key, &duplicate);
        if (duplicate) continue;
        if (key == QStringLiteral("Launch")) {
            if (!value.isObject()) continue;
            QJsonObject merged = canonicalLaunch(result.value(QStringLiteral("Launch")).toObject());
            const QJsonObject incoming = canonicalLaunch(value.toObject());
            for (auto it = incoming.constBegin(); it != incoming.constEnd(); ++it) {
                merged.insert(it.key(), it.value());
            }
            result.insert(key, canonicalLaunch(merged));
            continue;
        }
        if (!value.isUndefined()) result.insert(key, value);
    }
    for (auto it = update.constBegin(); it != update.constEnd(); ++it) {
        const bool known = kProfileFields.contains(it.key(), Qt::CaseInsensitive);
        if (!known) result.insert(it.key(), it.value());
    }
    return canonicalProfile(result);
}

QJsonObject detectProfile(const QJsonObject& request, QString* errorCode,
                          QString* errorMessage)
{
    QString inputPath;
    QString argumentError;
    if (!readRequiredString(request, QStringLiteral("Path"), &inputPath, &argumentError)
        || !requireAbsolutePath(inputPath, QStringLiteral("path"), &argumentError)) {
        *errorCode = QStringLiteral("invalid_path");
        *errorMessage = argumentError;
        return {};
    }

    const QString requestedRoot = cleanAbsolutePath(inputPath);
    QFileInfo supplied(requestedRoot);
    if (supplied.isFile()
        && supplied.fileName().compare(QStringLiteral("main.py"), Qt::CaseInsensitive) == 0) {
        supplied = QFileInfo(supplied.absolutePath());
    }
    if (!supplied.isDir()) {
        *errorCode = QStringLiteral("invalid_path");
        *errorMessage = QStringLiteral("environment path must be an existing directory");
        return {};
    }

    const QString root = supplied.absoluteFilePath();
    const QString directComfy = QDir(root).filePath(QStringLiteral("main.py"));
    const QString comfy = QFileInfo::exists(directComfy)
        ? root
        : QDir(root).filePath(QStringLiteral("ComfyUI"));
    if (!QFileInfo(QDir(comfy).filePath(QStringLiteral("main.py"))).isFile()) {
        *errorCode = QStringLiteral("comfy_missing");
        *errorMessage = QStringLiteral(
            "未找到 ComfyUI/main.py，请选择整合包根目录或 ComfyUI 目录。");
        return {};
    }

    QString pythonPath;
    for (const QString& candidate : pythonCandidates(root, comfy)) {
        if (QFileInfo(candidate).isFile()) {
            pythonPath = QDir::cleanPath(candidate);
            break;
        }
    }
    if (pythonPath.isEmpty()) {
#if defined(Q_OS_WIN)
        pythonPath = findOnPath(QStringLiteral("python.exe"));
#else
        pythonPath = findOnPath(QStringLiteral("python3"));
        if (pythonPath.isEmpty()) pythonPath = findOnPath(QStringLiteral("python"));
#endif
    }

    QString gitPath;
    for (const QString& candidate : gitCandidates(root, comfy)) {
        if (QFileInfo(candidate).isFile()) {
            gitPath = QDir::cleanPath(candidate);
            break;
        }
    }
    if (gitPath.isEmpty()) {
#if defined(Q_OS_WIN)
        gitPath = findOnPath(QStringLiteral("git.exe"));
#else
        gitPath = findOnPath(QStringLiteral("git"));
#endif
    }
    if (gitPath.isEmpty()) gitPath = QStringLiteral("git");

    QString name = QFileInfo(root).fileName();
    if (name.isEmpty()) name = root;
    QJsonObject profile{
        {QStringLiteral("Id"), QUuid::createUuid().toString(QUuid::Id128)},
        {QStringLiteral("Name"), name},
        {QStringLiteral("RootPath"), root},
        {QStringLiteral("ComfyPath"), QDir::cleanPath(comfy)},
        {QStringLiteral("PythonPath"), pythonPath},
        {QStringLiteral("GitPath"), gitPath},
        {QStringLiteral("Launch"), launchDefaults()},
    };

    QString kind = QStringLiteral("manual");
    if (isDrawThingRoot(root, comfy)) kind = QStringLiteral("drawthing");
    else if (isPortableRoot(root, comfy)) kind = QStringLiteral("portable");

    QJsonArray warnings;
    if (pythonPath.isEmpty()) {
        warnings.append(QStringLiteral("未找到环境内的 Python 解释器，需由组件代理安装或补选。"));
    }
    if (gitPath == QStringLiteral("git")) {
        warnings.append(QStringLiteral("未找到环境内的 Git，将使用 PATH 中的 git。"));
    }
    const QJsonObject preference = preferenceFile(root, comfy);

    QJsonObject result{
        {QStringLiteral("ok"), true},
        {QStringLiteral("readOnly"), true},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("profile"), canonicalProfile(profile)},
        {QStringLiteral("preferencePath"),
         preference.value(QStringLiteral("path")).toString()},
        {QStringLiteral("warnings"), warnings},
    };
    if (stringField(request, QStringLiteral("Name")).trimmed().isEmpty()) return result;
    QJsonObject customized = profile;
    customized.insert(QStringLiteral("Name"), stringField(request, QStringLiteral("Name")));
    result.insert(QStringLiteral("profile"), canonicalProfile(customized));
    return result;
}

QJsonObject importDrawThingPreference(const QString& rootPath, const QString& comfyPath,
                                      QJsonObject* profile, bool* imported,
                                      QString* errorCode, QString* errorMessage)
{
    *imported = false;
    const QJsonObject preference = preferenceFile(rootPath, comfyPath);
    const QString path = preference.value(QStringLiteral("path")).toString();
    if (path.isEmpty()) {
        return QJsonObject{{QStringLiteral("ok"), true},
                           {QStringLiteral("exists"), false},
                           {QStringLiteral("path"), QString()}};
    }

    QJsonObject document;
    bool exists = false;
    if (!readObjectFile(path, &document, &exists, errorCode, errorMessage) || !exists) {
        if (errorCode->isEmpty()) *errorCode = QStringLiteral("invalid_config");
        if (errorMessage->isEmpty()) *errorMessage = QStringLiteral("unable to read preference.json");
        return {};
    }
    const QJsonValue argsValue = field(document, QStringLiteral("args"));
    if (!argsValue.isObject()) {
        *errorCode = QStringLiteral("invalid_config");
        *errorMessage = QStringLiteral("绘世配置缺少 args 对象");
        return {};
    }
    const QJsonObject args = argsValue.toObject();

    QJsonObject launch;
    const QJsonValue currentLaunch = field(*profile, QStringLiteral("Launch"));
    if (currentLaunch.isObject()) launch = currentLaunch.toObject();
    launch = canonicalLaunch(launch);
    const auto flag = [&args](const QString& key) {
        const QJsonValue value = field(args, key);
        return value.isBool() && value.toBool();
    };
    const auto text = [&args](const QString& key, const QString& fallback) {
        const QJsonValue value = field(args, key);
        return value.isString() ? value.toString() : fallback;
    };

    const QString host = text(QStringLiteral("server_name"), QString());
    if (!host.isEmpty()) launch.insert(QStringLiteral("Host"), host);
    else if (flag(QStringLiteral("listen"))) launch.insert(QStringLiteral("Host"),
                                                            QStringLiteral("0.0.0.0"));
    int port = intField(launch, QStringLiteral("Port"), 8188);
    if (!readOptionalInt(args, QStringLiteral("port"), &port, errorMessage)) {
        *errorCode = QStringLiteral("invalid_config");
        return {};
    }
    if (port >= 1 && port <= 65535) launch.insert(QStringLiteral("Port"), port);
    for (const QString& mode : {QStringLiteral("highvram"), QStringLiteral("normalvram"),
                                QStringLiteral("lowvram"), QStringLiteral("novram")}) {
        if (flag(mode)) launch.insert(QStringLiteral("VramMode"), mode);
    }
    if (flag(QStringLiteral("cpu"))) launch.insert(QStringLiteral("Device"), QStringLiteral("cpu"));
    if (flag(QStringLiteral("force_fp32"))) {
        launch.insert(QStringLiteral("Precision"), QStringLiteral("fp32"));
    } else if (flag(QStringLiteral("force_fp16"))) {
        launch.insert(QStringLiteral("Precision"), QStringLiteral("fp16"));
    }
    if (flag(QStringLiteral("disable_xformers"))) {
        launch.insert(QStringLiteral("Attention"), QStringLiteral("disable-xformers"));
    }
    if (flag(QStringLiteral("use_pytorch_cross_attention"))) {
        launch.insert(QStringLiteral("Attention"), QStringLiteral("pytorch"));
    }
    launch.insert(QStringLiteral("DisableCustomNodes"),
                  flag(QStringLiteral("disable_all_custom_nodes")));
    launch.insert(QStringLiteral("DisableCudaMalloc"),
                  flag(QStringLiteral("disable_cuda_malloc")));
    if (!flag(QStringLiteral("disable_cuda_malloc"))
        && field(launch, QStringLiteral("DisableCudaMalloc")).isBool()) {
        launch.insert(QStringLiteral("DisableCudaMalloc"), false);
    }
    const QString preview = text(QStringLiteral("preview_method"), QString());
    if (preview == QStringLiteral("none") || preview == QStringLiteral("auto")
        || preview == QStringLiteral("latent2rgb") || preview == QStringLiteral("taesd")) {
        launch.insert(QStringLiteral("PreviewMethod"), preview);
    }

    profile->insert(QStringLiteral("Launch"), launch);
    *profile = canonicalProfile(*profile);
    *imported = true;
    return QJsonObject{
        {QStringLiteral("ok"), true},
        {QStringLiteral("exists"), true},
        {QStringLiteral("path"), path},
        {QStringLiteral("sourceModified"), false},
        {QStringLiteral("imported"), true},
        {QStringLiteral("note"),
         QStringLiteral("已只读导入绘世兼容的启动设置；代理、未知参数及补丁未自动导入。")},
    };
}

QJsonArray profileArray(const QJsonObject& settings)
{
    const QJsonValue value = field(settings, QStringLiteral("Profiles"));
    return value.isArray() ? value.toArray() : QJsonArray{};
}

int findProfileIndex(const QJsonObject& settings, const QString& profileId)
{
    const QJsonArray profiles = profileArray(settings);
    for (qsizetype index = 0; index < profiles.size(); ++index) {
        if (!profiles.at(index).isObject()) continue;
        if (stringField(profiles.at(index).toObject(), QStringLiteral("Id")) == profileId) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

QJsonObject findProfile(const QJsonObject& settings, const QString& profileId)
{
    const int index = findProfileIndex(settings, profileId);
    return index < 0 ? QJsonObject{} : profileArray(settings).at(index).toObject();
}

int nextAvailablePort(const QJsonObject& settings, const QString& exceptProfileId)
{
    QSet<int> used;
    for (const QJsonValue& value : profileArray(settings)) {
        if (!value.isObject()) continue;
        const QJsonObject profile = value.toObject();
        if (!exceptProfileId.isEmpty()
            && stringField(profile, QStringLiteral("Id")) == exceptProfileId) {
            continue;
        }
        const QJsonValue launchValue = field(profile, QStringLiteral("Launch"));
        const int port = launchValue.isObject()
            ? intField(launchValue.toObject(), QStringLiteral("Port"), 0)
            : 0;
        if (port >= 1 && port <= 65535) used.insert(port);
    }
    for (int port = 8188; port <= 65535; ++port) {
        if (!used.contains(port)) return port;
    }
    return 0;
}

void ensureUniquePort(QJsonObject* profile, const QJsonObject& settings,
                      const QString& exceptProfileId, bool* adjusted)
{
    if (adjusted != nullptr) *adjusted = false;
    QJsonObject launch;
    const QJsonValue launchValue = field(*profile, QStringLiteral("Launch"));
    if (launchValue.isObject()) launch = canonicalLaunch(launchValue.toObject());
    else launch = launchDefaults();
    int port = intField(launch, QStringLiteral("Port"), 0);
    bool conflict = false;
    for (const QJsonValue& value : profileArray(settings)) {
        if (!value.isObject()) continue;
        const QJsonObject existing = value.toObject();
        if (!exceptProfileId.isEmpty()
            && stringField(existing, QStringLiteral("Id")) == exceptProfileId) {
            continue;
        }
        const QJsonValue existingLaunch = field(existing, QStringLiteral("Launch"));
        if (existingLaunch.isObject()
            && intField(existingLaunch.toObject(), QStringLiteral("Port"), 0) == port) {
            conflict = true;
            break;
        }
    }
    if (port < 1 || port > 65535 || conflict) {
        port = nextAvailablePort(settings, exceptProfileId);
        if (port <= 0) {
            launch.insert(QStringLiteral("Port"), 0);
        } else {
            launch.insert(QStringLiteral("Port"), port);
            if (adjusted != nullptr) *adjusted = true;
        }
    }
    profile->insert(QStringLiteral("Launch"), launch);
}

bool readObjectFile(const QString& path, QJsonObject* object, bool* exists,
                    QString* errorCode, QString* errorMessage)
{
    *exists = false;
    const QFileInfo info(path);
    if (!info.isAbsolute()) {
        *errorCode = QStringLiteral("invalid_path");
        *errorMessage = QStringLiteral("file path must be absolute");
        return false;
    }
    if (!info.exists()) return true;
    if (!info.isFile()) {
        *errorCode = QStringLiteral("io_error");
        *errorMessage = QStringLiteral("JSON target is not a file: %1").arg(path);
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *errorCode = QStringLiteral("io_error");
        *errorMessage = QStringLiteral("unable to read JSON file: %1").arg(path);
        return false;
    }
    QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        *errorCode = QStringLiteral("io_error");
        *errorMessage = QStringLiteral("unable to read JSON file: %1").arg(path);
        return false;
    }
    if (bytes.startsWith("\xEF\xBB\xBF")) bytes.remove(0, 3);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        *errorCode = QStringLiteral("invalid_config");
        *errorMessage = QStringLiteral("file is not a valid JSON object: %1").arg(path);
        return false;
    }
    *object = document.object();
    *exists = true;
    return true;
}

bool writeJsonAtomic(const QString& path, const QJsonObject& object,
                     QString* errorCode, QString* errorMessage)
{
    const QFileInfo info(path);
    if (!info.isAbsolute()) {
        *errorCode = QStringLiteral("invalid_path");
        *errorMessage = QStringLiteral("file path must be absolute");
        return false;
    }
    if (!QDir().mkpath(info.absolutePath())) {
        *errorCode = QStringLiteral("io_error");
        *errorMessage = QStringLiteral("unable to create output directory: %1")
                            .arg(info.absolutePath());
        return false;
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        *errorCode = QStringLiteral("io_error");
        *errorMessage = QStringLiteral("unable to open JSON output: %1").arg(path);
        return false;
    }
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size() || !file.flush()) {
        file.cancelWriting();
        *errorCode = QStringLiteral("io_error");
        *errorMessage = QStringLiteral("unable to write JSON output: %1").arg(path);
        return false;
    }
    if (!file.commit()) {
        *errorCode = QStringLiteral("commit_failed");
        *errorMessage = QStringLiteral("unable to replace JSON output: %1").arg(path);
        return false;
    }
    return true;
}

} // namespace cj::environment::detail
