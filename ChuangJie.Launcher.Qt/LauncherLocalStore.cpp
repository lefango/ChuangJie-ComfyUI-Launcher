#include "LauncherLocalStore.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLockFile>
#include <QPointer>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTimer>
#include <QWindow>

#include <windows.h>
#include <WebView2.h>
#include <wrl.h>

#include <functional>
#include <string_view>
#include <utility>

namespace {

constexpr qsizetype kMaximumValueBytes = 2 * 1024 * 1024;
constexpr qsizetype kMaximumStoreBytes = 8 * 1024 * 1024;
constexpr qsizetype kMaximumImportBytes = 16 * 1024 * 1024;

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

constexpr auto kMigrationHost = L"launcher.local";
constexpr auto kMigrationPage = L"https://launcher.local/agents-storage-migration.html";

class LegacyAgentRead final : public QObject
{
public:
    LegacyAgentRead(QObject* parent, std::function<void(QVariantMap)> complete)
        : QObject(parent), m_complete(std::move(complete)) {}

    ~LegacyAgentRead() override
    {
        if (m_controller) m_controller->Close();
    }

    void start(const QString& profile)
    {
        QFile document(m_directory.filePath(QStringLiteral("agents-storage-migration.html")));
        constexpr QByteArrayView html = R"HTML(<!doctype html><meta charset=utf-8>
<meta http-equiv=Content-Security-Policy content="default-src 'none'">)HTML";
        if (!m_directory.isValid() || !document.open(QIODevice::WriteOnly)
            || document.write(html.data(), html.size()) != html.size() || !document.flush()) {
            finish(QStringLiteral("无法为旧版智能体数据准备本地读取页面。"));
            return;
        }
        document.close();

        QTimer::singleShot(15000, this, [this] { finish(QStringLiteral("读取旧版智能体数据超时。")); });
        const auto path = QDir::toNativeSeparators(profile).toStdWString();
        const QPointer<LegacyAgentRead> self(this);
        const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, path.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [self](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                    if (!self || !self->m_complete) return S_OK;
                    if (FAILED(result) || !environment) {
                        self->finish(QStringLiteral("无法打开旧版 WebView2 数据目录。"));
                        return S_OK;
                    }
                    const HRESULT hr = environment->CreateCoreWebView2Controller(
                        reinterpret_cast<HWND>(self->m_window.winId()),
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [self](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                                if (!self || !self->m_complete) {
                                    if (controller) controller->Close();
                                    return S_OK;
                                }
                                if (FAILED(result) || !controller) {
                                    self->finish(QStringLiteral("无法创建旧版智能体数据读取窗口。"));
                                    return S_OK;
                                }
                                self->openPage(controller);
                                return S_OK;
                            }).Get());
                    if (FAILED(hr)) self->finish(QStringLiteral("无法打开旧版智能体数据读取窗口。"));
                    return S_OK;
                }).Get());
        if (FAILED(hr)) finish(QStringLiteral("无法启动 WebView2 读取旧版智能体数据。"));
    }

private:
    void openPage(ICoreWebView2Controller* controller)
    {
        m_controller = controller;
        controller->put_IsVisible(FALSE);
        ComPtr<ICoreWebView2> view;
        if (FAILED(controller->get_CoreWebView2(&view))) {
            finish(QStringLiteral("无法打开旧版智能体数据读取页面。"));
            return;
        }
        ComPtr<ICoreWebView2_3> virtualHost;
        const auto path = QDir::toNativeSeparators(m_directory.path()).toStdWString();
        if (FAILED(view.As(&virtualHost)) || FAILED(virtualHost->SetVirtualHostNameToFolderMapping(
                kMigrationHost, path.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY))) {
            finish(QStringLiteral("无法映射旧版智能体数据读取页面。"));
            return;
        }
        const QPointer<LegacyAgentRead> self(this);
        EventRegistrationToken navigationToken{}, completedToken{};
        const HRESULT navigation = view->add_NavigationStarting(
            Callback<ICoreWebView2NavigationStartingEventHandler>(
                [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                    LPWSTR uri = nullptr;
                    args->get_Uri(&uri);
                    const bool allowed = uri && std::wstring_view(uri) == kMigrationPage;
                    CoTaskMemFree(uri);
                    return args->put_Cancel(allowed ? FALSE : TRUE);
                }).Get(), &navigationToken);
        const HRESULT completed = view->add_NavigationCompleted(
            Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [self](ICoreWebView2* view, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                    if (!self || !self->m_complete) return S_OK;
                    BOOL ok = FALSE;
                    args->get_IsSuccess(&ok);
                    if (ok) self->readStorage(view);
                    else self->finish(QStringLiteral("旧版智能体数据读取页面加载失败。"));
                    return S_OK;
                }).Get(), &completedToken);
        if (FAILED(navigation) || FAILED(completed) || FAILED(view->Navigate(kMigrationPage)))
            finish(QStringLiteral("无法加载旧版智能体数据读取页面。"));
    }

    void readStorage(ICoreWebView2* view)
    {
        constexpr auto script = LR"JS((() => {
            if (location.href !== 'https://launcher.local/agents-storage-migration.html') return null;
            const workspace = localStorage.getItem('chuangjie.agents.workspace.v1');
            const templates = localStorage.getItem('chuangjie.agents.prompt-templates.v1');
            return { workspace: workspace === null ? null : JSON.parse(workspace),
                     templates: templates === null ? null : JSON.parse(templates) };
        })())JS";
        const QPointer<LegacyAgentRead> self(this);
        const HRESULT hr = view->ExecuteScript(script,
            Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
                [self](HRESULT result, LPCWSTR json) -> HRESULT {
                    if (!self || !self->m_complete) return S_OK;
                    if (FAILED(result) || !json) {
                        self->finish(QStringLiteral("读取旧版浏览器存储失败。"));
                        return S_OK;
                    }
                    const QByteArray bytes = QString::fromWCharArray(json).toUtf8();
                    if (bytes.size() > kMaximumImportBytes) {
                        self->finish(QStringLiteral("旧版智能体数据超过 16 MiB 导入上限。"));
                        return S_OK;
                    }
                    const auto data = QJsonDocument::fromJson(bytes);
                    if (!data.isObject()) {
                        self->finish(QStringLiteral("旧版智能体数据格式无效。"));
                        return S_OK;
                    }
                    self->finish({}, data.object().toVariantMap());
                    return S_OK;
                }).Get());
        if (FAILED(hr)) finish(QStringLiteral("读取旧版浏览器存储失败。"));
    }

    void finish(const QString& error, QVariantMap data = {})
    {
        if (!m_complete) return;
        auto complete = std::exchange(m_complete, {});
        data.insert(QStringLiteral("ok"), error.isEmpty());
        if (!error.isEmpty()) data.insert(QStringLiteral("error"), error);
        QTimer::singleShot(0, this, [this, complete = std::move(complete), data = std::move(data)] {
            if (m_controller) {
                m_controller->Close();
                m_controller.Reset();
            }
            complete(data);
            deleteLater();
        });
    }

    QTemporaryDir m_directory;
    QWindow m_window;
    ComPtr<ICoreWebView2Controller> m_controller;
    std::function<void(QVariantMap)> m_complete;
};

const QStringList& whitelist()
{
    static const QStringList keys = {
        QStringLiteral("chuangjie.agents.workspace.v1"),
        QStringLiteral("chuangjie.agents.prompt-templates.v1"),
        QStringLiteral("chuangjie.agents.ui.v1"),
        QStringLiteral("chuangjie.deviceStatus.style"),
        QStringLiteral("chuangjie.materials.library.v1"),
        QStringLiteral("chuangjie-launcher-theme"),
        QStringLiteral("chuangjie.window.geometry.v1"),
    };
    return keys;
}

bool hasUnsupportedReparsePoint(const QString& path)
{
    QFileInfo current(path);
    QString candidate = current.absoluteFilePath();
    while (!candidate.isEmpty()) {
        const QFileInfo info(candidate);
        if (info.exists() || info.isSymLink()) {
            if (info.isSymLink() || info.isJunction()) return true;
        }
        const QString parent = info.absolutePath();
        if (parent == candidate) break;
        candidate = parent;
    }
    return false;
}

bool readStoreObject(const QString& path, QJsonObject* object, QString* error)
{
    if (!QFileInfo::exists(path)) {
        *object = {};
        return true;
    }
    const QFileInfo info(path);
    if (!info.isFile() || hasUnsupportedReparsePoint(path)) {
        if (error != nullptr) *error = QStringLiteral("本地状态文件路径不安全。");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr) *error = QStringLiteral("无法读取本地状态文件：%1").arg(file.errorString());
        return false;
    }
    const QByteArray bytes = file.read(kMaximumStoreBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        if (error != nullptr) *error = QStringLiteral("读取本地状态文件失败：%1").arg(file.errorString());
        return false;
    }
    if (bytes.size() > kMaximumStoreBytes) {
        if (error != nullptr) *error = QStringLiteral("本地状态文件超过 8 MiB 上限。");
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error != nullptr) *error = QStringLiteral("本地状态文件不是有效 JSON 对象，已保留原文件。");
        return false;
    }
    *object = document.object();
    return true;
}

QByteArray serializedValue(const QVariant& value, bool* ok)
{
    const QJsonValue jsonValue = QJsonValue::fromVariant(value);
    if (jsonValue.isUndefined() || jsonValue.isNull()) {
        *ok = false;
        return {};
    }
    // QJsonDocument only accepts an object or array at the top level. Wrapping a
    // scalar in a one-element array keeps strings, numbers and booleans exact.
    const QJsonDocument document(QJsonArray{jsonValue});
    *ok = !document.isNull();
    return document.toJson(QJsonDocument::Compact);
}

bool validateStoreObject(const QJsonObject& object, QVariantMap* values, QString* error)
{
    QVariantMap result;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!whitelist().contains(it.key())) {
            if (error != nullptr) *error = QStringLiteral("本地状态文件包含未授权键，已保留原文件。");
            return false;
        }
        bool serialized = false;
        const QByteArray encoded = serializedValue(it.value().toVariant(), &serialized);
        if (!serialized || it.value().isUndefined() || encoded.size() > kMaximumValueBytes) {
            if (error != nullptr) *error = QStringLiteral("本地状态文件中的值无效或超过上限，已保留原文件。");
            return false;
        }
        result.insert(it.key(), it.value().toVariant());
    }
    if (values != nullptr) *values = result;
    return true;
}

} // namespace

void LauncherLocalStore::readLegacyAgentStorage()
{
    if (m_readingLegacyAgents) return;
    const QString profile = QDir(m_dataRoot).filePath(QStringLiteral("webview2"));
    const QString storage = QDir(profile).filePath(QStringLiteral("EBWebView/Default/Local Storage/leveldb"));
    if (!QFileInfo(storage).isDir() || hasUnsupportedReparsePoint(storage)) {
        QTimer::singleShot(0, this, [this] { emit legacyAgentStorageRead({{QStringLiteral("ok"), true}}); });
        return;
    }
    m_readingLegacyAgents = true;
    auto* read = new LegacyAgentRead(this, [this](QVariantMap result) {
        m_readingLegacyAgents = false;
        emit legacyAgentStorageRead(result);
    });
    read->start(profile);
}

LauncherLocalStore::LauncherLocalStore(QString dataRoot, QObject* parent)
    : QObject(parent),
      m_dataRoot(dataRoot.trimmed().isEmpty()
                     ? QString{}
                     : QDir::cleanPath(QFileInfo(std::move(dataRoot)).absoluteFilePath())),
      m_filePath(QDir(m_dataRoot).filePath(QStringLiteral("state/qml-local-state.json")))
{
    if (m_dataRoot.isEmpty() || !QFileInfo(m_dataRoot).isAbsolute()) {
        setError(QStringLiteral("本地状态目录无效。"));
    } else if (hasUnsupportedReparsePoint(m_dataRoot)) {
        setError(QStringLiteral("本地状态目录包含不支持的链接或重解析点。"));
    }
}

QString LauncherLocalStore::error() const { return m_error; }
QString LauncherLocalStore::filePath() const { return m_filePath; }
QStringList LauncherLocalStore::allowedKeys() const { return whitelist(); }

QVariant LauncherLocalStore::read(const QString& key)
{
    if (!validateKey(key)) return {};
    if (!m_loaded && !load()) return {};
    return m_values.value(key);
}

bool LauncherLocalStore::write(const QString& key, const QVariant& value)
{
    if (!validateKey(key)) return false;
    if (!m_loaded && !load()) return false;
    QVariant normalized = value;
    if (normalized.metaType() == QMetaType::fromType<QJSValue>())
        normalized = normalized.value<QJSValue>().toVariant();
    bool serialized = false;
    const QByteArray encoded = serializedValue(normalized, &serialized);
    if (!serialized) {
        setError(QStringLiteral("本地状态值必须是有效 JSON 数据。"));
        return false;
    }
    if (encoded.size() > kMaximumValueBytes) {
        setError(QStringLiteral("单个本地状态值超过 2 MiB 上限。"));
        return false;
    }
    QString persistError;
    QVariantMap persisted;
    if (!mutate(key, &normalized, &persistError, &persisted)) {
        setError(persistError);
        return false;
    }
    m_values = persisted;
    setError({});
    emit valueChanged(key);
    return true;
}

bool LauncherLocalStore::remove(const QString& key)
{
    if (!validateKey(key)) return false;
    if (!m_loaded && !load()) return false;
    if (!m_values.contains(key)) {
        setError({});
        return true;
    }
    QString persistError;
    QVariantMap persisted;
    if (!mutate(key, nullptr, &persistError, &persisted)) {
        setError(persistError);
        return false;
    }
    m_values = persisted;
    setError({});
    emit valueChanged(key);
    return true;
}

QVariantMap LauncherLocalStore::importLegacyJsonFile(const QUrl& fileUrl,
                                                     const QStringList& allowedKeys)
{
    const auto failure = [](const QString& message) {
        return QVariantMap{{QStringLiteral("ok"), false},
                           {QStringLiteral("error"), message},
                           {QStringLiteral("values"), QVariantMap{}}};
    };
    if (!fileUrl.isValid() || !fileUrl.isLocalFile() || !fileUrl.host().isEmpty()
        || !fileUrl.userInfo().isEmpty() || !fileUrl.query().isEmpty()
        || !fileUrl.fragment().isEmpty()) {
        return failure(QStringLiteral("只接受本地 JSON 文件 URL。"));
    }
    const QFileInfo info(fileUrl.toLocalFile());
    if (!info.exists() || !info.isFile() || hasUnsupportedReparsePoint(info.absoluteFilePath()))
        return failure(QStringLiteral("所选文件不存在、不是普通文件或位于链接/重解析点路径。"));
    if (info.size() < 0 || info.size() > kMaximumImportBytes)
        return failure(QStringLiteral("旧数据文件超过 16 MiB 上限。"));

    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly))
        return failure(QStringLiteral("无法读取旧数据文件：%1").arg(file.errorString()));
    const QByteArray bytes = file.read(kMaximumImportBytes + 1);
    if (file.error() != QFileDevice::NoError)
        return failure(QStringLiteral("读取旧数据文件失败：%1").arg(file.errorString()));
    if (bytes.size() > kMaximumImportBytes)
        return failure(QStringLiteral("旧数据文件超过 16 MiB 上限。"));

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return failure(QStringLiteral("旧数据文件不是有效的 JSON 对象：%1")
                           .arg(parseError.error == QJsonParseError::NoError
                                    ? QStringLiteral("顶层必须为对象")
                                    : parseError.errorString()));
    }

    const QStringList requested = allowedKeys.isEmpty()
        ? QStringList{QStringLiteral("chuangjie.agents.workspace.v1"),
                      QStringLiteral("chuangjie.agents.prompt-templates.v1")}
        : allowedKeys;
    for (const QString& key : requested) {
        if (!whitelist().contains(key))
            return failure(QStringLiteral("不允许导入未授权键：%1").arg(key));
    }

    const QJsonObject object = document.object();
    QVariantMap values;
    for (const QString& key : requested) {
        if (!object.contains(key)) continue;
        const QJsonValue raw = object.value(key);
        QVariant converted;
        if (raw.isString()) {
            const QByteArray text = raw.toString().toUtf8();
            QJsonParseError nestedError;
            const QJsonDocument nested = QJsonDocument::fromJson(text, &nestedError);
            converted = nestedError.error == QJsonParseError::NoError
                            && (nested.isObject() || nested.isArray())
                        ? nested.toVariant()
                        : QVariant(raw.toString());
        } else if (raw.isObject() || raw.isArray() || raw.isBool() || raw.isDouble()) {
            converted = raw.toVariant();
        } else if (raw.isNull()) {
            converted = QVariant(QString{});
        } else {
            return failure(QStringLiteral("键 %1 的值格式不受支持。").arg(key));
        }
        bool serialized = false;
        const QByteArray encoded = serializedValue(converted, &serialized);
        if (!serialized || encoded.size() > kMaximumValueBytes)
            return failure(QStringLiteral("键 %1 的数据无效或超过 2 MiB 上限。").arg(key));
        values.insert(key, converted);
    }
    if (values.isEmpty())
        return failure(QStringLiteral("文件中没有可导入的受支持键。"));
    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("error"), QString{}},
                       {QStringLiteral("values"), values}};
}

bool LauncherLocalStore::validateKey(const QString& key)
{
    if (key.isEmpty() || key.contains(QLatin1Char('/')) || key.contains(QLatin1Char('\\'))
        || key.contains(QStringLiteral("..")) || !whitelist().contains(key)) {
        setError(QStringLiteral("本地状态键不在白名单中。"));
        return false;
    }
    return true;
}

bool LauncherLocalStore::load()
{
    if (m_dataRoot.isEmpty() || !QFileInfo(m_dataRoot).isAbsolute()) {
        setError(QStringLiteral("本地状态目录无效。"));
        return false;
    }
    if (hasUnsupportedReparsePoint(m_dataRoot)
        || hasUnsupportedReparsePoint(QDir(m_dataRoot).filePath(QStringLiteral("state")))) {
        setError(QStringLiteral("本地状态目录包含不支持的链接或重解析点。"));
        return false;
    }
    QJsonObject object;
    QString error;
    if (!readStoreObject(m_filePath, &object, &error) || !validateStoreObject(object, &m_values, &error)) {
        setError(error);
        return false;
    }
    m_loaded = true;
    setError({});
    return true;
}

bool LauncherLocalStore::mutate(const QString& key, const QVariant* value, QString* error,
                                QVariantMap* mergedOutput)
{
    const auto fail = [error](const QString& message) {
        if (error != nullptr) *error = message;
        return false;
    };
    if (m_dataRoot.isEmpty() || !QFileInfo(m_dataRoot).isAbsolute()) {
        return fail(QStringLiteral("本地状态目录无效。"));
    }
    const QString stateDirectory = QDir(m_dataRoot).filePath(QStringLiteral("state"));
    if (hasUnsupportedReparsePoint(m_dataRoot) || hasUnsupportedReparsePoint(stateDirectory)) {
        return fail(QStringLiteral("本地状态目录包含不支持的链接或重解析点。"));
    }
    if (!QDir().mkpath(stateDirectory)) {
        return fail(QStringLiteral("无法创建本地状态目录。"));
    }
    if (hasUnsupportedReparsePoint(m_dataRoot) || hasUnsupportedReparsePoint(stateDirectory)
        || hasUnsupportedReparsePoint(m_filePath)) {
        return fail(QStringLiteral("本地状态目录包含不支持的链接或重解析点。"));
    }
    QLockFile lock(QDir(stateDirectory).filePath(QStringLiteral("qml-local-state.lock")));
    lock.setStaleLockTime(10000);
    if (!lock.tryLock(2000))
        return fail(QStringLiteral("本地状态文件正被其他启动器实例写入，请稍后重试。"));

    // Re-read the current file immediately before replacing it. If another
    // launcher instance using the same data root changed a different key, merge
    // that key instead of silently dropping it.
    QJsonObject currentObject;
    QString currentError;
    if (!readStoreObject(m_filePath, &currentObject, &currentError))
        return fail(currentError);
    QVariantMap merged;
    if (!validateStoreObject(currentObject, &merged, &currentError))
        return fail(currentError);
    if (value != nullptr) merged.insert(key, *value);
    else merged.remove(key);
    QJsonObject mergedObject;
    for (auto it = merged.constBegin(); it != merged.constEnd(); ++it) {
        const QJsonValue jsonValue = QJsonValue::fromVariant(it.value());
        if (jsonValue.isUndefined() || jsonValue.isNull())
            return fail(QStringLiteral("本地状态值必须是有效 JSON 数据。"));
        mergedObject.insert(it.key(), jsonValue);
    }
    const QByteArray mergedBytes = QJsonDocument(mergedObject).toJson(QJsonDocument::Compact);
    if (mergedBytes.size() > kMaximumStoreBytes)
        return fail(QStringLiteral("本地状态总大小超过 8 MiB 上限。"));

    QSaveFile file(m_filePath);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(mergedBytes) != mergedBytes.size()
        || !file.flush() || !file.commit()) {
        file.cancelWriting();
        return fail(QStringLiteral("写入本地状态文件失败，原文件已保留。"));
    }
    if (mergedOutput != nullptr) *mergedOutput = merged;
    return true;
}

void LauncherLocalStore::setError(const QString& message)
{
    if (m_error == message) return;
    m_error = message;
    emit errorChanged();
    if (!message.isEmpty()) emit storeError(message);
}
