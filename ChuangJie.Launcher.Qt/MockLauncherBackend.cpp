#include "MockLauncherBackend.hpp"

#include <QTimer>

#include <utility>

MockLauncherBackend::MockLauncherBackend(bool failFirstStart, QObject* parent)
    : LauncherBackend(parent), m_failNextStart(failFirstStart)
{
    appendLog(QStringLiteral("INFO"), QStringLiteral("模拟后端已就绪。"));
}

QString MockLauncherBackend::label() const { return QStringLiteral("模拟后端"); }

void MockLauncherBackend::requestSnapshot()
{
    const QVariantMap profile{
        {QStringLiteral("id"), m_profileId},
        {QStringLiteral("name"), m_environmentName},
        {QStringLiteral("rootPath"), QStringLiteral("")},
        {QStringLiteral("comfyPath"), QStringLiteral("")},
        {QStringLiteral("pythonPath"), QStringLiteral("")},
        {QStringLiteral("gitPath"), QStringLiteral("git")},
    };
    const QVariantMap state{
        {QStringLiteral("appVersion"), QStringLiteral("P0")},
        {QStringLiteral("theme"), m_theme},
        {QStringLiteral("status"), m_status},
        {QStringLiteral("running"), m_launchState == QStringLiteral("Running")},
        {QStringLiteral("launchState"), m_launchState},
        {QStringLiteral("taskBusy"), m_taskBusy},
        {QStringLiteral("comfyAddress"), m_launchState == QStringLiteral("Running") ? QStringLiteral("http://127.0.0.1:8188/") : QVariant{}},
        {QStringLiteral("currentProfileId"), m_profileId},
        {QStringLiteral("profiles"), QVariantList{profile}},
        {QStringLiteral("environment"), profile},
        {QStringLiteral("launch"), QVariantMap{{QStringLiteral("host"), QStringLiteral("127.0.0.1")}, {QStringLiteral("port"), 8188}}},
        {QStringLiteral("settings"), QVariantMap{{QStringLiteral("launchDestination"), QStringLiteral("canvas")}, {QStringLiteral("autoOpenBrowser"), false}}},
        {QStringLiteral("logs"), QVariant::fromValue(m_logs)},
        {QStringLiteral("progress"), m_progress},
        {QStringLiteral("extensions"), QVariantMap{}},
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
            || requestedTheme == QStringLiteral("nebula") || requestedTheme == QStringLiteral("light")) {
            m_theme = requestedTheme;
            emitEvent({{QStringLiteral("type"), QStringLiteral("snapshot")},
                       {QStringLiteral("state"), QVariantMap{{QStringLiteral("theme"), m_theme}}}});
        }
    }
}

void MockLauncherBackend::submitFiles(const QString& command, const QVariantMap& payload,
                                      const QStringList& localPaths)
{
    Q_UNUSED(payload)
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
