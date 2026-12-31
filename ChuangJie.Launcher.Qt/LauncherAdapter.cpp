#include "LauncherAdapter.hpp"

#include "LauncherLocalStore.hpp"
#include "LauncherProtocol.hpp"

#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QThread>
#include <QUrl>

#include <algorithm>

namespace {
QString stringValue(const QVariantMap& map, const QString& key)
{
    const QVariant value = map.value(key);
    return value.isValid() && !value.isNull() ? value.toString() : QString{};
}
bool boolValue(const QVariantMap& map, const QString& key)
{
    return map.value(key).toBool();
}
QStringList stringListValue(const QVariant& value)
{
    if (value.metaType().id() == QMetaType::QStringList) return value.toStringList();
    QStringList lines;
    if (value.metaType().id() == QMetaType::QVariantList) {
        for (const QVariant& line : value.toList()) lines.append(line.toString());
    }
    return lines;
}
bool isValidTheme(const QString& theme)
{
    static const QStringList valid = {
        QStringLiteral("gold"), QStringLiteral("dark"), QStringLiteral("graphite"),
        QStringLiteral("ink"), QStringLiteral("aurora"), QStringLiteral("nebula"),
    };
    return valid.contains(theme.trimmed().toLower());
}
bool isKnownTheme(const QString& theme)
{
    // Light was retired; stored values still resolve to Gold when a snapshot
    // reports them so older configurations keep working.
    return isValidTheme(theme) || theme.trimmed().compare(QStringLiteral("light"), Qt::CaseInsensitive) == 0;
}
QString canonicalTheme(const QString& theme)
{
    const QString value = theme.trimmed().toLower();
    return value == QStringLiteral("aurora") || value == QStringLiteral("nebula")
        ? value : QStringLiteral("gold");
}
bool isStringOrNull(const QVariant& value)
{
    return !value.isValid() || value.isNull() || value.metaType().id() == QMetaType::QString;
}
bool isBoolean(const QVariant& value)
{
    return value.metaType().id() == QMetaType::Bool;
}
bool isFiniteNumber(const QVariant& value, double minimum, double maximum)
{
    bool ok = false;
    const double number = value.toDouble(&ok);
    return ok && std::isfinite(number) && number >= minimum && number <= maximum;
}
bool validMirrorAddress(const QString& address)
{
    if (address.isEmpty() || address.size() > 512 || address.contains(QLatin1Char(' '))
        || address.contains(QLatin1Char('\\')) || address.contains(QLatin1Char('?'))
        || address.contains(QLatin1Char('#'))) return false;
    const QUrl url(address, QUrl::StrictMode);
    return url.isValid() && url.scheme() == QStringLiteral("https") && !url.host().isEmpty()
        && url.userInfo().isEmpty() && url.query().isEmpty() && url.fragment().isEmpty()
        && !QHostAddress(url.host()).isLoopback();
}
bool hasUnsupportedReparsePoint(const QString& path)
{
    QString candidate = QFileInfo(path).absoluteFilePath();
    while (!candidate.isEmpty()) {
        const QFileInfo info(candidate);
        if ((info.exists() || info.isSymLink()) && (info.isSymLink() || info.isJunction()))
            return true;
        const QString parent = info.absolutePath();
        if (parent == candidate) break;
        candidate = parent;
    }
    return false;
}
QUrl localFileUrl(const QVariant& value)
{
    if (value.metaType().id() == QMetaType::QUrl) return value.toUrl();
    if (value.metaType().id() == QMetaType::QString)
        return QUrl::fromEncoded(value.toString().toUtf8(), QUrl::StrictMode);
    return {};
}
bool validLocalFileUrl(const QVariant& value, QString& localPath)
{
    const QUrl url = localFileUrl(value);
    if (!url.isValid() || !url.isLocalFile() || !url.host().isEmpty()
        || !url.userInfo().isEmpty() || !url.query().isEmpty() || !url.fragment().isEmpty()) return false;
    const QFileInfo info(url.toLocalFile());
    if (!info.exists() || !info.isFile() || hasUnsupportedReparsePoint(info.absoluteFilePath())) return false;
    localPath = info.absoluteFilePath();
    return true;
}
}

LauncherLogModel::LauncherLogModel(QObject* parent) : QAbstractListModel(parent) {}
int LauncherLogModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : m_lines.size(); }
QVariant LauncherLogModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_lines.size()) return {};
    if (role == Qt::DisplayRole || role == LineRole) return m_lines.at(index.row());
    return {};
}
QHash<int, QByteArray> LauncherLogModel::roleNames() const { return {{LineRole, "line"}}; }
void LauncherLogModel::replace(const QStringList& lines)
{
    beginResetModel();
    m_lines = lines;
    if (m_lines.size() > 4000) m_lines = m_lines.mid(m_lines.size() - 4000);
    endResetModel();
}
void LauncherLogModel::append(const QString& line)
{
    if (m_lines.size() >= 4000) {
        constexpr int batchSize = 1000;
        beginRemoveRows({}, 0, batchSize - 1);
        m_lines.remove(0, batchSize);
        endRemoveRows();
    }
    const int row = m_lines.size();
    beginInsertRows({}, row, row);
    m_lines.append(line);
    endInsertRows();
}
QStringList LauncherLogModel::lines() const { return m_lines; }

LauncherAdapter::LauncherAdapter(LauncherBackend& backend, LauncherLocalStore* localStore,
                                 LauncherMediaBridge* mediaBridge, QObject* parent)
    : QObject(parent), m_backend(backend), m_localStore(localStore),
      m_mediaBridge(mediaBridge), m_logs(this)
{
    Q_ASSERT(backend.thread() == thread());
    connect(&m_backend, &LauncherBackend::eventReceived, this, &LauncherAdapter::replayEvent);
    connect(&m_backend, &LauncherBackend::shutdownComplete, this, [this] {
        if (m_closing) setShutdownComplete(true);
    });
}
QString LauncherAdapter::launchState() const { return m_launchState; }
QString LauncherAdapter::status() const { return m_status; }
bool LauncherAdapter::running() const noexcept { return m_running; }
bool LauncherAdapter::taskBusy() const noexcept { return m_taskBusy; }
QString LauncherAdapter::comfyAddress() const { return m_comfyAddress; }
QString LauncherAdapter::currentProfileId() const { return m_currentProfileId; }
QString LauncherAdapter::environmentName() const { return m_environmentName; }
QString LauncherAdapter::theme() const { return m_theme; }
QVariantMap LauncherAdapter::progress() const { return m_progress; }
QString LauncherAdapter::errorText() const { return m_errorText; }
bool LauncherAdapter::canStart() const noexcept { return m_snapshotReceived && !m_closing && !m_taskBusy && !m_currentProfileId.isEmpty() && (m_launchState == QStringLiteral("Stopped") || m_launchState == QStringLiteral("Failed")); }
bool LauncherAdapter::canStop() const noexcept { return !m_closing && (m_running || m_launchState == QStringLiteral("Starting")); }
bool LauncherAdapter::canCancel() const noexcept { return !m_closing && m_progress.value(QStringLiteral("cancellable")).toBool() && !m_progress.value(QStringLiteral("operation")).toString().isEmpty(); }
QAbstractItemModel* LauncherAdapter::logs() noexcept { return &m_logs; }
bool LauncherAdapter::closing() const noexcept { return m_closing; }
bool LauncherAdapter::shutdownComplete() const noexcept { return m_shutdownComplete; }
QVariantMap LauncherAdapter::snapshot() const { return m_snapshot; }
QString LauncherAdapter::backendLabel() const { return m_backend.label(); }
QObject* LauncherAdapter::localStore() const { return m_localStore; }
LauncherMediaBridge* LauncherAdapter::mediaBridge() const { return m_mediaBridge; }
bool LauncherAdapter::onBackendThread() const noexcept
{
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(QThread::currentThread() == m_backend.thread());
    return QThread::currentThread() == thread() && QThread::currentThread() == m_backend.thread();
}
void LauncherAdapter::initialize()
{
    if (!onBackendThread() || m_initialized || m_closing) return;
    m_initialized = true;
    m_backend.requestSnapshot();
}
bool LauncherAdapter::ingestRawJson(const QByteArray& json)
{
    QString command;
    QString error;
    QVariantMap payload;
    if (!LauncherProtocol::parseEnvelope(json, command, payload, error)) {
        showToast(error, true, QStringLiteral("invalid_payload"));
        return false;
    }
    return sendCommand(command, payload);
}
bool LauncherAdapter::sendCommand(const QString& command, const QVariantMap& payload)
{
    if (!onBackendThread() || m_closing) return false;
    const QJsonObject envelope{{QStringLiteral("command"), command}, {QStringLiteral("payload"), QJsonObject::fromVariantMap(payload)}};
    QString parsedCommand;
    QString error;
    QVariantMap parsedPayload;
    if (!LauncherProtocol::parseEnvelope(QJsonDocument(envelope).toJson(QJsonDocument::Compact), parsedCommand, parsedPayload, error)) {
        showToast(error, true, QStringLiteral("invalid_payload"),
                  payload.value(QStringLiteral("requestId")).toString());
        return false;
    }
    const QVariant profileValue = payload.value(QStringLiteral("profileId"));
    if (payload.contains(QStringLiteral("profileId")) && !profileValue.isNull()
        && profileValue.toString() != m_currentProfileId) {
        showToast(QStringLiteral("当前环境已切换，请刷新页面后重试。"), true, QStringLiteral("identity_mismatch"), payload.value(QStringLiteral("requestId")).toString());
        return false;
    }
    if (command == QStringLiteral("window.close")) {
        requestShutdown();
        return true;
    }
    if (command == QStringLiteral("window.minimize") || command == QStringLiteral("window.maximize")
        || command == QStringLiteral("window.drag")) {
        emit windowActionRequested(command.mid(7));
        return true;
    }
    if (m_environmentSwitching && command != QStringLiteral("environment.select")) {
        showToast(QStringLiteral("正在切换环境，请稍候再操作。"), true, QStringLiteral("environment_switching"), payload.value(QStringLiteral("requestId")).toString());
        return false;
    }
    if (command == QStringLiteral("models.move") || command == QStringLiteral("tela.importAsset")) {
        showToast(QStringLiteral("此操作需要通过本地文件通道提交。"), true, QStringLiteral("file_channel_required"), payload.value(QStringLiteral("requestId")).toString());
        return false;
    }
    if (!validateCommandPayload(command, payload)) return false;
    QVariantMap effectivePayload = payload;
    if (command == QStringLiteral("console.save") && payload.contains(QStringLiteral("destination"))) {
        const QString field = QStringLiteral("destination");
        effectivePayload.insert(field, localFileUrl(payload.value(field)).toString(QUrl::FullyEncoded));
    }
    if (command == QStringLiteral("environment.exportSnapshot")) {
        for (const QString& field : {QStringLiteral("destination"), QStringLiteral("snapshotPath")}) {
            if (payload.contains(field) && !payload.value(field).isNull()) {
                effectivePayload.insert(field,
                    QDir::cleanPath(localFileUrl(payload.value(field)).toLocalFile()));
            }
        }
    }
    if (command == QStringLiteral("packages.installWheel")) {
        for (const QString& field : {QStringLiteral("path"), QStringLiteral("wheelPath")}) {
            if (payload.contains(field) && !payload.value(field).isNull()) {
                effectivePayload.insert(field,
                    QDir::cleanPath(localFileUrl(payload.value(field)).toLocalFile()));
            }
        }
    }
    if (command == QStringLiteral("settings.setTheme"))
        effectivePayload.insert(QStringLiteral("theme"), canonicalTheme(stringValue(payload, QStringLiteral("theme"))));
    if (command == QStringLiteral("environment.select")) {
        m_environmentSwitching = true;
        m_snapshot.insert(QStringLiteral("switchingEnvironment"), true);
        emit snapshotChanged();
        emit eventReceived({{QStringLiteral("type"), QStringLiteral("environmentSwitching")},
                            {QStringLiteral("profileId"), stringValue(payload, QStringLiteral("id"))}});
    }
    m_backend.execute(command, effectivePayload);
    return true;
}
bool LauncherAdapter::submitFiles(const QString& command, const QVariantMap& payload, const QVariantList& urls)
{
    if (!onBackendThread() || m_closing) return false;
    if (command != QStringLiteral("models.move") && command != QStringLiteral("tela.importAsset")) {
        showToast(QStringLiteral("本地文件通道不支持此命令。"), true, QStringLiteral("file_channel_unsupported"));
        return false;
    }
    if (!LauncherProtocol::isAllowedCommand(command)) {
        showToast(QStringLiteral("页面操作命令未授权。"), true, QStringLiteral("invalid_payload"));
        return false;
    }
    const QJsonObject envelope{{QStringLiteral("command"), command}, {QStringLiteral("payload"), QJsonObject::fromVariantMap(payload)}};
    QString parsedCommand;
    QString error;
    QVariantMap parsedPayload;
    if (!LauncherProtocol::parseEnvelope(QJsonDocument(envelope).toJson(QJsonDocument::Compact), parsedCommand, parsedPayload, error)) {
        showToast(error, true, QStringLiteral("invalid_payload"));
        return false;
    }
    const int maximumFiles = command == QStringLiteral("models.move") ? 100 : 16;
    if (urls.isEmpty() || urls.size() > maximumFiles) {
        showToast(command == QStringLiteral("models.move") ? QStringLiteral("每次请提交 1 到 100 个模型文件。") : QStringLiteral("每次请提交 1 到 16 个 Tela 素材文件。"), true, QStringLiteral("invalid_payload"));
        return false;
    }
    if (payload.contains(QStringLiteral("profileId")) && payload.value(QStringLiteral("profileId")).toString() != m_currentProfileId) {
        showToast(QStringLiteral("当前环境已切换，请刷新页面后重试。"), true, QStringLiteral("identity_mismatch"), payload.value(QStringLiteral("requestId")).toString());
        return false;
    }
    if (command == QStringLiteral("models.move")
        && payload.value(QStringLiteral("environmentId")).toString() != m_currentProfileId) {
        showToast(QStringLiteral("模型文件所属环境已切换，请刷新页面后重试。"), true, QStringLiteral("identity_mismatch"));
        return false;
    }
    if (m_environmentSwitching) {
        showToast(QStringLiteral("正在切换环境，请稍候再操作。"), true, QStringLiteral("environment_switching"), payload.value(QStringLiteral("requestId")).toString());
        return false;
    }
    if (!validateFileCommandPayload(command, payload)) return false;

    QStringList paths;
    paths.reserve(urls.size());
    qint64 totalBytes = 0;
    for (const QVariant& value : urls) {
        QString path;
        if (!validLocalFileUrl(value, path)) {
            showToast(QStringLiteral("仅接受存在且不含链接路径的本地文件 URL。"), true, QStringLiteral("invalid_file"));
            return false;
        }
        if (command == QStringLiteral("models.move")) {
            static const QSet<QString> extensions = {QStringLiteral(".safetensors"), QStringLiteral(".ckpt"), QStringLiteral(".pt"), QStringLiteral(".pt2"), QStringLiteral(".pth"), QStringLiteral(".bin"), QStringLiteral(".pkl"), QStringLiteral(".sft"), QStringLiteral(".gguf")};
            if (!extensions.contains(QFileInfo(path).suffix().prepend(QLatin1Char('.')).toLower())) {
                showToast(QStringLiteral("只支持直接拖入本地模型文件。"), true, QStringLiteral("invalid_file"));
                return false;
            }
        } else {
            static const QSet<QString> extensions = {QStringLiteral(".png"), QStringLiteral(".jpg"), QStringLiteral(".jpeg"), QStringLiteral(".webp"), QStringLiteral(".gif"), QStringLiteral(".bmp"), QStringLiteral(".avif"), QStringLiteral(".mp4"), QStringLiteral(".webm"), QStringLiteral(".mov"), QStringLiteral(".wav"), QStringLiteral(".mp3"), QStringLiteral(".m4a"), QStringLiteral(".flac")};
            const QFileInfo info(path);
            if (!extensions.contains(info.suffix().prepend(QLatin1Char('.')).toLower()) || info.size() <= 0 || info.size() > 1024LL * 1024 * 1024) {
                showToast(QStringLiteral("Tela 素材类型或文件大小无效。"), true, QStringLiteral("invalid_file"));
                return false;
            }
            totalBytes += info.size();
        }
        paths.append(path);
    }
    if (command == QStringLiteral("tela.importAsset") && totalBytes > 2LL * 1024 * 1024 * 1024) {
        showToast(QStringLiteral("一次最多提交 2 GB 的 Tela 素材。"), true, QStringLiteral("invalid_file"));
        return false;
    }
    m_backend.submitFiles(command, payload, paths);
    return true;
}
void LauncherAdapter::requestShutdown()
{
    if (!onBackendThread() || m_closing) return;
    setClosing(true);
    m_backend.requestShutdown();
}
void LauncherAdapter::replayEvent(const QVariantMap& event)
{
    if (!onBackendThread() || !event.contains(QStringLiteral("type"))) return;
    const QString type = stringValue(event, QStringLiteral("type"));
    if (type == QStringLiteral("environmentSwitching")) {
        m_environmentSwitching = true;
        m_snapshot.insert(QStringLiteral("switchingEnvironment"), true);
        emit snapshotChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("environmentSelected")
               || type == QStringLiteral("environmentRejected")) {
        m_environmentSwitching = false;
        m_snapshot.insert(QStringLiteral("switchingEnvironment"), false);
        if (type == QStringLiteral("environmentSelected")) {
            const QString profileId = stringValue(event, QStringLiteral("profileId"));
            if (!profileId.isEmpty() && profileId != m_currentProfileId) {
                m_currentProfileId = profileId;
                emit currentProfileIdChanged();
            }
        }
        emit snapshotChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("environmentCreated")) {
        m_environmentSwitching = false;
        m_snapshot.insert(QStringLiteral("switchingEnvironment"), false);
        if (event.value(QStringLiteral("ok")).toBool()) {
            const QString profileId = stringValue(event, QStringLiteral("profileId"));
            if (!profileId.isEmpty() && profileId != m_currentProfileId) {
                m_currentProfileId = profileId;
                emit currentProfileIdChanged();
            }
            const QVariant profileValue = event.value(QStringLiteral("profile"));
            if (profileValue.metaType().id() == QMetaType::QVariantMap) {
                const QVariantMap profile = profileValue.toMap();
                const QString name = stringValue(profile, QStringLiteral("name"));
                if (!name.isEmpty() && name != m_environmentName) {
                    m_environmentName = name;
                    emit environmentNameChanged();
                }
            }
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else if (type == QStringLiteral("settingSaved")) {
        if (!stringValue(event, QStringLiteral("editId")).isEmpty()) emit eventReceived(event);
    } else if (type == QStringLiteral("settingRejected")) {
        emit eventReceived(event);
    } else if (type == QStringLiteral("environmentSaved")) {
        if (!stringValue(event, QStringLiteral("editId")).isEmpty()) emit eventReceived(event);
    } else if (type == QStringLiteral("snapshot")) {
        const QVariant stateValue = event.value(QStringLiteral("state"));
        if (stateValue.metaType().id() == QMetaType::QVariantMap) applySnapshot(stateValue.toMap());
    } else if (type == QStringLiteral("status")) {
        applyStatus(event);
    } else if (type == QStringLiteral("progress")) {
        const bool oldCanCancel = canCancel();
        m_progress = event;
        m_progress.remove(QStringLiteral("type"));
        m_snapshot.insert(QStringLiteral("progress"), m_progress);
        emit progressChanged();
        emit snapshotChanged();
        if (oldCanCancel != canCancel()) emit canCancelChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("progressDone")) {
        const QString operation = stringValue(event, QStringLiteral("operation"));
        if (!operation.isEmpty() && operation != m_progress.value(QStringLiteral("operation")).toString()) return;
        const bool oldCanCancel = canCancel();
        m_progress.clear();
        m_snapshot.insert(QStringLiteral("progress"), m_progress);
        emit progressChanged();
        emit snapshotChanged();
        if (oldCanCancel != canCancel()) emit canCancelChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("log")) {
        const QVariant line = event.value(QStringLiteral("line"));
        if (line.metaType().id() == QMetaType::QString) {
            m_logs.append(line.toString());
            m_snapshot.insert(QStringLiteral("logs"), QVariant::fromValue(m_logs.lines()));
            emit snapshotChanged();
            emit eventReceived(event);
        }
    } else if (type == QStringLiteral("logs")) {
        QStringList lines = stringListValue(event.value(QStringLiteral("logs")));
        m_logs.replace(lines);
        m_snapshot.insert(QStringLiteral("logs"), QVariant::fromValue(m_logs.lines()));
        emit snapshotChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("launcherUpdate")) {
        m_snapshot.insert(QStringLiteral("launcherUpdate"), event);
        emit snapshotChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("extensions")) {
        if (event.contains(QStringLiteral("extensions"))) {
            m_snapshot.insert(QStringLiteral("extensions"),
                              event.value(QStringLiteral("extensions")));
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else if (type == QStringLiteral("components")) {
        const QString component = stringValue(event, QStringLiteral("component"));
        if (!component.isEmpty()) {
            QVariantMap pages = m_snapshot.value(QStringLiteral("componentPages")).toMap();
            pages.insert(component, event);
            m_snapshot.insert(QStringLiteral("componentPages"), pages);
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else if (type == QStringLiteral("versions") || type == QStringLiteral("kernelVersions")) {
        if (event.contains(QStringLiteral("items"))) {
            m_snapshot.insert(QStringLiteral("versions"), event.value(QStringLiteral("items")));
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else if (type == QStringLiteral("plugins")) {
        if (event.contains(QStringLiteral("plugins"))) {
            m_snapshot.insert(QStringLiteral("plugins"), event.value(QStringLiteral("plugins")));
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else if (type == QStringLiteral("packages")) {
        if (event.contains(QStringLiteral("packages"))) {
            m_snapshot.insert(QStringLiteral("packages"), event.value(QStringLiteral("packages")));
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else if (type == QStringLiteral("diagnostics")) {
        if (event.contains(QStringLiteral("items"))) {
            m_snapshot.insert(QStringLiteral("diagnostics"), event.value(QStringLiteral("items")));
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else if (type == QStringLiteral("attention")) {
        m_snapshot.insert(QStringLiteral("attention"), event);
        emit snapshotChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("environmentSnapshot")) {
        m_snapshot.insert(QStringLiteral("environmentSnapshot"), event);
        emit snapshotChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("mirrorResults") || type == QStringLiteral("mirrorDone")) {
        const QVariant samples = event.contains(QStringLiteral("samples"))
            ? event.value(QStringLiteral("samples"))
            : event.value(QStringLiteral("results"));
        m_snapshot.insert(QStringLiteral("mirrorSamples"), samples);
        emit snapshotChanged();
        emit eventReceived(event);
    } else if (type == QStringLiteral("toast")) {
        const QString message = stringValue(event, QStringLiteral("message"));
        const QString severity = stringValue(event, QStringLiteral("severity"));
        const QString nextError = severity == QStringLiteral("info")
            ? QString{} : (message.isEmpty() ? m_errorText : message);
        if (m_errorText != nextError) {
            m_errorText = nextError;
            emit errorTextChanged();
            m_snapshot.insert(QStringLiteral("errorText"), m_errorText);
            emit snapshotChanged();
        }
        emit eventReceived(event);
    } else {
        emit eventReceived(event);
    }
}
void LauncherAdapter::applySnapshot(const QVariantMap& state)
{
    const bool previousCanStart = canStart();
    const bool previousCanStop = canStop();
    const bool previousCanCancel = canCancel();
    for (auto it = state.begin(); it != state.end(); ++it) m_snapshot.insert(it.key(), it.value());
    applyRuntimeState(state);
    const QString profileId = stringValue(state, QStringLiteral("currentProfileId"));
    if (state.contains(QStringLiteral("currentProfileId")) && profileId != m_currentProfileId) {
        m_currentProfileId = profileId;
        emit currentProfileIdChanged();
    }
    QVariantMap environment = state.value(QStringLiteral("environment")).toMap();
    const QString newEnvironmentName = stringValue(environment, QStringLiteral("name"));
    if (state.contains(QStringLiteral("environment")) && newEnvironmentName != m_environmentName) {
        m_environmentName = newEnvironmentName;
        emit environmentNameChanged();
    }
    m_snapshotReceived = true;
    const QString reportedTheme = stringValue(state, QStringLiteral("theme"));
    if (state.contains(QStringLiteral("theme")) && isKnownTheme(reportedTheme)) {
        const QString newTheme = canonicalTheme(reportedTheme);
        m_snapshot.insert(QStringLiteral("theme"), newTheme);
        if (newTheme != m_theme) {
            m_theme = newTheme;
            emit themeChanged();
        }
    }
    if (state.contains(QStringLiteral("progress"))) {
        m_progress = state.value(QStringLiteral("progress")).toMap();
        m_snapshot.insert(QStringLiteral("progress"), m_progress);
        emit progressChanged();
    }
    if (state.contains(QStringLiteral("errorText"))) {
        const QString value = stringValue(state, QStringLiteral("errorText"));
        if (m_errorText != value) { m_errorText = value; emit errorTextChanged(); }
    }
    if (state.contains(QStringLiteral("logs"))) {
        QStringList lines = stringListValue(state.value(QStringLiteral("logs")));
        m_logs.replace(lines);
        m_snapshot.insert(QStringLiteral("logs"), QVariant::fromValue(m_logs.lines()));
    }
    emit snapshotChanged();
    updateDerivedSignals(previousCanStart, previousCanStop, previousCanCancel);
    emit eventReceived({{QStringLiteral("type"), QStringLiteral("snapshot")}, {QStringLiteral("state"), state}});
}
void LauncherAdapter::applyStatus(const QVariantMap& event)
{
    const bool previousCanStart = canStart();
    const bool previousCanStop = canStop();
    const bool previousCanCancel = canCancel();
    QVariantMap normalized = event;
    normalized.insert(QStringLiteral("status"), stringValue(event, QStringLiteral("message")));
    applyRuntimeState(normalized);
    emit snapshotChanged();
    updateDerivedSignals(previousCanStart, previousCanStop, previousCanCancel);
    emit eventReceived(event);
}
void LauncherAdapter::applyRuntimeState(const QVariantMap& state)
{
    if (state.contains(QStringLiteral("launchState"))) {
        const QString value = stringValue(state, QStringLiteral("launchState"));
        const bool valid = value == QStringLiteral("Stopped") || value == QStringLiteral("Starting")
            || value == QStringLiteral("Running") || value == QStringLiteral("Stopping") || value == QStringLiteral("Failed");
        if (valid && m_launchState != value) { m_launchState = value; emit launchStateChanged(); }
        if (valid && (value == QStringLiteral("Starting") || value == QStringLiteral("Running"))
            && !m_errorText.isEmpty()) {
            m_errorText.clear();
            m_snapshot.insert(QStringLiteral("errorText"), m_errorText);
            emit errorTextChanged();
        }
    }
    if (state.contains(QStringLiteral("status"))) {
        const QString value = stringValue(state, QStringLiteral("status"));
        if (m_status != value) { m_status = value; emit statusChanged(); }
    }
    if (m_launchState == QStringLiteral("Failed") && !m_status.isEmpty() && m_errorText.isEmpty()) {
        m_errorText = m_status;
        m_snapshot.insert(QStringLiteral("errorText"), m_errorText);
        emit errorTextChanged();
    }
    if (state.contains(QStringLiteral("running"))) {
        const bool value = boolValue(state, QStringLiteral("running"));
        if (m_running != value) { m_running = value; emit runningChanged(); }
    } else if (state.contains(QStringLiteral("launchState"))) {
        const bool value = m_launchState == QStringLiteral("Running");
        if (m_running != value) { m_running = value; emit runningChanged(); }
    }
    if (state.contains(QStringLiteral("taskBusy"))) {
        const bool value = boolValue(state, QStringLiteral("taskBusy"));
        if (m_taskBusy != value) { m_taskBusy = value; emit taskBusyChanged(); }
    }
    if (state.contains(QStringLiteral("comfyAddress"))) {
        const QString value = stringValue(state, QStringLiteral("comfyAddress"));
        if (m_comfyAddress != value) { m_comfyAddress = value; emit comfyAddressChanged(); }
    }
    m_snapshot.insert(QStringLiteral("status"), m_status);
    m_snapshot.insert(QStringLiteral("running"), m_running);
    m_snapshot.insert(QStringLiteral("launchState"), m_launchState);
    m_snapshot.insert(QStringLiteral("taskBusy"), m_taskBusy);
    m_snapshot.insert(QStringLiteral("comfyAddress"), m_comfyAddress.isEmpty() ? QVariant{} : QVariant(m_comfyAddress));
}
void LauncherAdapter::showToast(const QString& message, bool isError, const QString& code,
                                const QString& requestId)
{
    QVariantMap event{{QStringLiteral("type"), QStringLiteral("toast")},
                      {QStringLiteral("severity"), isError ? QStringLiteral("error") : QStringLiteral("info")},
                      {QStringLiteral("message"), message}};
    if (!code.isEmpty()) event.insert(QStringLiteral("code"), code);
    if (!requestId.isEmpty()) event.insert(QStringLiteral("requestId"), requestId);
    replayEvent(event);
}

bool LauncherAdapter::validateCommandPayload(const QString& command, const QVariantMap& payload)
{
    const auto reject = [this, &payload](const QString& message) {
        showToast(message, true, QStringLiteral("invalid_payload"),
                  payload.value(QStringLiteral("requestId")).toString());
        return false;
    };
    const auto stringField = [&](const QString& name, int maximum = 512, bool required = false) {
        if (!payload.contains(name)) return !required;
        const QVariant value = payload.value(name);
        if (!isStringOrNull(value)) return false;
        const QString text = value.toString().trimmed();
        return (!required || !text.isEmpty()) && text.size() <= maximum;
    };
    const auto boolField = [&](const QString& name, bool required = false) {
        if (!payload.contains(name)) return !required;
        return isBoolean(payload.value(name));
    };

    if (command == QStringLiteral("settings.setTheme")) {
        const QString theme = stringValue(payload, QStringLiteral("theme"));
        return isValidTheme(theme) ? true : reject(QStringLiteral("主题值无效。"));
    }
    if (command == QStringLiteral("console.save") && payload.contains(QStringLiteral("destination"))) {
        const QUrl url = localFileUrl(payload.value(QStringLiteral("destination")));
        const QString path = url.toLocalFile();
        const QFileInfo info(path);
        if (!url.isValid() || !url.isLocalFile() || path.size() > 4096 || !url.host().isEmpty() || url.hasQuery()
            || url.hasFragment() || !url.userInfo().isEmpty() || path.startsWith(QStringLiteral("//"))
            || !info.isAbsolute() || info.suffix().compare(QStringLiteral("log"), Qt::CaseInsensitive) != 0
            || info.fileName().contains(QLatin1Char(':')) || !info.absoluteDir().exists()
            || info.isDir() || hasUnsupportedReparsePoint(path)) {
            return reject(QStringLiteral("请选择本地日志文件（.log）。"));
        }
        return true;
    }
    if (command == QStringLiteral("settings.setValue")) {
        const QString scope = stringValue(payload, QStringLiteral("scope"));
        const QString name = stringValue(payload, QStringLiteral("name"));
        const QVariant value = payload.value(QStringLiteral("value"));
        if (!payload.contains(QStringLiteral("value")))
            return reject(QStringLiteral("设置值缺失。"));
        if (payload.contains(QStringLiteral("editId")) && !stringField(QStringLiteral("editId"), 160))
            return reject(QStringLiteral("编辑标识无效。"));
        if (scope == QStringLiteral("launch")
            && !stringField(QStringLiteral("profileId"), 128, true))
            return reject(QStringLiteral("环境标识无效。"));
        if (scope == QStringLiteral("app")) {
            static const QStringList flags = {QStringLiteral("autoOpenBrowser"), QStringLiteral("autoUpdatePlugins")};
            static const QStringList texts = {QStringLiteral("browserPath"), QStringLiteral("proxyAddress"),
                                              QStringLiteral("pipIndexUrl"), QStringLiteral("gitMirrorPrefix"),
                                              QStringLiteral("huggingFaceEndpoint")};
            if (flags.contains(name)) return isBoolean(value) ? true : reject(QStringLiteral("该设置必须为布尔值。"));
            if (texts.contains(name)) {
                if (!isStringOrNull(value) || value.toString().size() > 2048)
                    return reject(QStringLiteral("该设置必须为文本。"));
                if (name == QStringLiteral("pipIndexUrl")) {
                    const QString url = value.toString().trimmed();
                    if (!url.isEmpty() && !validMirrorAddress(url))
                        return reject(QStringLiteral("pip 源必须为有效 HTTPS 地址。"));
                }
                return true;
            }
            if (name == QStringLiteral("launchDestination")) {
                return isStringOrNull(value)
                    && (value.toString() == QStringLiteral("canvas") || value.toString() == QStringLiteral("browser"))
                    ? true : reject(QStringLiteral("启动目的地必须是画布或浏览器。"));
            }
            return reject(QStringLiteral("未知的启动器设置。"));
        }
        if (scope == QStringLiteral("launch")) {
            static const QStringList booleans = {
                QStringLiteral("disableCudaMalloc"), QStringLiteral("disableSmartMemory"),
                QStringLiteral("deterministic"), QStringLiteral("enableCors"),
                QStringLiteral("disableCustomNodes")};
            static const QStringList texts = {
                QStringLiteral("device"), QStringLiteral("vramMode"), QStringLiteral("attention"),
                QStringLiteral("precision"), QStringLiteral("previewMethod"), QStringLiteral("vaePrecision"),
                QStringLiteral("unetPrecision"), QStringLiteral("host"), QStringLiteral("extraModelPaths"),
                QStringLiteral("inputDirectory"), QStringLiteral("outputDirectory"),
                QStringLiteral("tempDirectory"), QStringLiteral("extraArguments")};
            if (booleans.contains(name))
                return isBoolean(value) ? true : reject(QStringLiteral("该启动选项必须为布尔值。"));
            if (name == QStringLiteral("port")) {
                bool ok = false;
                const int port = isStringOrNull(value) ? value.toString().trimmed().toInt(&ok) : 0;
                return ok && port >= 1 && port <= 65535
                    ? true : reject(QStringLiteral("服务端口必须是 1 到 65535 之间的数字。"));
            }
            if (texts.contains(name))
                return isStringOrNull(value) && value.toString().size() <= 8192
                    ? true : reject(QStringLiteral("该启动选项必须为文本。"));
            return reject(QStringLiteral("未知的 ComfyUI 启动设置。"));
        }
        return reject(QStringLiteral("设置范围无效。"));
    }
    if (command == QStringLiteral("mirrors.save")) {
        static const QHash<QString, QStringList> choices = {
            {QStringLiteral("git"), {QStringLiteral("auto"), QStringLiteral("official"),
                                     QStringLiteral("proxy"), QStringLiteral("fast")}},
            {QStringLiteral("files"), {QStringLiteral("auto"), QStringLiteral("official"),
                                       QStringLiteral("proxy"), QStringLiteral("fast")}},
            {QStringLiteral("plugins"), {QStringLiteral("auto"), QStringLiteral("official"),
                                         QStringLiteral("proxy"), QStringLiteral("fast")}},
            {QStringLiteral("launcher"), {QStringLiteral("auto"), QStringLiteral("official"),
                                          QStringLiteral("proxy"), QStringLiteral("fast")}},
            {QStringLiteral("kernel"), {QStringLiteral("auto"), QStringLiteral("official"),
                                        QStringLiteral("proxy"), QStringLiteral("fast"),
                                        QStringLiteral("jihulab")}},
            {QStringLiteral("torch"), {QStringLiteral("auto"), QStringLiteral("official"),
                                       QStringLiteral("nju"), QStringLiteral("ali")}},
            {QStringLiteral("cuda"), {QStringLiteral("auto"), QStringLiteral("official"),
                                      QStringLiteral("nju"), QStringLiteral("ali")}},
            {QStringLiteral("models"), {QStringLiteral("auto"), QStringLiteral("official"),
                                        QStringLiteral("hf")}},
            {QStringLiteral("python"), {QStringLiteral("auto"), QStringLiteral("official"),
                                        QStringLiteral("huawei"), QStringLiteral("npm")}},
            {QStringLiteral("pip"), {QStringLiteral("auto"), QStringLiteral("official"),
                                     QStringLiteral("tsinghua"), QStringLiteral("ali"),
                                     QStringLiteral("ustc"), QStringLiteral("huawei"),
                                     QStringLiteral("tencent")}},
        };
        const QString id = stringValue(payload, QStringLiteral("id"));
        const QString choice = stringValue(payload, QStringLiteral("choice"));
        if (!choices.contains(id) || choice.isEmpty() || choice.size() > 512)
            return reject(QStringLiteral("镜像通道或选项无效。"));
        if (!choices.value(id).contains(choice)) {
            if (!validMirrorAddress(choice))
                return reject(QStringLiteral("自定义镜像必须是有效 HTTPS 地址。"));
        }
        return true;
    }
    if (command == QStringLiteral("mirrors.test")) {
        if (!payload.contains(QStringLiteral("ids"))) return true;
        if (payload.value(QStringLiteral("ids")).metaType().id() != QMetaType::QVariantList)
            return reject(QStringLiteral("镜像测试请求格式无效。"));
        const QVariantList ids = payload.value(QStringLiteral("ids")).toList();
        if (ids.size() > 16) return reject(QStringLiteral("镜像测试通道过多。"));
        for (const QVariant& id : ids)
            if (id.metaType().id() != QMetaType::QString) return reject(QStringLiteral("镜像测试请求格式无效。"));
        return true;
    }
    if (command == QStringLiteral("environment.select")) {
        return stringField(QStringLiteral("id"), 128, true)
            ? true : reject(QStringLiteral("所选环境标识无效。"));
    }
    if (command == QStringLiteral("environment.save")) {
        if (!stringField(QStringLiteral("profileId"), 128, true))
            return reject(QStringLiteral("环境标识无效。"));
        for (const QString& field : {QStringLiteral("comfyPath"), QStringLiteral("rootPath"),
                                     QStringLiteral("pythonPath"), QStringLiteral("gitPath")}) {
            if (payload.contains(field) && (!isStringOrNull(payload.value(field)) || payload.value(field).toString().size() > 4096))
                return reject(QStringLiteral("环境路径字段无效。"));
        }
        if (payload.contains(QStringLiteral("editId")) && !stringField(QStringLiteral("editId"), 160))
            return reject(QStringLiteral("编辑标识无效。"));
        return true;
    }
    if (command == QStringLiteral("environment.remove")) {
        return stringField(QStringLiteral("profileId"), 128, true)
            ? true : reject(QStringLiteral("环境标识无效。"));
    }
    if (command == QStringLiteral("environment.create")) {
        return stringField(QStringLiteral("path"), 4096, true)
            && stringField(QStringLiteral("name"), 256)
            && stringField(QStringLiteral("python"), 4096)
            && stringField(QStringLiteral("git"), 4096)
            && stringField(QStringLiteral("repository"), 4096)
            ? true : reject(QStringLiteral("新建环境参数无效。"));
    }
    if (command == QStringLiteral("environment.exportSnapshot")) {
        bool found = false;
        for (const QString& field : {QStringLiteral("destination"), QStringLiteral("snapshotPath")}) {
            if (!payload.contains(field) || payload.value(field).isNull()) continue;
            found = true;
            const QUrl url = localFileUrl(payload.value(field));
            const QString path = url.toLocalFile();
            const QFileInfo info(path);
            if (!url.isValid() || !url.isLocalFile() || path.size() > 4096
                || !url.host().isEmpty() || url.hasQuery() || url.hasFragment()
                || !url.userInfo().isEmpty() || path.startsWith(QStringLiteral("//"))
                || !info.isAbsolute() || info.isDir()
                || info.suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) != 0
                || info.fileName().contains(QLatin1Char(':'))
                || !info.absoluteDir().exists()
                || hasUnsupportedReparsePoint(path)) {
                return reject(QStringLiteral("请选择本地 JSON 快照文件。"));
            }
        }
        return found ? true : reject(QStringLiteral("请选择快照导出位置。"));
    }
    if (command == QStringLiteral("packages.installWheel")) {
        const QVariant pathValue = payload.contains(QStringLiteral("wheelPath"))
            ? payload.value(QStringLiteral("wheelPath"))
            : payload.value(QStringLiteral("path"));
        const QUrl url = localFileUrl(pathValue);
        const QString path = url.toLocalFile();
        const QFileInfo info(path);
        if (!url.isValid() || !url.isLocalFile() || path.size() > 4096
            || !url.host().isEmpty() || url.hasQuery() || url.hasFragment()
            || !url.userInfo().isEmpty() || path.startsWith(QStringLiteral("//"))
            || !info.isAbsolute() || !info.isFile()
            || info.suffix().compare(QStringLiteral("whl"), Qt::CaseInsensitive) != 0
            || info.fileName().contains(QLatin1Char(':'))
            || hasUnsupportedReparsePoint(path)) {
            return reject(QStringLiteral("请选择本地 .whl 安装包。"));
        }
        return true;
    }
    if (command == QStringLiteral("settings.reset")) {
        return stringField(QStringLiteral("profileId"), 128, true)
            ? true : reject(QStringLiteral("环境标识无效。"));
    }
    if (command == QStringLiteral("folder.open")) {
        const QString folder = stringValue(payload, QStringLiteral("folder"));
        static const QStringList allowed = {
            QStringLiteral("root"), QStringLiteral("custom_nodes"), QStringLiteral("input"),
            QStringLiteral("output"), QStringLiteral("outputMedia"), QStringLiteral("mods"),
            QStringLiteral("mods\\checkpoints"), QStringLiteral("mods\\diffusion_models"),
            QStringLiteral("mods\\loras"), QStringLiteral("mods\\vae"),
            QStringLiteral("mods\\text_encoders"), QStringLiteral("mods\\clip"),
            QStringLiteral("mods\\controlnet"), QStringLiteral("mods\\upscale_models"),
            QStringLiteral("mods\\latent_upscale_models"), QStringLiteral("mods\\embeddings"),
            QStringLiteral("mods\\clip_vision")};
        return allowed.contains(folder) ? true : reject(QStringLiteral("未知的文件夹快捷方式。"));
    }
    if (command == QStringLiteral("lora.request")) {
        const QString scope = payload.contains(QStringLiteral("scope"))
            ? stringValue(payload, QStringLiteral("scope")) : QStringLiteral("lora");
        const QString operation = stringValue(payload, QStringLiteral("operation"));
        static const QStringList scopes = {QStringLiteral("lora"), QStringLiteral("model"),
                                           QStringLiteral("clip"), QStringLiteral("vae")};
        static const QStringList operations = {
            QStringLiteral("describe"), QStringLiteral("library"), QStringLiteral("model"),
            QStringLiteral("lora"), QStringLiteral("category"), QStringLiteral("covers"),
            QStringLiteral("cover"), QStringLiteral("delete-empty-category"),
            QStringLiteral("delete-lora-file"), QStringLiteral("organize-preview"),
            QStringLiteral("organize"), QStringLiteral("previews"),
            QStringLiteral("preset-read"), QStringLiteral("apply"), QStringLiteral("sync"),
            QStringLiteral("preset"), QStringLiteral("relink"), QStringLiteral("delete")};
        if (!scopes.contains(scope) || !operations.contains(operation)
            || !stringField(QStringLiteral("requestId"), 128, true)
            || !stringField(QStringLiteral("environmentId"), 128, true))
            return reject(QStringLiteral("模型资料请求格式无效。"));
        if (payload.contains(QStringLiteral("body")) && payload.value(QStringLiteral("body")).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("模型请求 body 必须为对象。"));
        if (payload.contains(QStringLiteral("query")) && payload.value(QStringLiteral("query")).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("模型请求 query 必须为对象。"));
        if (payload.contains(QStringLiteral("expectedIdentity")) && payload.value(QStringLiteral("expectedIdentity")).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("模型资料身份必须为对象。"));
        if (payload.contains(QStringLiteral("confirmed")) && !isBoolean(payload.value(QStringLiteral("confirmed"))))
            return reject(QStringLiteral("确认标记必须为布尔值。"));
        return true;
    }
    if (command == QStringLiteral("materials.request") || command == QStringLiteral("output.request")
        || command == QStringLiteral("shares.request")) {
        if (!stringField(QStringLiteral("requestId"), 160, true))
            return reject(QStringLiteral("请求标识无效。"));
        if (command == QStringLiteral("materials.request")) {
            static const QStringList operations = {
                QStringLiteral("library"), QStringLiteral("category.save"),
                QStringLiteral("category.delete"), QStringLiteral("material.save"),
                QStringLiteral("material.delete"), QStringLiteral("import"),
                QStringLiteral("search"), QStringLiteral("favorite"),
            };
            if (!operations.contains(stringValue(payload, QStringLiteral("operation"))))
                return reject(QStringLiteral("素材库操作无效。"));
            if (payload.contains(QStringLiteral("body")) && payload.value(QStringLiteral("body")).metaType().id() != QMetaType::QVariantMap)
                return reject(QStringLiteral("素材库 body 必须为对象。"));
            if (payload.contains(QStringLiteral("revision")) && payload.value(QStringLiteral("revision")).isValid()
                && !payload.value(QStringLiteral("revision")).isNull()
                && !isFiniteNumber(payload.value(QStringLiteral("revision")), 0, 9e15))
                return reject(QStringLiteral("素材库修订号无效。"));
        } else if (command == QStringLiteral("output.request")) {
            const QString operation = stringValue(payload, QStringLiteral("operation"));
            if (operation != QStringLiteral("list") && operation != QStringLiteral("library"))
                return reject(QStringLiteral("未知的输出图片操作。"));
        } else {
            const QString action = stringValue(payload, QStringLiteral("action"));
            if (!QStringList{QStringLiteral("list"), QStringLiteral("retry"), QStringLiteral("create"),
                             QStringLiteral("edit"), QStringLiteral("cancel"), QStringLiteral("delete"),
                             QStringLiteral("restore")}.contains(action))
                return reject(QStringLiteral("未知的分享操作。"));
            if (payload.contains(QStringLiteral("body")) && payload.value(QStringLiteral("body")).metaType().id() != QMetaType::QVariantMap)
                return reject(QStringLiteral("分享请求 body 必须为对象。"));
        }
        return true;
    }
    if (command.startsWith(QStringLiteral("ai."))) {
        if (!stringField(QStringLiteral("requestId"), 128, true))
            return reject(QStringLiteral("AI 请求缺少编号。"));
        if (command == QStringLiteral("ai.configs.get"))
            return true;
        if (command == QStringLiteral("ai.configs.save")
            && payload.value(QStringLiteral("configs")).metaType().id() != QMetaType::QVariantList)
            return reject(QStringLiteral("AI 配置列表格式无效。"));
        if (command == QStringLiteral("ai.configs.save") && payload.contains(QStringLiteral("defaultId"))
            && !payload.value(QStringLiteral("defaultId")).isNull()
            && !isStringOrNull(payload.value(QStringLiteral("defaultId"))))
            return reject(QStringLiteral("默认 AI 配置标识无效。"));
        if ((command == QStringLiteral("ai.models.list") || command == QStringLiteral("ai.config.test"))
            && payload.value(QStringLiteral("config")).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("AI 测试配置格式无效。"));
        if (command == QStringLiteral("ai.chat")) {
            if (payload.value(QStringLiteral("messages")).metaType().id() != QMetaType::QVariantList)
                return reject(QStringLiteral("对话消息格式无效。"));
            if (!stringField(QStringLiteral("configId"), 128, true))
                return reject(QStringLiteral("AI 配置标识无效。"));
            if (payload.contains(QStringLiteral("templatePrompt")) && !payload.value(QStringLiteral("templatePrompt")).isNull()
                && (!isStringOrNull(payload.value(QStringLiteral("templatePrompt")))
                    || payload.value(QStringLiteral("templatePrompt")).toString().size() > 20000))
                return reject(QStringLiteral("提示词模板格式无效。"));
        }
        if (command == QStringLiteral("ai.agents.get") || command == QStringLiteral("ai.agents.delete")
            || command == QStringLiteral("ai.templates.delete")) {
            if (!stringField(QStringLiteral("id"), 128, true))
                return reject(QStringLiteral("AI 记录标识无效。"));
        }
        if (command == QStringLiteral("ai.agents.save")
            && payload.value(QStringLiteral("conversation")).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("AI 会话内容格式无效。"));
        if (command == QStringLiteral("ai.agents.message")) {
            if (!stringField(QStringLiteral("conversationId"), 128, true)
                || payload.value(QStringLiteral("message")).metaType().id() != QMetaType::QVariantMap)
                return reject(QStringLiteral("AI 会话消息格式无效。"));
        }
        if (command == QStringLiteral("ai.templates.save")
            && payload.value(QStringLiteral("template")).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("AI 提示词模板格式无效。"));
        return true;
    }
    if (command == QStringLiteral("tela.render")) {
        const bool hasModel = stringField(QStringLiteral("model"), 1024, true);
        if (!hasModel)
            return reject(QStringLiteral("请选择 Tela 视频模型。"));
        if (!stringField(QStringLiteral("prompt"), 20000, true))
            return reject(QStringLiteral("请填写 Tela 提示词。"));
        static const QStringList modes = {
            QStringLiteral("full-reference"), QStringLiteral("text-to-video"),
            QStringLiteral("first-last-frame"),
        };
        if (!modes.contains(stringValue(payload, QStringLiteral("mode"))))
            return reject(QStringLiteral("Tela 生成模式无效。"));
        if (!isFiniteNumber(payload.value(QStringLiteral("width")), 32, 16384)
            || !isFiniteNumber(payload.value(QStringLiteral("height")), 32, 16384))
            return reject(QStringLiteral("Tela 输出尺寸无效。"));
        if (!isFiniteNumber(payload.value(QStringLiteral("durationSeconds")), 1, 3600)
            || !isFiniteNumber(payload.value(QStringLiteral("stage1Steps")), 1, 40)
            || !isFiniteNumber(payload.value(QStringLiteral("stage2Steps")), 0, 20))
            return reject(QStringLiteral("Tela 生成参数无效。"));
        if (payload.contains(QStringLiteral("referenceAssetIds"))
            && payload.value(QStringLiteral("referenceAssetIds")).metaType().id() != QMetaType::QVariantList)
            return reject(QStringLiteral("Tela 参考素材格式无效。"));
        return true;
    }
    if (command == QStringLiteral("tela.installVersion")) {
        return stringField(QStringLiteral("version"), 128, true) && stringField(QStringLiteral("variant"), 128, true)
            ? true : reject(QStringLiteral("Tela 版本选项无效。"));
    }
    if (command == QStringLiteral("tela.favoriteOutput"))
        return stringField(QStringLiteral("name"), 512, true)
            ? true : reject(QStringLiteral("要收藏的 Tela 输出文件名无效。"));
    if (command == QStringLiteral("plugins.install"))
        return stringField(QStringLiteral("repository"), 2048, true)
            ? true : reject(QStringLiteral("请输入插件 Git 仓库地址。"));
    if (command.startsWith(QStringLiteral("plugins.")) && command != QStringLiteral("plugins.refresh")
        && command != QStringLiteral("plugins.confirmSwitch") && command != QStringLiteral("plugins.cancelSwitch")) {
        if (!stringField(QStringLiteral("plugin"), 256, true))
            return reject(QStringLiteral("插件名称无效。"));
    }
    if (command == QStringLiteral("plugins.confirmSwitch")) {
        if (!stringField(QStringLiteral("plugin"), 256, true)
            || !stringField(QStringLiteral("revision"), 256, true))
            return reject(QStringLiteral("插件版本请求无效。"));
    }
    if (command == QStringLiteral("packages.install") || command == QStringLiteral("packages.uninstall")) {
        if (!stringField(QStringLiteral("package"), 512, true))
            return reject(QStringLiteral("软件包名称无效。"));
    }
    if (command == QStringLiteral("kernel.switch")) {
        if (!stringField(QStringLiteral("revision"), 256, true) || !stringField(QStringLiteral("profileId"), 128, true))
            return reject(QStringLiteral("内核版本请求无效。"));
    }
    if (command == QStringLiteral("components.install")) {
        const QString component = stringValue(payload, QStringLiteral("component"));
        if (!QStringList{QStringLiteral("python"), QStringLiteral("torch"), QStringLiteral("git")}.contains(component)
            || !stringField(QStringLiteral("id"), 256, true))
            return reject(QStringLiteral("组件安装入口无效。"));
    }
    if (command == QStringLiteral("components.package")) {
        const QString action = stringValue(payload, QStringLiteral("action"));
        if (!QStringList{QStringLiteral("install"), QStringLiteral("update"), QStringLiteral("uninstall"),
                         QStringLiteral("requirements"), QStringLiteral("wheel")}.contains(action)
            || !stringField(QStringLiteral("package"), 4096, true))
            return reject(QStringLiteral("依赖操作无效。"));
    }
    if (command == QStringLiteral("extensions.execute")) {
        return stringField(QStringLiteral("commandId"), 256, true)
            ? true : reject(QStringLiteral("扩展命令无效。"));
    }
    return true;
}

bool LauncherAdapter::validateFileCommandPayload(const QString& command, const QVariantMap& payload)
{
    const auto reject = [this, &payload](const QString& message) {
        showToast(message, true, QStringLiteral("invalid_payload"),
                  payload.value(QStringLiteral("requestId")).toString());
        return false;
    };
    if (command == QStringLiteral("models.move")) {
        if (payload.value(QStringLiteral("environmentId")).metaType().id() != QMetaType::QString
            || payload.value(QStringLiteral("scope")).metaType().id() != QMetaType::QString
            || payload.value(QStringLiteral("category")).metaType().id() != QMetaType::QString
            || payload.value(QStringLiteral("expectedIdentity")).metaType().id() != QMetaType::QVariantMap)
            return reject(QStringLiteral("模型文件移动请求格式无效。"));
        static const QStringList scopes = {QStringLiteral("lora"), QStringLiteral("model"),
                                           QStringLiteral("clip"), QStringLiteral("vae")};
        if (!scopes.contains(payload.value(QStringLiteral("scope")).toString()))
            return reject(QStringLiteral("模型库类型无效。"));
    }
    return true;
}
void LauncherAdapter::setClosing(bool value)
{
    if (m_closing == value) return;
    const bool oldCanStart = canStart();
    const bool oldCanStop = canStop();
    const bool oldCanCancel = canCancel();
    m_closing = value;
    emit closingChanged();
    updateDerivedSignals(oldCanStart, oldCanStop, oldCanCancel);
}
void LauncherAdapter::setShutdownComplete(bool value)
{
    if (m_shutdownComplete == value) return;
    m_shutdownComplete = value;
    emit shutdownCompleteChanged();
}
void LauncherAdapter::updateDerivedSignals(bool previousCanStart, bool previousCanStop, bool previousCanCancel)
{
    if (previousCanStart != canStart()) emit canStartChanged();
    if (previousCanStop != canStop()) emit canStopChanged();
    if (previousCanCancel != canCancel()) emit canCancelChanged();
}
