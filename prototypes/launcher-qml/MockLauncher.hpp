#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

class MockLauncherLogModel final : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role {
        TimestampRole = Qt::UserRole + 1,
        LevelRole,
        MessageRole,
    };

    explicit MockLauncherLogModel(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    void append(QString level, QString message);

private:
    struct Entry {
        QDateTime timestamp;
        QString level;
        QString message;
    };

    static constexpr qsizetype MaximumEntries = 250;
    QList<Entry> m_entries;
};

class MockLauncher final : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("MockLauncher is provided by the application")

    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString phase READ phase NOTIFY phaseChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(bool canStart READ canStart NOTIFY canStartChanged)
    Q_PROPERTY(bool canStop READ canStop NOTIFY canStopChanged)
    Q_PROPERTY(QString environmentName READ environmentName CONSTANT)
    Q_PROPERTY(QString endpoint READ endpoint CONSTANT)
    Q_PROPERTY(QAbstractItemModel* logs READ logs CONSTANT)

public:
    enum State {
        Idle,
        Starting,
        Running,
        Stopping,
        Failed,
    };
    Q_ENUM(State)

    explicit MockLauncher(QObject* parent = nullptr);

    [[nodiscard]] State state() const noexcept;
    [[nodiscard]] int progress() const noexcept;
    [[nodiscard]] QString phase() const;
    [[nodiscard]] QString errorText() const;
    [[nodiscard]] bool canStart() const noexcept;
    [[nodiscard]] bool canStop() const noexcept;
    [[nodiscard]] QString environmentName() const;
    [[nodiscard]] QString endpoint() const;
    [[nodiscard]] QAbstractItemModel* logs() noexcept;

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void failNextStart();

signals:
    void stateChanged();
    void progressChanged();
    void phaseChanged();
    void errorTextChanged();
    void canStartChanged();
    void canStopChanged();

private:
    void beginStart(bool failOnCompletion);
    void scheduleTransition(int delayMilliseconds, quint64 generation);
    void advanceStart(quint64 generation);
    void finishStop(quint64 generation);
    void setState(State state);
    void setProgress(int progress);
    void setPhase(QString phase);
    void setErrorText(QString errorText);
    void appendLog(QString level, QString message);

    State m_state = Idle;
    int m_progress = 0;
    QString m_phase = QStringLiteral("就绪");
    QString m_errorText;
    MockLauncherLogModel m_logs;
    quint64 m_generation = 0;
    int m_startStage = 0;
    bool m_failOnCompletion = false;
};
