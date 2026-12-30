#include "MockLauncherBackend.hpp"

#include <QTimer>
#include <QUuid>

#include <utility>

namespace {

QVariantMap defaultLaunch()
{
    return {{QStringLiteral("host"), QStringLiteral("127.0.0.1")},
            {QStringLiteral("port"), 8188}};
}

QVariantMap mockProfile(const QString& id, const QString& name)
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("rootPath"), QString{}},
            {QStringLiteral("comfyPath"), QString{}},
            {QStringLiteral("pythonPath"), QString{}},
            {QStringLiteral("gitPath"), QStringLiteral("git")},
            {QStringLiteral("launch"), defaultLaunch()}};
}

} // namespace

MockLauncherBackend::MockLauncherBackend(bool failFirstStart, QObject* parent)
    : LauncherBackend(parent), m_failNextStart(failFirstStart)
{
    m_profiles = {mockProfile(m_profileId, QStringLiteral("模拟环境")),
                  mockProfile(QStringLiteral("mock-alternate"), QStringLiteral("备用模拟环境"))};
    m_settings = {{QStringLiteral("launchDestination"), QStringLiteral("canvas")},
                  {QStringLiteral("autoOpenBrowser"), false},
                  {QStringLiteral("autoUpdatePlugins"), true},
                  {QStringLiteral("network"), QVariantMap{}}};
    appendLog(QStringLiteral("INFO"), QStringLiteral("模拟后端已就绪。"));
}

QString MockLauncherBackend::label() const { return QStringLiteral("模拟后端"); }

void MockLauncherBackend::requestSnapshot()
{
    const qsizetype index = profileIndex(m_profileId);
    const QVariantMap profile = index >= 0 ? m_profiles.at(index).toMap() : QVariantMap{};
    const QVariantMap state{
        {QStringLiteral("appVersion"), QStringLiteral(CJ_LAUNCHER_VERSION)},
        {QStringLiteral("theme"), m_theme},
        {QStringLiteral("status"), m_status},
        {QStringLiteral("running"), m_launchState == QStringLiteral("Running")},
        {QStringLiteral("launchState"), m_launchState},
        {QStringLiteral("taskBusy"), m_taskBusy},
        {QStringLiteral("comfyAddress"), m_launchState == QStringLiteral("Running") ? QStringLiteral("http://127.0.0.1:8188/") : QVariant{}},
        {QStringLiteral("currentProfileId"), m_profileId},
        {QStringLiteral("profiles"), m_profiles},
        {QStringLiteral("environment"), index >= 0 ? QVariant(profile) : QVariant{}},
        {QStringLiteral("launch"), profile.value(QStringLiteral("launch"), defaultLaunch())},
        {QStringLiteral("settings"), m_settings},
        {QStringLiteral("logs"), QVariant::fromValue(m_logs)},
        {QStringLiteral("progress"), m_progress},
        {QStringLiteral("extensions"), QVariantList{}},
        {QStringLiteral("backendLabel"), label()},
    };
    emitEvent({{QStringLiteral("type"), QStringLiteral("snapshot")}, {QStringLiteral("state"), state}});
}

void MockLauncherBackend::execute(const QString& command, const QVariantMap& payload)
{
    if (m_shutdownRequested) {
        emitEvent({{QStringLiteral("type"), QStringLiteral("toast")}, {QStringLiteral("message"), QStringLiteral("启动器正在关闭。")}});
        return;
    }
    if (command == QStringLiteral("launcher.start")) {
        start();
        return;
    }
    if (command == QStringLiteral("launcher.stop") || command == QStringLiteral("console.stop")) {
        stop(QStringLiteral("收到停止请求。"));
        return;
    }
    if (command == QStringLiteral("progress.cancel")) {
        const QString operation = payload.value(QStringLiteral("operation")).toString();
        if (operation == QStringLiteral("initialization") && m_launchState == QStringLiteral("Starting")) {
            stop(QStringLiteral("启动任务已取消。"));
        } else {
            emitEvent({{QStringLiteral("type"), QStringLiteral("toast")}, {QStringLiteral("message"), QStringLiteral("当前没有可取消的模拟任务。")}});
        }
        return;
    }
    if (command == QStringLiteral("console.cancel")) {
        if (m_launchState == QStringLiteral("Starting")) stop(QStringLiteral("启动任务已取消。"));
        else emitEvent({{QStringLiteral("type"), QStringLiteral("toast")}, {QStringLiteral("message"), QStringLiteral("当前没有可取消的模拟任务。")}});
        return;
    }
    if (command == QStringLiteral("settings.setTheme")) {
        const QString requestedTheme = payload.value(QStringLiteral("theme")).toString();
        if (requestedTheme == QStringLiteral("gold") || requestedTheme == QStringLiteral("aurora")
            || requestedTheme == QStringLiteral("nebula")) {
            m_theme = requestedTheme;
            emitEvent({{QStringLiteral("type"), QStringLiteral("snapshot")},
                       {QStringLiteral("state"), QVariantMap{{QStringLiteral("theme"), m_theme}}}});
            return;
        }
        emitEvent({{QStringLiteral("type"), QStringLiteral("toast")},
                   {QStringLiteral("severity"), QStringLiteral("error")},
                   {QStringLiteral("code"), QStringLiteral("invalid_payload")},
                   {QStringLiteral("command"), command},
                   {QStringLiteral("message"), QStringLiteral("主题选项无效。")}});
        return;
    }
    if (command == QStringLiteral("settings.setValue")) {
        editSetting(payload);
        return;
    }
    if (command == QStringLiteral("device.status")) {
        publishDeviceStatus();
        return;
    }
    if (command == QStringLiteral("environment.check")) {
        publishEnvironmentCheck();
        return;
    }
    if (command == QStringLiteral("environment.select") || command == QStringLiteral("environment.save")
        || command == QStringLiteral("environment.create") || command == QStringLiteral("environment.remove")) {
        editEnvironment(command, payload);
        return;
    }
    if (command == QStringLiteral("console.clear")) {
        m_logs.clear();
        emitEvent({{QStringLiteral("type"), QStringLiteral("logs")},
                   {QStringLiteral("logs"), QStringList{}}});
        return;
    }
    rejectUnsupported(command, payload);
}

qsizetype MockLauncherBackend::profileIndex(const QString& profileId) const
{
    for (qsizetype index = 0; index < m_profiles.size(); ++index) {
        if (m_profiles.at(index).toMap().value(QStringLiteral("id")).toString() == profileId)
            return index;
    }
    return -1;
}

void MockLauncherBackend::editSetting(const QVariantMap& payload)
{
    const QString name = payload.value(QStringLiteral("name")).toString();
    const QVariant value = payload.value(QStringLiteral("value"));
    const QVariant editId = payload.value(QStringLiteral("editId"));
    if (payload.value(QStringLiteral("scope")).toString() == QStringLiteral("launch")) {
        const qsizetype index = profileIndex(m_profileId);
        if (index < 0 || payload.value(QStringLiteral("profileId")).toString() != m_profileId) {
            emitEvent({{QStringLiteral("type"), QStringLiteral("settingRejected")},
                       {QStringLiteral("editId"), editId},
                       {QStringLiteral("message"), QStringLiteral("模拟环境已切换，请重新编辑。")}});
            return;
        }
        QVariantMap profile = m_profiles.at(index).toMap();
        QVariantMap launch = profile.value(QStringLiteral("launch")).toMap();
        launch.insert(name, value);
        profile.insert(QStringLiteral("launch"), launch);
        m_profiles[index] = profile;
    } else if (name == QStringLiteral("proxyAddress") || name == QStringLiteral("pipIndexUrl")
               || name == QStringLiteral("gitMirrorPrefix") || name == QStringLiteral("huggingFaceEndpoint")) {
        QVariantMap network = m_settings.value(QStringLiteral("network")).toMap();
        network.insert(name, value);
        m_settings.insert(QStringLiteral("network"), network);
    } else {
        m_settings.insert(name, value);
    }
    requestSnapshot();
    emitEvent({{QStringLiteral("type"), QStringLiteral("settingSaved")},
               {QStringLiteral("editId"), editId}, {QStringLiteral("value"), value}});
}

void MockLauncherBackend::editEnvironment(const QString& command, const QVariantMap& payload)
{
    const bool selecting = command == QStringLiteral("environment.select");
    const bool creating = command == QStringLiteral("environment.create");
    const QString id = payload.value(selecting ? QStringLiteral("id") : QStringLiteral("profileId")).toString();
    const qsizetype index = profileIndex(id);
    if (m_taskBusy || m_launchState == QStringLiteral("Running") || (!creating && index < 0)) {
        emitEvent({{QStringLiteral("type"), QStringLiteral("environmentRejected")},
                   {QStringLiteral("profileId"), id}, {QStringLiteral("editId"), payload.value(QStringLiteral("editId"))},
                   {QStringLiteral("message"), QStringLiteral("当前无法修改模拟环境，请停止服务并刷新。")}});
        return;
    }
    if (selecting) {
        m_profileId = id;
        requestSnapshot();
        emitEvent({{QStringLiteral("type"), QStringLiteral("environmentSelected")},
                   {QStringLiteral("profileId"), id}});
        return;
    }
    if (creating) {
        m_profileId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString name = payload.value(QStringLiteral("name")).toString().trimmed();
        QVariantMap profile = mockProfile(m_profileId, name.isEmpty() ? QStringLiteral("模拟新环境") : name);
        profile.insert(QStringLiteral("rootPath"), payload.value(QStringLiteral("path")));
        profile.insert(QStringLiteral("comfyPath"), payload.value(QStringLiteral("path")));
        profile.insert(QStringLiteral("pythonPath"), payload.value(QStringLiteral("python")));
        profile.insert(QStringLiteral("gitPath"), payload.value(QStringLiteral("git")));
        m_profiles.append(profile);
        requestSnapshot();
        return;
    }
    if (command == QStringLiteral("environment.remove")) {
        m_profiles.removeAt(index);
        if (id == m_profileId) {
            m_profileId = m_profiles.isEmpty() ? QString{}
                : m_profiles.first().toMap().value(QStringLiteral("id")).toString();
        }
        requestSnapshot();
        return;
    }
    QVariantMap profile = m_profiles.at(index).toMap();
    for (const QString& key : {QStringLiteral("comfyPath"), QStringLiteral("pythonPath"),
                               QStringLiteral("gitPath"), QStringLiteral("rootPath")}) {
        if (payload.contains(key)) profile.insert(key, payload.value(key));
    }
    m_profiles[index] = profile;
    requestSnapshot();
    emitEvent({{QStringLiteral("type"), QStringLiteral("environmentSaved")},
               {QStringLiteral("profileId"), id}, {QStringLiteral("editId"), payload.value(QStringLiteral("editId"))},
               {QStringLiteral("paths"), profile}});
}

void MockLauncherBackend::publishDeviceStatus()
{
    const QVariantMap memory{{QStringLiteral("usedMiB"), 7168}, {QStringLiteral("totalMiB"), 32768}};
    const QVariantMap gpu{{QStringLiteral("name"), QStringLiteral("模拟 GPU")},
                          {QStringLiteral("utilization"), 26}, {QStringLiteral("usedMiB"), 4096},
                          {QStringLiteral("totalMiB"), 12288}, {QStringLiteral("temperature"), 45}};
    emitEvent({{QStringLiteral("type"), QStringLiteral("deviceStatus")},
               {QStringLiteral("status"), QVariantMap{{QStringLiteral("memory"), memory}, {QStringLiteral("gpu"), gpu}}}});
}

void MockLauncherBackend::publishEnvironmentCheck()
{
    if (m_profileId.isEmpty()) {
        emitEvent({{QStringLiteral("type"), QStringLiteral("toast")},
                   {QStringLiteral("severity"), QStringLiteral("error")},
                   {QStringLiteral("message"), QStringLiteral("请先选择模拟环境。")}});
        return;
    }
    appendLog(QStringLiteral("INFO"), QStringLiteral("模拟环境检查结束。"));
    emitEvent({{QStringLiteral("type"), QStringLiteral("toast")},
               {QStringLiteral("severity"), QStringLiteral("info")},
               {QStringLiteral("message"), QStringLiteral("模拟环境检查结束。")}});
}

void MockLauncherBackend::submitFiles(const QString& command, const QVariantMap& payload,
                                      const QStringList& localPaths)
{
    if (command != QStringLiteral("models.move") && command != QStringLiteral("tela.importAsset")) {
        rejectUnsupported(command, payload);
        return;
    }
    const QString action = command == QStringLiteral("models.move")
        ? QStringLiteral("模型文件") : QStringLiteral("Tela 素材");
    emitEvent({{QStringLiteral("type"), QStringLiteral("toast")},
               {QStringLiteral("severity"), QStringLiteral("info")},
               {QStringLiteral("message"), QStringLiteral("模拟后端已验证 %1 个%2，未执行文件操作。").arg(localPaths.size()).arg(action)}});
}

void MockLauncherBackend::start()
{
    if (m_launchState != QStringLiteral("Stopped") && m_launchState != QStringLiteral("Failed")) {
        emitEvent({{QStringLiteral("type"), QStringLiteral("toast")}, {QStringLiteral("message"), QStringLiteral("服务当前无法启动。")}});
        return;
    }
    if (m_profileId.isEmpty()) {
        emitEvent({{QStringLiteral("type"), QStringLiteral("toast")},
                   {QStringLiteral("severity"), QStringLiteral("error")},
                   {QStringLiteral("message"), QStringLiteral("请先选择模拟环境。")}});
        return;
    }
    const quint64 generation = ++m_generation;
    m_startStage = 0;
    m_progress.clear();
    setStatus(QStringLiteral("Starting"), QStringLiteral("正在准备模拟环境"), true);
    appendLog(QStringLiteral("INFO"), QStringLiteral("收到 launcher.start 请求。"));
    setProgress(0, QStringLiteral("正在准备模拟环境"));
    QTimer::singleShot(420, this, [this, generation] { advanceStart(generation); });
}

void MockLauncherBackend::stop(const QString& message)
{
    if (m_launchState != QStringLiteral("Starting") && m_launchState != QStringLiteral("Running")) {
        if (m_shutdownRequested) finishShutdownIfReady();
        else emitEvent({{QStringLiteral("type"), QStringLiteral("toast")}, {QStringLiteral("message"), QStringLiteral("服务当前未运行。")}});
        return;
    }
    const quint64 generation = ++m_generation;
    const QString operation = m_progress.value(QStringLiteral("operation")).toString();
    if (!operation.isEmpty()) emitEvent({{QStringLiteral("type"), QStringLiteral("progressDone")}, {QStringLiteral("operation"), operation}});
    m_progress.clear();
    setStatus(QStringLiteral("Stopping"), message, true);
    appendLog(QStringLiteral("INFO"), message);
    QTimer::singleShot(260, this, [this, generation] { finishStop(generation); });
}

void MockLauncherBackend::advanceStart(quint64 generation)
{
    if (generation != m_generation || m_launchState != QStringLiteral("Starting")) return;
    if (m_startStage == 0) {
        ++m_startStage;
        setProgress(36, QStringLiteral("正在启动模拟服务"));
        setStatus(QStringLiteral("Starting"), QStringLiteral("环境检查完成，正在启动模拟服务"), true);
        appendLog(QStringLiteral("INFO"), QStringLiteral("模拟环境检查完成。"));
        QTimer::singleShot(480, this, [this, generation] { advanceStart(generation); });
        return;
    }
    if (m_startStage == 1) {
        ++m_startStage;
        setProgress(72, QStringLiteral("正在等待服务就绪"));
        setStatus(QStringLiteral("Starting"), QStringLiteral("模拟服务正在完成就绪检查"), true);
        appendLog(QStringLiteral("INFO"), QStringLiteral("正在执行模拟就绪检查。"));
        QTimer::singleShot(480, this, [this, generation] { advanceStart(generation); });
        return;
    }
    const bool fail = std::exchange(m_failNextStart, false);
    if (fail) {
        const QString operation = m_progress.value(QStringLiteral("operation")).toString();
        if (!operation.isEmpty()) emitEvent({{QStringLiteral("type"), QStringLiteral("progressDone")}, {QStringLiteral("operation"), operation}});
        m_progress.clear();
        setStatus(QStringLiteral("Failed"), QStringLiteral("模拟就绪检查失败，请重试。"), false);
        appendLog(QStringLiteral("ERROR"), m_status);
        emitEvent({{QStringLiteral("type"), QStringLiteral("toast")},
                   {QStringLiteral("severity"), QStringLiteral("error")},
                   {QStringLiteral("message"), m_status}});
    } else {
        setProgress(100, QStringLiteral("模拟服务已就绪"));
        m_progress.insert(QStringLiteral("cancellable"), false);
        setStatus(QStringLiteral("Running"), QStringLiteral("模拟服务已就绪"), false);
        appendLog(QStringLiteral("INFO"), QStringLiteral("模拟服务已就绪，可进行后续操作。"));
        const QString operation = m_progress.value(QStringLiteral("operation")).toString();
        if (!operation.isEmpty()) emitEvent({{QStringLiteral("type"), QStringLiteral("progressDone")}, {QStringLiteral("operation"), operation}});
        m_progress.clear();
    }
}

void MockLauncherBackend::finishStop(quint64 generation)
{
    if (generation != m_generation || m_launchState != QStringLiteral("Stopping")) return;
    m_progress.clear();
    setStatus(QStringLiteral("Stopped"), QStringLiteral("已停止"), false);
    appendLog(QStringLiteral("INFO"), QStringLiteral("模拟服务已停止。"));
    if (m_shutdownRequested) finishShutdownIfReady();
}

void MockLauncherBackend::requestShutdown()
{
    if (m_shutdownRequested) return;
    m_shutdownRequested = true;
    appendLog(QStringLiteral("INFO"), QStringLiteral("正在收束模拟后端。"));
    if (m_launchState == QStringLiteral("Starting") || m_launchState == QStringLiteral("Running")) {
        stop(QStringLiteral("正在停止服务以关闭启动器。"));
    } else {
        finishShutdownIfReady();
    }
}

void MockLauncherBackend::finishShutdownIfReady()
{
    if (!m_shutdownRequested || m_shutdownEmitted
        || (m_launchState != QStringLiteral("Stopped") && m_launchState != QStringLiteral("Failed"))) return;
    m_shutdownEmitted = true;
    QTimer::singleShot(0, this, [this] { emit shutdownComplete(); });
}

void MockLauncherBackend::setStatus(const QString& state, const QString& message, bool taskBusy)
{
    m_launchState = state;
    m_status = message;
    m_taskBusy = taskBusy;
    const bool running = state == QStringLiteral("Running");
    emitEvent({
        {QStringLiteral("type"), QStringLiteral("status")},
        {QStringLiteral("message"), m_status},
        {QStringLiteral("running"), running},
        {QStringLiteral("launchState"), state},
        {QStringLiteral("taskBusy"), taskBusy},
        {QStringLiteral("comfyAddress"), running ? QStringLiteral("http://127.0.0.1:8188/") : QVariant{}},
    });
}

void MockLauncherBackend::setProgress(int percent, const QString& detail)
{
    m_progress = {
        {QStringLiteral("operation"), QStringLiteral("initialization")},
        {QStringLiteral("title"), QStringLiteral("启动 ComfyUI")},
        {QStringLiteral("detail"), detail},
        {QStringLiteral("percent"), percent},
        {QStringLiteral("cancellable"), percent < 100},
    };
    QVariantMap event = m_progress;
    event.insert(QStringLiteral("type"), QStringLiteral("progress"));
    emitEvent(event);
}

void MockLauncherBackend::appendLog(const QString& level, const QString& message)
{
    m_logs.append(level + QStringLiteral(" ") + message);
    if (m_logs.size() > 4000) m_logs.remove(0, 1000);
    emitEvent({{QStringLiteral("type"), QStringLiteral("log")}, {QStringLiteral("line"), m_logs.constLast()}});
}

void MockLauncherBackend::emitEvent(QVariantMap event)
{
    emit eventReceived(event);
}

void MockLauncherBackend::rejectUnsupported(const QString& command, const QVariantMap& payload)
{
    QVariantMap event{
        {QStringLiteral("type"), QStringLiteral("toast")},
        {QStringLiteral("severity"), QStringLiteral("error")},
        {QStringLiteral("code"), QStringLiteral("unsupported_command")},
        {QStringLiteral("command"), command},
        {QStringLiteral("message"), QStringLiteral("当前模拟后端未实现该命令：%1").arg(command)},
    };
    const QString requestId = payload.value(QStringLiteral("requestId")).toString();
    if (!requestId.isEmpty()) event.insert(QStringLiteral("requestId"), requestId);
    const QString environmentId = payload.value(QStringLiteral("environmentId")).toString();
    if (!environmentId.isEmpty()) event.insert(QStringLiteral("environmentId"), environmentId);
    emitEvent(event);
}
