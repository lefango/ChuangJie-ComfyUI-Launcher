#include "MockLauncher.hpp"

#include <QAbstractItemModel>
#include <QTimer>

#include <algorithm>
#include <utility>

MockLauncherLogModel::MockLauncherLogModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int MockLauncherLogModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) {
        return 0;
    }

    return static_cast<int>(m_entries.size());
}

QVariant MockLauncherLogModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) {
        return {};
    }

    const Entry& entry = m_entries.at(index.row());
    switch (role) {
    case TimestampRole:
        return entry.timestamp.toString(Qt::ISODateWithMs);
    case LevelRole:
        return entry.level;
    case MessageRole:
        return entry.message;
    default:
        return {};
    }
}

QHash<int, QByteArray> MockLauncherLogModel::roleNames() const
{
    return {
        {TimestampRole, "timestamp"},
        {LevelRole, "level"},
        {MessageRole, "message"},
    };
}

void MockLauncherLogModel::append(QString level, QString message)
{
    if (m_entries.size() == MaximumEntries) {
        beginRemoveRows({}, 0, 0);
        m_entries.removeFirst();
        endRemoveRows();
    }

    const int row = rowCount();
    beginInsertRows({}, row, row);
    m_entries.append({QDateTime::currentDateTimeUtc(), std::move(level), std::move(message)});
    endInsertRows();
}

MockLauncher::MockLauncher(QObject* parent)
    : QObject(parent)
{
    appendLog(QStringLiteral("INFO"), QStringLiteral("模拟启动器已就绪。"));
}

MockLauncher::State MockLauncher::state() const noexcept
{
    return m_state;
}

int MockLauncher::progress() const noexcept
{
    return m_progress;
}

QString MockLauncher::phase() const
{
    return m_phase;
}

QString MockLauncher::errorText() const
{
    return m_errorText;
}

bool MockLauncher::canStart() const noexcept
{
    return m_state == Idle || m_state == Failed;
}

bool MockLauncher::canStop() const noexcept
{
    return m_state == Starting || m_state == Running;
}

QString MockLauncher::environmentName() const
{
    return QStringLiteral("主环境");
}

QString MockLauncher::endpoint() const
{
    return QStringLiteral("127.0.0.1:8188");
}

QAbstractItemModel* MockLauncher::logs() noexcept
{
    return &m_logs;
}

void MockLauncher::start()
{
    if (!canStart()) {
        return;
    }

    beginStart(false);
}

void MockLauncher::stop()
{
    if (!canStop()) {
        return;
    }

    const bool cancellingStart = m_state == Starting;
    const quint64 generation = ++m_generation;
    m_failOnCompletion = false;
    m_startStage = 0;
    setState(Stopping);

    if (cancellingStart) {
        setPhase(QStringLiteral("正在取消启动"));
        appendLog(QStringLiteral("WARN"), QStringLiteral("收到停止请求，正在取消尚未完成的启动。"));
    } else {
        setPhase(QStringLiteral("正在停止服务"));
        appendLog(QStringLiteral("INFO"), QStringLiteral("收到停止请求。"));
    }

    scheduleTransition(300, generation);
}

void MockLauncher::failNextStart()
{
    if (!canStart()) {
        return;
    }

    beginStart(true);
}

void MockLauncher::beginStart(bool failOnCompletion)
{
    const quint64 generation = ++m_generation;
    m_failOnCompletion = failOnCompletion;
    m_startStage = 0;
    setProgress(0);
    setErrorText({});
    setPhase(QStringLiteral("准备环境"));
    setState(Starting);

    if (failOnCompletion) {
        appendLog(QStringLiteral("WARN"), QStringLiteral("已开始一次预设失败的模拟启动。"));
    } else {
        appendLog(QStringLiteral("INFO"), QStringLiteral("收到启动请求。"));
    }

    scheduleTransition(600, generation);
}

void MockLauncher::scheduleTransition(int delayMilliseconds, quint64 generation)
{
    QTimer::singleShot(delayMilliseconds, this, [this, generation] {
        if (generation != m_generation) {
            return;
        }

        if (m_state == Starting) {
            advanceStart(generation);
        } else if (m_state == Stopping) {
            finishStop(generation);
        }
    });
}

void MockLauncher::advanceStart(quint64 generation)
{
    if (generation != m_generation || m_state != Starting) {
        return;
    }

    if (m_startStage == 0) {
        m_startStage = 1;
        setProgress(36);
        setPhase(QStringLiteral("启动模拟服务"));
        appendLog(QStringLiteral("INFO"), QStringLiteral("环境检查完成，正在启动模拟服务。"));
        scheduleTransition(700, generation);
        return;
    }

    if (m_startStage == 1) {
        m_startStage = 2;
        setProgress(72);
        setPhase(QStringLiteral("等待服务就绪"));
        appendLog(QStringLiteral("INFO"), QStringLiteral("模拟服务正在完成就绪检查。"));
        scheduleTransition(650, generation);
        return;
    }

    if (m_failOnCompletion) {
        m_failOnCompletion = false;
        setErrorText(QStringLiteral("模拟就绪检查超时，请重试。"));
        setPhase(QStringLiteral("启动失败"));
        setState(Failed);
        appendLog(QStringLiteral("ERROR"), m_errorText);
        return;
    }

    setProgress(100);
    setPhase(QStringLiteral("服务已就绪"));
    setState(Running);
    appendLog(QStringLiteral("INFO"), QStringLiteral("模拟服务已就绪，可进行后续操作。"));
}

void MockLauncher::finishStop(quint64 generation)
{
    if (generation != m_generation || m_state != Stopping) {
        return;
    }

    ++m_generation;
    setProgress(0);
    setErrorText({});
    setPhase(QStringLiteral("已停止"));
    setState(Idle);
    appendLog(QStringLiteral("INFO"), QStringLiteral("模拟服务已停止。"));
}

void MockLauncher::setState(State state)
{
    if (m_state == state) {
        return;
    }

    const bool previousCanStart = canStart();
    const bool previousCanStop = canStop();
    m_state = state;

    emit stateChanged();
    if (previousCanStart != canStart()) {
        emit canStartChanged();
    }
    if (previousCanStop != canStop()) {
        emit canStopChanged();
    }
}

void MockLauncher::setProgress(int progress)
{
    const int boundedProgress = std::clamp(progress, 0, 100);
    if (m_progress == boundedProgress) {
        return;
    }

    m_progress = boundedProgress;
    emit progressChanged();
}

void MockLauncher::setPhase(QString phase)
{
    if (m_phase == phase) {
        return;
    }

    m_phase = std::move(phase);
    emit phaseChanged();
}

void MockLauncher::setErrorText(QString errorText)
{
    if (m_errorText == errorText) {
        return;
    }

    m_errorText = std::move(errorText);
    emit errorTextChanged();
}

void MockLauncher::appendLog(QString level, QString message)
{
    m_logs.append(std::move(level), std::move(message));
}
