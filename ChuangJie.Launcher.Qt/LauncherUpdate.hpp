#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

#include <atomic>

class QNetworkReply;

class LauncherUpdate final : public QObject
{
    Q_OBJECT

public:
    explicit LauncherUpdate(QString dataRoot, QObject* parent = nullptr);
    ~LauncherUpdate() override;

    void execute(const QVariantMap& payload, const QJsonObject& settings);
    void cancel();
    [[nodiscard]] bool active() const;
    [[nodiscard]] QVariantMap state() const;
    [[nodiscard]] bool launchInstaller();
    void waitForIdle();
    void deferInstall(const QString& reason);

signals:
    void eventReceived(const QVariantMap& event);
    void downloadRequested();
    void installRequested();

private:
    struct Release {
        QString version;
        QString fileName;
        QUrl url;
        qint64 size = 0;
        QByteArray sha256;
        QString notes;
    };
    enum class Stage { Idle, Checking, Waiting, Downloading, Ready, Installing };

    void check(const QJsonObject& network);
    void requestRelease(bool fallback);
    void finishCheck(QNetworkReply* reply, bool fallback);
    void download(const QJsonObject& network);
    void updateProgress();
    void publish(const QString& message);
    void finish(const QString& message);

    QString m_dataRoot;
    QString m_appRoot;
    QString m_installationRoot;
    QString m_installerPath;
    QString m_message = QStringLiteral("尚未检查新版本");
    QByteArray m_response;
    Release m_release;
    Stage m_stage = Stage::Idle;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QThreadPool m_worker;
    QTimer m_progress;
    QTimer m_idleRetry;
    QElapsedTimer m_elapsed;
    std::atomic_bool m_cancelled = false;
    std::atomic<qint64> m_downloaded = 0;
};
