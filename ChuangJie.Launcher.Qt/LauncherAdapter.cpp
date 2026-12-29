#include "LauncherAdapter.hpp"

#include "LauncherProtocol.hpp"

#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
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
    return theme == QStringLiteral("gold") || theme == QStringLiteral("aurora")
        || theme == QStringLiteral("nebula") || theme == QStringLiteral("light");
}
bool hasUnsupportedReparsePoint(const QString& path)
{
    QFileInfo current(path);
    while (current.exists()) {
        if (current.isSymLink()) return true;
        const QString parent = current.absolutePath();
        if (parent == current.absoluteFilePath()) break;
        current.setFile(parent);
    }
    return false;
}
bool validLocalFileUrl(const QVariant& value, QString& localPath)
{
    QUrl url;
    if (value.metaType().id() == QMetaType::QUrl) url = value.toUrl();
    else if (value.metaType().id() == QMetaType::QString) url = QUrl::fromEncoded(value.toString().toUtf8(), QUrl::StrictMode);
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

LauncherAdapter::LauncherAdapter(LauncherBackend& backend, QObject* parent)
    : QObject(parent), m_backend(backend), m_logs(this)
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
        showToast(error);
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
        showToast(error);
        return false;
    }
    const QVariant profileValue = payload.value(QStringLiteral("profileId"));
    if (payload.contains(QStringLiteral("profileId")) && !profileValue.isNull()
        && profileValue.toString() != m_currentProfileId) {
        showToast(QStringLiteral("当前环境已切换，请刷新页面后重试。"));
        return false;
    }
    if (command == QStringLiteral("window.close")) {
        requestShutdown();
        return true;
    }
    if (m_environmentSwitching) {
        showToast(QStringLiteral("正在切换环境，请稍候再操作。"));
        return false;
    }
    if (command == QStringLiteral("models.move") || command == QStringLiteral("tela.importAsset")) {
        showToast(QStringLiteral("此操作需要通过本地文件通道提交。"));
        return false;
    }
    if (command == QStringLiteral("settings.setTheme")) {
        const QString requestedTheme = stringValue(payload, QStringLiteral("theme"));
        if (!isValidTheme(requestedTheme)) {
            showToast(QStringLiteral("主题值无效。"));
            return false;
        }
        m_backend.execute(command, payload);
        return true;
    }
    const bool implemented = command == QStringLiteral("launcher.start")
        || command == QStringLiteral("launcher.stop") || command == QStringLiteral("console.stop")
        || command == QStringLiteral("progress.cancel") || command == QStringLiteral("console.cancel");
    if (!implemented) {
        showToast(QStringLiteral("该命令已登记，当前宿主尚未实现此功能。"), false);
        return true;
    }
    m_backend.execute(command, payload);
    return true;
}
bool LauncherAdapter::submitFiles(const QString& command, const QVariantMap& payload, const QVariantList& urls)
{
    if (!onBackendThread() || m_closing) return false;
    if (command != QStringLiteral("models.move") && command != QStringLiteral("tela.importAsset")) {
        showToast(QStringLiteral("本地文件通道不支持此命令。"));
        return false;
    }
    if (!LauncherProtocol::isAllowedCommand(command)) {
        showToast(QStringLiteral("页面操作命令未授权。"));
        return false;
    }
    const QJsonObject envelope{{QStringLiteral("command"), command}, {QStringLiteral("payload"), QJsonObject::fromVariantMap(payload)}};
    QString parsedCommand;
    QString error;
    QVariantMap parsedPayload;
    if (!LauncherProtocol::parseEnvelope(QJsonDocument(envelope).toJson(QJsonDocument::Compact), parsedCommand, parsedPayload, error)) {
        showToast(error);
        return false;
    }
    const int maximumFiles = command == QStringLiteral("models.move") ? 100 : 16;
    if (urls.isEmpty() || urls.size() > maximumFiles) {
        showToast(command == QStringLiteral("models.move") ? QStringLiteral("每次请提交 1 到 100 个模型文件。") : QStringLiteral("每次请提交 1 到 16 个 Tela 素材文件。"));
        return false;
    }
    if (payload.contains(QStringLiteral("profileId")) && payload.value(QStringLiteral("profileId")).toString() != m_currentProfileId) {
        showToast(QStringLiteral("当前环境已切换，请刷新页面后重试。"));
        return false;
    }
    if (command == QStringLiteral("models.move")
        && payload.value(QStringLiteral("environmentId")).toString() != m_currentProfileId) {
        showToast(QStringLiteral("模型文件所属环境已切换，请刷新页面后重试。"));
        return false;
    }
    if (m_environmentSwitching) {
        showToast(QStringLiteral("正在切换环境，请稍候再操作。"));
        return false;
    }

    QStringList paths;
    paths.reserve(urls.size());
    qint64 totalBytes = 0;
    for (const QVariant& value : urls) {
        QString path;
        if (!validLocalFileUrl(value, path)) {
            showToast(QStringLiteral("仅接受存在且不含链接路径的本地文件 URL。"));
            return false;
        }
        if (command == QStringLiteral("models.move")) {
            static const QSet<QString> extensions = {QStringLiteral(".safetensors"), QStringLiteral(".ckpt"), QStringLiteral(".pt"), QStringLiteral(".pt2"), QStringLiteral(".pth"), QStringLiteral(".bin"), QStringLiteral(".pkl"), QStringLiteral(".sft"), QStringLiteral(".gguf")};
            if (!extensions.contains(QFileInfo(path).suffix().prepend(QLatin1Char('.')).toLower())) {
                showToast(QStringLiteral("只支持直接拖入本地模型文件。"));
                return false;
            }
        } else {
            static const QSet<QString> extensions = {QStringLiteral(".png"), QStringLiteral(".jpg"), QStringLiteral(".jpeg"), QStringLiteral(".webp"), QStringLiteral(".gif"), QStringLiteral(".bmp"), QStringLiteral(".avif"), QStringLiteral(".mp4"), QStringLiteral(".webm"), QStringLiteral(".mov"), QStringLiteral(".wav"), QStringLiteral(".mp3"), QStringLiteral(".m4a"), QStringLiteral(".flac")};
            const QFileInfo info(path);
            if (!extensions.contains(info.suffix().prepend(QLatin1Char('.')).toLower()) || info.size() <= 0 || info.size() > 1024LL * 1024 * 1024) {
                showToast(QStringLiteral("Tela 素材类型或文件大小无效。"));
                return false;
            }
            totalBytes += info.size();
        }
        paths.append(path);
    }
    if (command == QStringLiteral("tela.importAsset") && totalBytes > 2LL * 1024 * 1024 * 1024) {
        showToast(QStringLiteral("一次最多提交 2 GB 的 Tela 素材。"));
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
        emit eventReceived(event);
    } else if (type == QStringLiteral("environmentSelected")) {
        m_environmentSwitching = false;
        emit eventReceived(event);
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
    const QString newTheme = stringValue(state, QStringLiteral("theme"));
    if (isValidTheme(newTheme) && newTheme != m_theme) {
        m_theme = newTheme;
        emit themeChanged();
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
void LauncherAdapter::showToast(const QString& message, bool isError)
{
    const QVariantMap event{{QStringLiteral("type"), QStringLiteral("toast")},
                            {QStringLiteral("severity"), isError ? QStringLiteral("error") : QStringLiteral("info")},
                            {QStringLiteral("message"), message}};
    replayEvent(event);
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
