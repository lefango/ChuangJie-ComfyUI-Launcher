#pragma once

#include "cj/business/sharing/share_preview.hpp"
#include "cj/business/sharing/share_relay.hpp"
#include "cj/business/sharing/share_store.hpp"
#include "cj/business/sharing/share_http_server.hpp"

#include <QJsonObject>
#include <QObject>
#include <QDateTime>
#include <QTimer>
#include <QUrl>
#include <QVector>

#include <functional>
#include <memory>

namespace cj::sharing {

class ShareHttpServer;

struct ShareServiceOptions {
    QString dataDirectory;
    QString libraryRoot;
    QString logDirectory;
    QString staticDirectory;
    QUrl primaryOrigin;
    QVector<QUrl> publicRelays;
    std::function<ShareRoutes()> routes;
    bool startHttp = true;
    ShareSecretProtector protector;
    QString passwordHelperPath;
    ShareStore::Clock clock;
    QDateTime fixedTime;
    PreviewConverter preview;
    ShareLibraryPort library;
    bool allowLocalUrls = false;
};

struct ShareResultEvent {
    QString requestId;
    bool ok = false;
    QJsonObject payload;
    QString errorCode;
    QString error;
};

class ShareService final : public QObject {
    Q_OBJECT
public:
    explicit ShareService(ShareServiceOptions options, QObject* parent = nullptr);
    ~ShareService() override;

    ShareError start();
    void stop();
    bool running() const;
    QUrl localOrigin() const;
    ShareRoutes routes() const;
    ShareStore& store();
    QString lastError() const;

    ShareResultEvent dispatch(const QString& requestId, const QString& action, const QJsonObject& body);
    QJsonObject listState() const;
    QUrl publicOrigin() const;

    QString defaultStaticDirectory() const;

signals:
    void resultReady(const cj::sharing::ShareResultEvent& event);
    void errorReported(const QString& message);

private:
    QJsonObject makeState(bool ok, const QString& requestId, const QString& error = {}) const;
    void reportError(const QString& message);

    ShareServiceOptions options_;
    ShareLibraryPort library_;
    std::unique_ptr<ShareStore> store_;
    std::unique_ptr<ShareHttpServer> server_;
    QTimer maintenance_;
    QString lastError_;
};

} // namespace cj::sharing
