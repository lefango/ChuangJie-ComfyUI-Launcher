#include "launch_internal.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace cj::launch_control::detail {
namespace {

const QString kModsFolderName = QStringLiteral("mods");
const QString kModsConfigFileName = QStringLiteral("chuangjie_extra_model_paths.yaml");
const QString kModsConfigSection = QStringLiteral("chuangjie_mods");
const QString kExtraModelPathsFlag = QStringLiteral("--extra-model-paths-config");
const QString kMaterialImagePackName = QStringLiteral("ChuangJie-ChuangJie-Material-Image");
const QString kMaterialImagePackActual = QStringLiteral("ComfyUI-ChuangJie-Material-Image");

const QStringList kModFolders{
    QStringLiteral("checkpoints"),
    QStringLiteral("diffusion_models"),
    QStringLiteral("loras"),
    QStringLiteral("vae"),
    QStringLiteral("text_encoders"),
    QStringLiteral("clip"),
    QStringLiteral("controlnet"),
    QStringLiteral("upscale_models"),
    QStringLiteral("latent_upscale_models"),
    QStringLiteral("embeddings"),
    QStringLiteral("clip_vision"),
};

struct LaunchOptions {
    QString host = QStringLiteral("127.0.0.1");
    int port = 8188;
    QString device = QStringLiteral("auto");
    QString vramMode = QStringLiteral("auto");
    QString attention = QStringLiteral("auto");
    QString precision = QStringLiteral("auto");
    QString previewMethod = QStringLiteral("none");
    bool disableCustomNodes = false;
    bool enableCors = false;
    bool disableCudaMalloc = false;
    bool disableSmartMemory = false;
    bool deterministic = false;
    QString vaePrecision = QStringLiteral("auto");
    QString unetPrecision = QStringLiteral("auto");
    QString extraModelPaths;
    QString inputDirectory;
    QString outputDirectory;
    QString tempDirectory;
    QStringList extraArguments;
};

struct ParsedProfile {
    QString id;
    QString name = QStringLiteral("ComfyUI");
    QString rootPath;
    QString comfyPath;
    QString pythonPath;
    QString gitPath = QStringLiteral("git");
    LaunchOptions launch;
    QJsonObject source;
};

struct NetworkValues {
    QString proxyAddress;
    QString huggingFaceEndpoint;
    QJsonObject mirrors;
    bool mirrorsConfigured = false;
};

QJsonObject canonicalLaunch(const LaunchOptions& launch)
{
    QJsonArray extra;
    for (const QString& item : launch.extraArguments) extra.append(item);
    return QJsonObject{
        {QStringLiteral("Host"), launch.host},
        {QStringLiteral("Port"), launch.port},
        {QStringLiteral("Device"), launch.device},
        {QStringLiteral("VramMode"), launch.vramMode},
        {QStringLiteral("Attention"), launch.attention},
        {QStringLiteral("Precision"), launch.precision},
        {QStringLiteral("PreviewMethod"), launch.previewMethod},
        {QStringLiteral("DisableCustomNodes"), launch.disableCustomNodes},
        {QStringLiteral("EnableCors"), launch.enableCors},
        {QStringLiteral("DisableCudaMalloc"), launch.disableCudaMalloc},
        {QStringLiteral("DisableSmartMemory"), launch.disableSmartMemory},
        {QStringLiteral("Deterministic"), launch.deterministic},
        {QStringLiteral("VaePrecision"), launch.vaePrecision},
        {QStringLiteral("UnetPrecision"), launch.unetPrecision},
        {QStringLiteral("ExtraModelPaths"), launch.extraModelPaths},
        {QStringLiteral("InputDirectory"), launch.inputDirectory},
        {QStringLiteral("OutputDirectory"), launch.outputDirectory},
        {QStringLiteral("TempDirectory"), launch.tempDirectory},
        {QStringLiteral("ExtraArguments"), extra},
    };
}

QJsonObject canonicalProfile(const ParsedProfile& profile)
{
    return QJsonObject{
        {QStringLiteral("Id"), profile.id},
        {QStringLiteral("Name"), profile.name},
        {QStringLiteral("RootPath"), profile.rootPath},
        {QStringLiteral("ComfyPath"), profile.comfyPath},
        {QStringLiteral("PythonPath"), profile.pythonPath},
        {QStringLiteral("GitPath"), profile.gitPath},
        {QStringLiteral("Launch"), canonicalLaunch(profile.launch)},
    };
}

bool readRequiredString(const QJsonObject& object, const QString& name, QString* output, QString* error,
                        bool allowEmpty = true)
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

bool parseLaunchOptions(const QJsonObject& profileObject, LaunchOptions* launch, QString* error)
{
    bool duplicate = false;
    const QJsonValue launchValue = field(profileObject, QStringLiteral("Launch"), &duplicate);
    if (duplicate) {
        *error = QStringLiteral("profile has duplicate Launch properties");
        return false;
    }
    if (!launchValue.isUndefined() && !launchValue.isNull() && !launchValue.isObject()) {
        *error = QStringLiteral("profile.Launch must be an object");
        return false;
    }
    const QJsonObject source = launchValue.isObject() ? launchValue.toObject() : QJsonObject{};

    const auto readStringOption = [&source, error](const QString& name, QString* target) {
        bool duplicateName = false;
        const QJsonValue value = field(source, name, &duplicateName);
        if (duplicateName) {
            *error = QStringLiteral("Launch has duplicate %1 properties").arg(name);
            return false;
        }
        if (value.isUndefined()) return true;
        if (!value.isString()) {
            *error = QStringLiteral("Launch.%1 must be a string").arg(name);
            return false;
        }
        *target = value.toString();
        return true;
    };
    const auto readBoolOption = [&source, error](const QString& name, bool* target) {
        bool duplicateName = false;
        const QJsonValue value = field(source, name, &duplicateName);
        if (duplicateName) {
            *error = QStringLiteral("Launch has duplicate %1 properties").arg(name);
            return false;
        }
        if (value.isUndefined()) return true;
        if (!value.isBool()) {
            *error = QStringLiteral("Launch.%1 must be a boolean").arg(name);
            return false;
        }
        *target = value.toBool();
        return true;
    };

    if (!readStringOption(QStringLiteral("Host"), &launch->host)
        || !readStringOption(QStringLiteral("Device"), &launch->device)
        || !readStringOption(QStringLiteral("VramMode"), &launch->vramMode)
        || !readStringOption(QStringLiteral("Attention"), &launch->attention)
        || !readStringOption(QStringLiteral("Precision"), &launch->precision)
        || !readStringOption(QStringLiteral("PreviewMethod"), &launch->previewMethod)
        || !readStringOption(QStringLiteral("VaePrecision"), &launch->vaePrecision)
        || !readStringOption(QStringLiteral("UnetPrecision"), &launch->unetPrecision)
        || !readStringOption(QStringLiteral("ExtraModelPaths"), &launch->extraModelPaths)
        || !readStringOption(QStringLiteral("InputDirectory"), &launch->inputDirectory)
        || !readStringOption(QStringLiteral("OutputDirectory"), &launch->outputDirectory)
        || !readStringOption(QStringLiteral("TempDirectory"), &launch->tempDirectory)
        || !readBoolOption(QStringLiteral("DisableCustomNodes"), &launch->disableCustomNodes)
        || !readBoolOption(QStringLiteral("EnableCors"), &launch->enableCors)
        || !readBoolOption(QStringLiteral("DisableCudaMalloc"), &launch->disableCudaMalloc)
        || !readBoolOption(QStringLiteral("DisableSmartMemory"), &launch->disableSmartMemory)
        || !readBoolOption(QStringLiteral("Deterministic"), &launch->deterministic)) {
        return false;
    }

    bool portDuplicate = false;
    const QJsonValue portValue = field(source, QStringLiteral("Port"), &portDuplicate);
    if (portDuplicate) {
        *error = QStringLiteral("Launch has duplicate Port properties");
        return false;
    }
    if (!portValue.isUndefined()) {
        if (!portValue.isDouble()) {
            *error = QStringLiteral("Launch.Port must be an integer");
            return false;
        }
        const double number = portValue.toDouble();
        if (number != static_cast<double>(static_cast<int>(number)) || number < 1 || number > 65535) {
            *error = QStringLiteral("Launch.Port must be in 1-65535");
            return false;
        }
        launch->port = static_cast<int>(number);
    }

    bool argsDuplicate = false;
    const QJsonValue argsValue = field(source, QStringLiteral("ExtraArguments"), &argsDuplicate);
    if (argsDuplicate) {
        *error = QStringLiteral("Launch has duplicate ExtraArguments properties");
        return false;
    }
    if (!argsValue.isUndefined() && !argsValue.isNull()) {
        if (!argsValue.isArray()) {
            *error = QStringLiteral("Launch.ExtraArguments must be an array of strings");
            return false;
        }
        launch->extraArguments.clear();
        for (const QJsonValue& value : argsValue.toArray()) {
            if (!value.isString()) {
                *error = QStringLiteral("Launch.ExtraArguments must contain only strings");
                return false;
            }
            launch->extraArguments.append(value.toString());
        }
    }

    QHostAddress address;
    if (!address.setAddress(launch->host)) {
        *error = QStringLiteral("Launch.Host must be a valid IPv4 or IPv6 address");
        return false;
    }
    if (launch->port < 1 || launch->port > 65535) {
        *error = QStringLiteral("Launch.Port must be in 1-65535");
        return false;
    }
    return true;
}

bool parseProfile(const QJsonObject& source, ParsedProfile* profile, QString* error)
{
    profile->source = source;
    if (!readRequiredString(source, QStringLiteral("Id"), &profile->id, error))
        return false;
    if (!readRequiredString(source, QStringLiteral("Name"), &profile->name, error))
        return false;
    if (!readRequiredString(source, QStringLiteral("RootPath"), &profile->rootPath, error))
        return false;
    if (!readRequiredString(source, QStringLiteral("ComfyPath"), &profile->comfyPath, error))
        return false;
    if (!readRequiredString(source, QStringLiteral("PythonPath"), &profile->pythonPath, error))
        return false;
    if (!readRequiredString(source, QStringLiteral("GitPath"), &profile->gitPath, error))
        return false;
    if (!parseLaunchOptions(source, &profile->launch, error))
        return false;
    if (!profile->comfyPath.isEmpty() && !QFileInfo(profile->comfyPath).isAbsolute()) {
        *error = QStringLiteral("profile.ComfyPath must be absolute");
        return false;
    }
    if (!profile->pythonPath.isEmpty() && !QFileInfo(profile->pythonPath).isAbsolute()) {
        *error = QStringLiteral("profile.PythonPath must be absolute");
        return false;
    }
    return true;
}

bool parseNetwork(const QJsonObject& request, NetworkValues* network, QString* error)
{
    bool duplicate = false;
    const QJsonValue networkValue = field(request, QStringLiteral("Network"), &duplicate);
    if (duplicate) {
        *error = QStringLiteral("Network appears more than once with different casing");
        return false;
    }
    if (networkValue.isUndefined() || networkValue.isNull()) return true;
    if (!networkValue.isObject()) {
        *error = QStringLiteral("network must be an object");
        return false;
    }
    const QJsonObject source = networkValue.toObject();
    if (!readOptionalString(source, QStringLiteral("ProxyAddress"), &network->proxyAddress, error)
        || !readOptionalString(source, QStringLiteral("HuggingFaceEndpoint"), &network->huggingFaceEndpoint, error)) {
        return false;
    }
    bool mirrorsDuplicate = false;
    const QJsonValue mirrorsValue = field(source, QStringLiteral("Mirrors"), &mirrorsDuplicate);
    if (mirrorsDuplicate) {
        *error = QStringLiteral("Network has duplicate Mirrors properties");
        return false;
    }
    if (!mirrorsValue.isUndefined() && !mirrorsValue.isNull()) {
        if (!mirrorsValue.isObject()) {
            *error = QStringLiteral("Network.Mirrors must be an object or null");
            return false;
        }
        network->mirrorsConfigured = true;
        network->mirrors = mirrorsValue.toObject();
        for (auto it = network->mirrors.cbegin(); it != network->mirrors.cend(); ++it) {
            if (!it.value().isString() && !it.value().isNull()) {
                *error = QStringLiteral("Network.Mirrors values must be strings or null");
                return false;
            }
        }
    }
    return true;
}

QString quotedYamlPath(const QString& path)
{
    QString normalized = QDir::cleanPath(QDir::fromNativeSeparators(path));
    normalized.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QStringLiteral("\"%1\"").arg(normalized);
}

QString buildModsConfig(const QString& modsRoot, const QString& bundledNodes)
{
    QString content;
    content += QStringLiteral("# Generated by ChuangJie ComfyUI Launcher. Do not edit; this file is refreshed on launcher start.\n");
    content += QStringLiteral("# Add custom model paths in your own ComfyUI extra_model_paths.yaml instead.\n");
    content += kModsConfigSection + QStringLiteral(":\n");
    content += QStringLiteral("  base_path: ") + quotedYamlPath(modsRoot) + QLatin1Char('\n');
    for (const QString& folder : kModFolders) {
        content += QStringLiteral("  ") + folder + QStringLiteral(": ") + folder + QLatin1Char('\n');
    }
    if (!bundledNodes.isEmpty()) {
        content += QStringLiteral("chuangjie_launcher_nodes:\n");
        content += QStringLiteral("  custom_nodes: ") + quotedYamlPath(bundledNodes) + QLatin1Char('\n');
    }
    return content;
}

bool samePathText(const QString& left, const QString& right)
{
    return paths::samePath(left, right);
}

bool hasConfigArgument(const QStringList& arguments, const QString& configPath)
{
    for (qsizetype index = 0; index < arguments.size(); ++index) {
        if (arguments.at(index) != kExtraModelPathsFlag) continue;
        for (qsizetype value = index + 1; value < arguments.size()
             && !arguments.at(value).startsWith(QLatin1Char('-')); ++value) {
            if (samePathText(arguments.at(value), configPath)) return true;
        }
    }
    return false;
}

QStringList removeOutputDirectoryArguments(const QStringList& input)
{
    QStringList result;
    result.reserve(input.size());
    for (qsizetype index = 0; index < input.size(); ++index) {
        const QString& argument = input.at(index);
        if (argument == QStringLiteral("--output-directory")) {
            if (index + 1 < input.size()) ++index;
            continue;
        }
        if (argument.startsWith(QStringLiteral("--output-directory="))) continue;
        result.append(argument);
    }
    return result;
}

QStringList buildArguments(const LaunchOptions& launch)
{
    QStringList arguments{
        QStringLiteral("-u"),
        QStringLiteral("main.py"),
        QStringLiteral("--disable-auto-launch"),
        QStringLiteral("--listen"),
        launch.host,
        QStringLiteral("--port"),
        QString::number(launch.port),
    };
    if (launch.device == QStringLiteral("cpu")) arguments.append(QStringLiteral("--cpu"));
    else if (launch.device == QStringLiteral("directml")) arguments.append(QStringLiteral("--directml"));
    else if (launch.device.startsWith(QStringLiteral("cuda:"))) {
        arguments.append(QStringLiteral("--cuda-device"));
        arguments.append(launch.device.mid(5));
    }
    if (launch.vramMode == QStringLiteral("highvram") || launch.vramMode == QStringLiteral("normalvram")
        || launch.vramMode == QStringLiteral("lowvram") || launch.vramMode == QStringLiteral("novram")) {
        arguments.append(QStringLiteral("--") + launch.vramMode);
    }
    if (launch.attention == QStringLiteral("pytorch")) arguments.append(QStringLiteral("--use-pytorch-cross-attention"));
    else if (launch.attention == QStringLiteral("split")) arguments.append(QStringLiteral("--use-split-cross-attention"));
    else if (launch.attention == QStringLiteral("quad")) arguments.append(QStringLiteral("--use-quad-cross-attention"));
    else if (launch.attention == QStringLiteral("sage")) arguments.append(QStringLiteral("--use-sage-attention"));
    else if (launch.attention == QStringLiteral("flash")) arguments.append(QStringLiteral("--use-flash-attention"));
    else if (launch.attention == QStringLiteral("disable-xformers")) arguments.append(QStringLiteral("--disable-xformers"));
    if (launch.precision == QStringLiteral("fp32") || launch.precision == QStringLiteral("fp16")) {
        arguments.append(QStringLiteral("--force-") + launch.precision);
    }
    if (launch.previewMethod == QStringLiteral("none") || launch.previewMethod == QStringLiteral("auto")
        || launch.previewMethod == QStringLiteral("latent2rgb") || launch.previewMethod == QStringLiteral("taesd")) {
        arguments.append(QStringLiteral("--preview-method"));
        arguments.append(launch.previewMethod);
    }
    if (launch.disableCustomNodes) arguments.append(QStringLiteral("--disable-all-custom-nodes"));
    if (launch.enableCors) arguments.append(QStringLiteral("--enable-cors-header"));
    if (launch.disableCudaMalloc) arguments.append(QStringLiteral("--disable-cuda-malloc"));
    if (launch.disableSmartMemory) arguments.append(QStringLiteral("--disable-smart-memory"));
    if (launch.deterministic) arguments.append(QStringLiteral("--deterministic"));
    if (launch.vaePrecision == QStringLiteral("fp16") || launch.vaePrecision == QStringLiteral("fp32")
        || launch.vaePrecision == QStringLiteral("bf16")) {
        arguments.append(QStringLiteral("--") + launch.vaePrecision + QStringLiteral("-vae"));
    }
    if (launch.unetPrecision == QStringLiteral("fp16") || launch.unetPrecision == QStringLiteral("fp32")
        || launch.unetPrecision == QStringLiteral("bf16") || launch.unetPrecision == QStringLiteral("fp8_e4m3fn")
        || launch.unetPrecision == QStringLiteral("fp8_e5m2")) {
        arguments.append(QStringLiteral("--") + launch.unetPrecision + QStringLiteral("-unet"));
    }
    const QList<std::pair<QString, QString>> paths{
        {QStringLiteral("--extra-model-paths-config"), launch.extraModelPaths},
        {QStringLiteral("--input-directory"), launch.inputDirectory},
        {QStringLiteral("--output-directory"), launch.outputDirectory},
        {QStringLiteral("--temp-directory"), launch.tempDirectory},
    };
    for (const auto& [flag, value] : paths) {
        if (!value.trimmed().isEmpty()) {
            arguments.append(flag);
            arguments.append(value);
        }
    }
    arguments.append(launch.extraArguments);
    return arguments;
}

bool writeGeneratedFile(const QString& path, const QString& content, QString* error)
{
    QFileInfo info(path);
    if (info.exists() && !info.isFile()) {
        *error = QStringLiteral("generated configuration target is not a file: %1").arg(path);
        return false;
    }
    if (!QDir().mkpath(info.absolutePath())) {
        *error = QStringLiteral("unable to create directory for %1").arg(path);
        return false;
    }
    if (info.exists()) {
        QFile existing(path);
        if (!existing.open(QIODevice::ReadOnly)) {
            *error = QStringLiteral("unable to read generated configuration: %1").arg(path);
            return false;
        }
        if (QString::fromUtf8(existing.readAll()) == content) return true;
    }
    QSaveFile output(path);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("unable to open generated configuration: %1").arg(path);
        return false;
    }
    const QByteArray bytes = content.toUtf8();
    if (output.write(bytes) != bytes.size() || !output.flush() || !output.commit()) {
        output.cancelWriting();
        *error = QStringLiteral("unable to commit generated configuration: %1").arg(path);
        return false;
    }
    return true;
}

bool prepareDirectory(const QString& path, QString* error)
{
    QFileInfo info(path);
    if (info.exists() && !info.isDir()) {
        *error = QStringLiteral("managed path is occupied by a file: %1").arg(path);
        return false;
    }
    if (!QDir().mkpath(path)) {
        *error = QStringLiteral("unable to create managed directory: %1").arg(path);
        return false;
    }
    return true;
}

bool absoluteOrEmpty(const QString& path, const QString& fieldName, QString* error)
{
    if (!path.isEmpty() && !QFileInfo(path).isAbsolute()) {
        *error = QStringLiteral("%1 must be absolute").arg(fieldName);
        return false;
    }
    return true;
}

bool hasPrivateHuggingFaceToken(const QJsonObject& requestEnvironment)
{
    const QStringList names{
        QStringLiteral("HF_TOKEN"),
        QStringLiteral("HUGGING_FACE_HUB_TOKEN"),
        QStringLiteral("HUGGINGFACE_TOKEN"),
    };
    const QProcessEnvironment inherited = QProcessEnvironment::systemEnvironment();
    for (const QString& name : names) {
        if (!inherited.value(name).isEmpty()) return true;
        const QJsonValue value = field(requestEnvironment, name);
        if (value.isString() && !value.toString().isEmpty()) return true;
    }
    return false;
}

QString resolveMirrorHub(const NetworkValues& network)
{
    if (!network.mirrorsConfigured) return {};
    const QJsonValue mirror = field(network.mirrors, QStringLiteral("models"));
    if (!mirror.isString()) return {};
    const QString choice = mirror.toString().trimmed();
    if (choice.isEmpty() || choice == QStringLiteral("auto")) return {};
    if (choice == QStringLiteral("official")) return QStringLiteral("https://huggingface.co");
    if (choice == QStringLiteral("hf") || choice == QStringLiteral("mirror")) return QStringLiteral("https://hf-mirror.com");
    const QUrl url(choice);
    if (url.isValid() && url.scheme() == QStringLiteral("https") && !url.host().isEmpty()) {
        return choice.endsWith(QLatin1Char('/')) ? choice.left(choice.size() - 1) : choice;
    }
    return {};
}

bool readJsonObjectFile(const QString& path, QJsonObject* object, QJsonObject* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = errorResponse(QStringLiteral("io_error"), QStringLiteral("unable to read settings file"));
        return false;
    }
    QByteArray bytes = file.readAll();
    if (bytes.startsWith("\xEF\xBB\xBF")) bytes.remove(0, 3);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        *error = errorResponse(QStringLiteral("invalid_config"), QStringLiteral("settings file is not valid JSON"));
        return false;
    }
    *object = document.object();
    return true;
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

bool readString(const QJsonObject& object, const QString& name, QString* output,
                bool required, QString* error)
{
    bool duplicate = false;
    const QJsonValue value = field(object, name, &duplicate);
    if (duplicate) {
        if (error != nullptr) *error = QStringLiteral("%1 appears more than once with different casing").arg(name);
        return false;
    }
    if (value.isUndefined()) {
        if (required) {
            if (error != nullptr) *error = QStringLiteral("%1 is required").arg(name);
            return false;
        }
        return true;
    }
    if (!value.isString()) {
        if (error != nullptr) *error = QStringLiteral("%1 must be a string").arg(name);
        return false;
    }
    *output = value.toString();
    return true;
}

bool readOptionalString(const QJsonObject& object, const QString& name, QString* output, QString* error)
{
    return readString(object, name, output, false, error);
}

bool readOptionalInt(const QJsonObject& object, const QString& name, int* output, QString* error)
{
    bool duplicate = false;
    const QJsonValue value = field(object, name, &duplicate);
    if (duplicate) {
        if (error != nullptr) *error = QStringLiteral("%1 appears more than once with different casing").arg(name);
        return false;
    }
    if (value.isUndefined()) return true;
    if (!value.isDouble()) {
        if (error != nullptr) *error = QStringLiteral("%1 must be an integer").arg(name);
        return false;
    }
    const double number = value.toDouble();
    if (number != static_cast<double>(static_cast<int>(number))) {
        if (error != nullptr) *error = QStringLiteral("%1 must be an integer").arg(name);
        return false;
    }
    *output = static_cast<int>(number);
    return true;
}

bool readOptionalBool(const QJsonObject& object, const QString& name, bool* output, QString* error)
{
    bool duplicate = false;
    const QJsonValue value = field(object, name, &duplicate);
    if (duplicate) {
        if (error != nullptr) *error = QStringLiteral("%1 appears more than once with different casing").arg(name);
        return false;
    }
    if (value.isUndefined()) return true;
    if (!value.isBool()) {
        if (error != nullptr) *error = QStringLiteral("%1 must be a boolean").arg(name);
        return false;
    }
    *output = value.toBool();
    return true;
}

namespace paths {

QString cleanAbsolute(const QString& path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}

QString samePathKey(const QString& path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path)).toLower();
}

bool samePath(const QString& left, const QString& right)
{
    if (left.trimmed().isEmpty() || right.trimmed().isEmpty()) return false;
    const QFileInfo leftInfo(left);
    const QFileInfo rightInfo(right);
    if (!leftInfo.isAbsolute() || !rightInfo.isAbsolute()) return false;
    return samePathKey(leftInfo.absoluteFilePath()) == samePathKey(rightInfo.absoluteFilePath());
}

bool isWithin(const QString& child, const QString& parent)
{
    if (child.trimmed().isEmpty() || parent.trimmed().isEmpty()) return false;
    const QFileInfo childInfo(child);
    const QFileInfo parentInfo(parent);
    if (!childInfo.isAbsolute() || !parentInfo.isAbsolute()) return false;
    const QString childKey = samePathKey(childInfo.absoluteFilePath());
    const QString parentKey = samePathKey(parentInfo.absoluteFilePath());
    return childKey == parentKey || childKey.startsWith(parentKey + QLatin1Char('/'));
}

} // namespace paths

bool profileFromSettings(const QJsonObject& request, QJsonObject* profile, QJsonObject* error)
{
    QString settingsPath;
    QString profileId;
    QString message;
    if (!readString(request, QStringLiteral("SettingsPath"), &settingsPath, true, &message)
        || !readString(request, QStringLiteral("ProfileId"), &profileId, true, &message)) {
        *error = errorResponse(QStringLiteral("invalid_arguments"), message);
        return false;
    }
    if (!QFileInfo(settingsPath).isAbsolute()) {
        *error = errorResponse(QStringLiteral("invalid_path"), QStringLiteral("settingsPath must be absolute"));
        return false;
    }
    if (profileId.isEmpty()) {
        *error = errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("profileId must not be empty"));
        return false;
    }
    QJsonObject settings;
    if (!readJsonObjectFile(settingsPath, &settings, error)) return false;
    const QJsonValue profilesValue = field(settings, QStringLiteral("Profiles"));
    if (!profilesValue.isArray()) {
        *error = errorResponse(QStringLiteral("invalid_config"), QStringLiteral("settings.Profiles must be an array"));
        return false;
    }
    for (const QJsonValue& item : profilesValue.toArray()) {
        if (!item.isObject()) continue;
        const QJsonObject candidate = item.toObject();
        if (stringField(candidate, QStringLiteral("Id")) == profileId) {
            *profile = candidate;
            return true;
        }
    }
    *error = errorResponse(QStringLiteral("profile_not_found"), QStringLiteral("profile was not found in settings"));
    return false;
}

QJsonObject readProfile(const QJsonObject& request)
{
    bool duplicate = false;
    const QJsonValue profileValue = field(request, QStringLiteral("Profile"), &duplicate);
    if (!duplicate && profileValue.isObject()) return profileValue.toObject();
    QJsonObject profile;
    QJsonObject error;
    if (profileFromSettings(request, &profile, &error)) return profile;
    return {};
}

bool isHighLevelRequest(const QJsonObject& request)
{
    const QStringList keys{
        QStringLiteral("Profile"),
        QStringLiteral("SettingsPath"),
        QStringLiteral("LauncherRoot"),
        QStringLiteral("InstanceRoot"),
        QStringLiteral("Network"),
        QStringLiteral("SageAttention"),
    };
    for (const QString& key : keys) {
        if (!field(request, key).isUndefined()) return true;
    }
    return false;
}

QJsonObject buildPlan(const QJsonObject& request, bool prepareFiles)
{
    QJsonObject profileObject;
    {
        bool duplicate = false;
        const QJsonValue profileValue = field(request, QStringLiteral("Profile"), &duplicate);
        if (duplicate) {
            return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("profile appears more than once with different casing"));
        }
        if (profileValue.isObject()) {
            profileObject = profileValue.toObject();
        } else if (!field(request, QStringLiteral("SettingsPath")).isUndefined()) {
            QJsonObject profileError;
            if (!profileFromSettings(request, &profileObject, &profileError)) return profileError;
        } else if (!field(request, QStringLiteral("PythonPath")).isUndefined()
                   || !field(request, QStringLiteral("ComfyPath")).isUndefined()) {
            profileObject = request;
        } else {
            return errorResponse(QStringLiteral("invalid_arguments"), QStringLiteral("profile is required"));
        }
    }

    ParsedProfile profile;
    QString parseError;
    if (!parseProfile(profileObject, &profile, &parseError)) {
        return errorResponse(QStringLiteral("invalid_profile"), parseError);
    }

    QString launcherRoot;
    QString instanceRoot;
    QString workError;
    if (!readOptionalString(request, QStringLiteral("LauncherRoot"), &launcherRoot, &workError)
        || !readOptionalString(request, QStringLiteral("InstanceRoot"), &instanceRoot, &workError)) {
        return errorResponse(QStringLiteral("invalid_arguments"), workError);
    }
    if (!absoluteOrEmpty(launcherRoot, QStringLiteral("launcherRoot"), &workError)
        || !absoluteOrEmpty(instanceRoot, QStringLiteral("instanceRoot"), &workError)) {
        return errorResponse(QStringLiteral("invalid_path"), workError);
    }
    launcherRoot = launcherRoot.isEmpty() ? QString() : paths::cleanAbsolute(launcherRoot);
    instanceRoot = instanceRoot.isEmpty() ? QString() : paths::cleanAbsolute(instanceRoot);

    NetworkValues network;
    if (!parseNetwork(request, &network, &workError)) {
        return errorResponse(QStringLiteral("invalid_network"), workError);
    }

    int readyTimeoutMs = 180000;
    if (!readOptionalInt(request, QStringLiteral("ReadyTimeoutMs"), &readyTimeoutMs, &workError)
        || readyTimeoutMs <= 0) {
        return errorResponse(QStringLiteral("invalid_arguments"),
                             workError.isEmpty() ? QStringLiteral("readyTimeoutMs must be positive") : workError);
    }

    QJsonObject userEnvironment;
    bool envDuplicate = false;
    const QJsonValue envValue = field(request, QStringLiteral("Environment"), &envDuplicate);
    if (envDuplicate) {
        return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment appears more than once with different casing"));
    }
    if (!envValue.isUndefined() && !envValue.isNull()) {
        if (!envValue.isObject()) {
            return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment must be an object"));
        }
        userEnvironment = envValue.toObject();
        for (auto it = userEnvironment.constBegin(); it != userEnvironment.constEnd(); ++it) {
            if (it.key().isEmpty()) {
                return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment names must not be empty"));
            }
            if (!it.value().isString() && !it.value().isNull()) {
                return errorResponse(QStringLiteral("invalid_environment"), QStringLiteral("environment values must be strings or null"));
            }
        }
    }

    QStringList preparedFiles;
    QJsonArray preparedArray;

    // Output and temporary directories before argument construction (same order as MainWindow).
    QString outputDirectory = profile.launch.outputDirectory;
    QString tempDirectory = profile.launch.tempDirectory;
    if (!launcherRoot.isEmpty() || !instanceRoot.isEmpty()) {
        profile.launch.extraArguments = removeOutputDirectoryArguments(profile.launch.extraArguments);
        outputDirectory = !instanceRoot.isEmpty()
            ? QDir(instanceRoot).filePath(QStringLiteral("output"))
            : QDir(launcherRoot).filePath(QStringLiteral("materials/output_images"));
    }
    if (!instanceRoot.isEmpty() && tempDirectory.trimmed().isEmpty()) {
        tempDirectory = QDir(instanceRoot).filePath(QStringLiteral("temp"));
    }
    profile.launch.outputDirectory = outputDirectory;
    profile.launch.tempDirectory = tempDirectory;

    QJsonObject modsInfo;
    if (!launcherRoot.isEmpty()) {
        const QString modsRoot = QDir(launcherRoot).filePath(kModsFolderName);
        const QString configPath = QDir(modsRoot).filePath(kModsConfigFileName);
        const QString bundledNodes = QDir(launcherRoot).filePath(QStringLiteral("app/comfy_nodes"));
        const bool materialNode = QFileInfo::exists(
            QDir(bundledNodes).filePath(kMaterialImagePackActual + QStringLiteral("/__init__.py")));
        const QString yaml = buildModsConfig(modsRoot, materialNode ? bundledNodes : QString());
        const bool alreadyAttached = samePathText(profile.launch.extraModelPaths, configPath)
            || hasConfigArgument(profile.launch.extraArguments, configPath);
        if (!alreadyAttached) {
            profile.launch.extraArguments.append(kExtraModelPathsFlag);
            profile.launch.extraArguments.append(configPath);
        }
        if (prepareFiles) {
            if (!prepareDirectory(modsRoot, &workError)) {
                return errorResponse(QStringLiteral("io_error"), workError);
            }
            preparedFiles.append(modsRoot);
            for (const QString& folder : kModFolders) {
                const QString path = QDir(modsRoot).filePath(folder);
                if (!prepareDirectory(path, &workError)) {
                    return errorResponse(QStringLiteral("io_error"), workError);
                }
            }
            if (!writeGeneratedFile(configPath, yaml, &workError)) {
                return errorResponse(QStringLiteral("io_error"), workError);
            }
            preparedFiles.append(configPath);
        }
        modsInfo = QJsonObject{
            {QStringLiteral("root"), modsRoot},
            {QStringLiteral("configPath"), configPath},
            {QStringLiteral("configContent"), yaml},
            {QStringLiteral("attached"), true},
            {QStringLiteral("alreadyAttached"), alreadyAttached},
            {QStringLiteral("materialNode"), materialNode},
            {QStringLiteral("bundledNodes"), materialNode ? bundledNodes : QString()},
        };
    }

    QStringList arguments = buildArguments(profile.launch);
    const bool requiresSageAttention = arguments.contains(QStringLiteral("--use-sage-attention"));

    // Managed process paths and environment.
    QJsonObject managedPaths;
    QJsonObject environment;
    QStringList environmentRemovals;
    const auto setEnv = [&environment](const QString& name, const QJsonValue& value) {
        environment.insert(name, value);
    };
    const auto removeEnv = [&environment, &environmentRemovals](const QString& name) {
        environment.insert(name, QJsonValue(QJsonValue::Null));
        if (!environmentRemovals.contains(name, Qt::CaseInsensitive)) environmentRemovals.append(name);
    };

    QString managedRoot = instanceRoot.isEmpty() ? launcherRoot : instanceRoot;
    QString cacheRoot;
    QString extensionsRoot;
    QString tempRoot;
    if (!managedRoot.isEmpty()) {
        if (!instanceRoot.isEmpty()) {
            tempRoot = QDir(instanceRoot).filePath(QStringLiteral("temp"));
            cacheRoot = QDir(instanceRoot).filePath(QStringLiteral("cache"));
            extensionsRoot = QDir(instanceRoot).filePath(QStringLiteral("extensions"));
        } else {
            const QString tools = QDir(launcherRoot).filePath(QStringLiteral("tools"));
            tempRoot = QDir(tools).filePath(QStringLiteral("temp"));
            cacheRoot = QDir(tools).filePath(QStringLiteral("cache"));
            extensionsRoot = QDir(tools).filePath(QStringLiteral("extensions"));
        }
        const QList<QPair<QString, QString>> envPaths{
            {QStringLiteral("TEMP"), tempRoot},
            {QStringLiteral("TMP"), tempRoot},
            {QStringLiteral("PIP_CACHE_DIR"), QDir(cacheRoot).filePath(QStringLiteral("pip"))},
            {QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("NUL")},
            {QStringLiteral("TORCH_HOME"), QDir(cacheRoot).filePath(QStringLiteral("torch"))},
            {QStringLiteral("HF_HOME"), QDir(cacheRoot).filePath(QStringLiteral("huggingface"))},
            {QStringLiteral("HF_HUB_CACHE"), QDir(cacheRoot).filePath(QStringLiteral("huggingface/hub"))},
            {QStringLiteral("XDG_CACHE_HOME"), QDir(cacheRoot).filePath(QStringLiteral("xdg"))},
            {QStringLiteral("TORCHINDUCTOR_CACHE_DIR"), QDir(cacheRoot).filePath(QStringLiteral("torchinductor"))},
            {QStringLiteral("TRITON_CACHE_DIR"), QDir(cacheRoot).filePath(QStringLiteral("triton"))},
            {QStringLiteral("CUDA_CACHE_PATH"), QDir(cacheRoot).filePath(QStringLiteral("cuda"))},
            {QStringLiteral("TORCH_EXTENSIONS_DIR"), extensionsRoot},
        };
        for (const auto& [name, value] : envPaths) {
            setEnv(name, value);
            if (name != QStringLiteral("PIP_CONFIG_FILE")) {
                managedPaths.insert(name, value);
            }
        }
        if (prepareFiles) {
            QStringList directories{
                tempRoot,
                QDir(cacheRoot).filePath(QStringLiteral("pip")),
                QDir(cacheRoot).filePath(QStringLiteral("torch")),
                QDir(cacheRoot).filePath(QStringLiteral("huggingface/hub")),
                QDir(cacheRoot).filePath(QStringLiteral("xdg")),
                QDir(cacheRoot).filePath(QStringLiteral("torchinductor")),
                QDir(cacheRoot).filePath(QStringLiteral("triton")),
                QDir(cacheRoot).filePath(QStringLiteral("cuda")),
                extensionsRoot,
            };
            if (!instanceRoot.isEmpty()) {
                directories.append(instanceRoot);
                directories.append(QDir(instanceRoot).filePath(QStringLiteral("output")));
                directories.append(QDir(instanceRoot).filePath(QStringLiteral("logs")));
            }
            for (const QString& directory : directories) {
                if (!prepareDirectory(directory, &workError)) {
                    return errorResponse(QStringLiteral("io_error"), workError);
                }
                if (!preparedFiles.contains(directory)) preparedFiles.append(directory);
            }
        }
        setEnv(QStringLiteral("CHUANGJIE_INSTALLATION_ROOT"), launcherRoot.isEmpty() ? managedRoot : launcherRoot);
        const QString base = launcherRoot.isEmpty() ? managedRoot : launcherRoot;
        setEnv(QStringLiteral("CHUANGJIE_MATERIALS_ROOT"), QDir(base).filePath(QStringLiteral("materials")));
        setEnv(QStringLiteral("CHUANGJIE_IMAGE_LIBRARY"), QDir(base).filePath(QStringLiteral("materials/image_library")));
    }

    // Proxy and Hugging Face environment.
    if (!network.proxyAddress.trimmed().isEmpty()) {
        const QUrl proxyUrl(network.proxyAddress);
        const QString scheme = proxyUrl.scheme().toLower();
        if (!proxyUrl.isValid() || (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")
                                    && scheme != QStringLiteral("socks5")) || proxyUrl.host().isEmpty()) {
            return errorResponse(QStringLiteral("invalid_network"), QStringLiteral("proxyAddress must be a valid HTTP, HTTPS, or SOCKS5 URL"));
        }
        setEnv(QStringLiteral("HTTP_PROXY"), network.proxyAddress);
        setEnv(QStringLiteral("HTTPS_PROXY"), network.proxyAddress);
        setEnv(QStringLiteral("http_proxy"), network.proxyAddress);
        setEnv(QStringLiteral("https_proxy"), network.proxyAddress);
    }
    if (!network.huggingFaceEndpoint.trimmed().isEmpty()) {
        setEnv(QStringLiteral("HF_ENDPOINT"), network.huggingFaceEndpoint);
    }
    const QString mirrorHub = resolveMirrorHub(network);
    if (!mirrorHub.isEmpty()) {
        const bool privateAccess = hasPrivateHuggingFaceToken(userEnvironment);
        setEnv(QStringLiteral("HF_ENDPOINT"), privateAccess ? QStringLiteral("https://huggingface.co") : mirrorHub);
        if (!privateAccess && !samePathText(mirrorHub, QStringLiteral("https://huggingface.co"))) {
            setEnv(QStringLiteral("HF_HUB_DISABLE_IMPLICIT_TOKEN"), QStringLiteral("1"));
        }
    }

    QJsonValue sageValue = field(request, QStringLiteral("SageAttention"));
    const bool useSavedSage = sageValue.isUndefined() && requiresSageAttention;
    if (useSavedSage) {
        const QJsonObject saved = field(profile.source, QStringLiteral("SageAttention")).toObject();
        const QString savedPython = field(saved, QStringLiteral("PythonPath")).toString();
        if (!savedPython.isEmpty() && samePathText(savedPython, profile.pythonPath)) {
            sageValue = saved;
        }
    }
    bool sageOverlayApplied = false;
    QString sageOverlayPath;
    if (sageValue.isObject()) {
        const QJsonObject sage = sageValue.toObject();
        QString sageErrorMessage;
        const bool available = boolField(sage, QStringLiteral("Available"),
                                         boolField(sage, QStringLiteral("Enabled"), true));
        if (!readOptionalString(sage, QStringLiteral("OverlayPath"), &sageOverlayPath, &sageErrorMessage)) {
            return errorResponse(QStringLiteral("invalid_arguments"), sageErrorMessage);
        }
        if (!sageOverlayPath.isEmpty() && !QFileInfo(sageOverlayPath).isAbsolute()) {
            return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("sageAttention.overlayPath must be absolute"));
        }
        const QString overlayOwner = useSavedSage && launcherRoot.isEmpty() ? profile.rootPath : launcherRoot;
        if (!sageOverlayPath.isEmpty() && !overlayOwner.isEmpty()
            && !paths::isWithin(sageOverlayPath, QDir(overlayOwner).filePath(QStringLiteral("tools/attention")))) {
            return errorResponse(QStringLiteral("invalid_path"), QStringLiteral("sageAttention.overlayPath must be under launcherRoot/tools/attention"));
        }
        if (available && !sageOverlayPath.isEmpty() && QFileInfo(sageOverlayPath).isDir()) {
            const QProcessEnvironment inherited = QProcessEnvironment::systemEnvironment();
            const QStringList keys = inherited.keys();
            for (const QString& key : keys) {
                if ((key.startsWith(QStringLiteral("PIP_"), Qt::CaseInsensitive)
                     || key.startsWith(QStringLiteral("PYTHON"), Qt::CaseInsensitive))
                    && key.compare(QStringLiteral("PIP_CACHE_DIR"), Qt::CaseInsensitive) != 0) {
                    removeEnv(key);
                }
            }
            removeEnv(QStringLiteral("PYTHONPATH"));
            removeEnv(QStringLiteral("PYTHONHOME"));
            removeEnv(QStringLiteral("PYTHONUSERBASE"));
            removeEnv(QStringLiteral("PYTHONSTARTUP"));
            removeEnv(QStringLiteral("PYTHONEXECUTABLE"));
            removeEnv(QStringLiteral("PYTHONINSPECT"));
            removeEnv(QStringLiteral("VIRTUAL_ENV"));
            removeEnv(QStringLiteral("CONDA_PREFIX"));
            removeEnv(QStringLiteral("PYTHONSAFEPATH"));
            setEnv(QStringLiteral("PYTHONNOUSERSITE"), QStringLiteral("1"));
            setEnv(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
            setEnv(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
            setEnv(QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("NUL"));
            setEnv(QStringLiteral("PIP_NO_INPUT"), QStringLiteral("1"));
            setEnv(QStringLiteral("PIP_DISABLE_PIP_VERSION_CHECK"), QStringLiteral("1"));
            setEnv(QStringLiteral("PYTHONPATH"), sageOverlayPath);
            sageOverlayApplied = true;
        }
    }

    // Explicit request environment has final precedence.
    for (auto it = userEnvironment.constBegin(); it != userEnvironment.constEnd(); ++it) {
        if (it.value().isNull()) removeEnv(it.key());
        else setEnv(it.key(), it.value().toString());
    }
    // Windows embedded Python ignores PYTHONPATH when a ._pth file is present.
    // Expose the verified overlay only to this process and keep ComfyUI's argv.
    if (sageOverlayApplied && environment.value(QStringLiteral("PYTHONPATH")) == sageOverlayPath
        && !QFileInfo(profile.pythonPath).dir().entryList({QStringLiteral("python*._pth")}, QDir::Files).isEmpty()) {
        arguments.insert(1, QStringLiteral("-c"));
        arguments.insert(2, QStringLiteral(
            "import os, runpy, sys\n"
            "sys.path[:0] = [os.environ['PYTHONPATH'], os.getcwd()]\n"
            "del sys.argv[0]\n"
            "runpy.run_path(sys.argv[0], run_name='__main__')"));
    }
    const auto setDefaultEnv = [&environment, &setEnv](const QString& name, const QString& value) {
        if (!environment.contains(name)) setEnv(name, value);
    };
    setDefaultEnv(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
    setDefaultEnv(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
    setDefaultEnv(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));

    for (const QString& file : preparedFiles) preparedArray.append(file);

    QJsonObject managed{
        {QStringLiteral("launcherRoot"), launcherRoot},
        {QStringLiteral("instanceRoot"), instanceRoot},
        {QStringLiteral("managedRoot"), managedRoot},
        {QStringLiteral("outputDirectory"), outputDirectory},
        {QStringLiteral("tempDirectory"), tempDirectory},
        {QStringLiteral("cacheRoot"), cacheRoot},
        {QStringLiteral("extensionsRoot"), extensionsRoot},
        {QStringLiteral("environment"), managedPaths},
    };
    QJsonObject command{
        {QStringLiteral("executable"), profile.pythonPath},
        {QStringLiteral("arguments"), QJsonArray::fromStringList(arguments)},
        {QStringLiteral("workingDirectory"), profile.comfyPath},
    };
    QJsonObject attention{
        {QStringLiteral("required"), requiresSageAttention},
        {QStringLiteral("overlayApplied"), sageOverlayApplied},
        {QStringLiteral("overlayPath"), sageOverlayApplied ? sageOverlayPath : QString()},
    };
    QJsonObject lora{
        {QStringLiteral("lockPath"), profile.comfyPath.isEmpty()
            ? QString()
            : QDir(profile.comfyPath).filePath(QStringLiteral(".chuangjie-lora-environment.lock"))},
        {QStringLiteral("mutualExclusion"), QStringLiteral("launch-spawn-window")},
        {QStringLiteral("lockFileName"), QStringLiteral(".chuangjie-lora-environment.lock")},
    };
    QJsonArray removals;
    for (const QString& key : environmentRemovals) removals.append(key);

    QJsonObject response{
        {QStringLiteral("ok"), true},
        {QStringLiteral("profile"), canonicalProfile(profile)},
        {QStringLiteral("command"), command},
        {QStringLiteral("environment"), environment},
        {QStringLiteral("environmentRemovals"), removals},
        {QStringLiteral("mods"), modsInfo},
        {QStringLiteral("managed"), managed},
        {QStringLiteral("attention"), attention},
        {QStringLiteral("lora"), lora},
        {QStringLiteral("readyTimeoutMs"), readyTimeoutMs},
        {QStringLiteral("preparedFiles"), preparedArray},
        {QStringLiteral("prepared"), prepareFiles},
    };
    return response;
}

bool looksLikeMissingSageAttention(const QString& output)
{
    const QStringList lines = output.split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        const QString text = line.toLower();
        if (!text.contains(QStringLiteral("sageattention")) && !text.contains(QStringLiteral("triton"))) continue;
        if (text.contains(QStringLiteral("modulenotfounderror"))
            || text.contains(QStringLiteral("no module named"))
            || text.contains(QStringLiteral("not installed"))
            || text.contains(QStringLiteral("must be installed"))
            || text.contains(QStringLiteral("not available"))
            || text.contains(QStringLiteral("missing dependency"))
            || text.contains(QStringLiteral("无法导入"))
            || text.contains(QStringLiteral("缺少"))
            || text.contains(QStringLiteral("could not import"))
            || text.contains(QStringLiteral("cannot import"))
            || text.contains(QStringLiteral("failed to import"))
            || text.contains(QStringLiteral("import failed"))
            || text.contains(QStringLiteral("import error"))) {
            return true;
        }
    }
    return false;
}

QString outputTail(const QString& output, int maxLines, int maxChars)
{
    const QString text = output.trimmed();
    if (text.isEmpty()) return {};
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
    const qsizetype start = std::max<qsizetype>(0, lines.size() - std::max(1, maxLines));
    QString tail = lines.mid(start).join(QLatin1Char('\n'));
    if (tail.size() > maxChars) tail = tail.right(maxChars);
    return tail;
}

} // namespace cj::launch_control::detail
