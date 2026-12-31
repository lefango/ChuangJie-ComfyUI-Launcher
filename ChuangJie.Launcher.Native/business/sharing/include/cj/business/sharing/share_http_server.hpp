#pragma once

#include "cj/business/sharing/share_preview.hpp"
#include "cj/business/sharing/share_relay.hpp"
#include "cj/business/sharing/share_store.hpp"

#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QFileInfo>
#include <QSet>
#include <QTcpServer>
#include <QTimer>
#include <QUrl>
#include <QVector>

#include <functional>
#include <memory>

namespace cj::sharing {

struct ShareLibraryPort {
    std::function<ShareError(ShareLibrary*)> load;
    std::function<QString(const QString&)> resolvePath;

    static ShareLibraryPort filesystem(const QString& installationRoot);
    static ShareLibraryPort fromLibraryRoot(const QString& libraryRoot);
};

struct ShareHttpServerOptions {
    QString staticDirectory;
    QString logDirectory;
    QString libraryRoot;
    QUrl primaryOrigin;
    QVector<QUrl> relays;
    std::function<ShareRoutes()> routes;
    ShareLibraryPort* library = nullptr;
    PreviewConverter preview;
    ShareStore::Clock clock;
    std::function<void(const QString&)> reportError;
};

class ShareHttpServer final : public QObject {
    Q_OBJECT
public:
    explicit ShareHttpServer(ShareStore& store, ShareHttpServerOptions options, QObject* parent = nullptr);
    ~ShareHttpServer() override;

    ShareError start(quint16 port = 0);
    void stop();
    bool running() const;
    QUrl origin() const;

private:
    struct Request;
    struct Response;
    struct Connection;
    struct Ticket;
    struct ArchiveJob;

    void acceptConnection();
    void processBuffer(Connection* connection);
    void handleRequest(Connection* connection, Request request);
    void handleCatalog(Connection* connection, const Request& request, const MaterialShare& share);
    void handlePreview(Connection* connection, const Request& request, const MaterialShare& share);
    void handleUnlock(Connection* connection, const Request& request, const MaterialShare& share);
    void handleDownload(Connection* connection, const Request& request, const MaterialShare& share);
    void handlePrepareArchive(Connection* connection, const Request& request, const MaterialShare& share);
    void handleBatchArchive(Connection* connection, const Request& request, const MaterialShare& share);
    void handleArchiveFile(Connection* connection, const Request& request, const MaterialShare& share,
        bool head);
    void handleReleaseArchive(Connection* connection, const Request& request, const MaterialShare& share);
    void handleStatic(Connection* connection, const Request& request, const MaterialShare& share,
        const QString& name);
    void handleRelayPreflight(Connection* connection, const Request& request);

    bool findShare(const QString& token, MaterialShare* share, bool includeCancelled = false);
    bool authorized(const Request& request, const MaterialShare& share) const;
    bool acceptJson(const Request& request) const;
    QByteArray cookieValue(const QString& token) const;
    ShareError snapshot(const MaterialShare& share, ShareSelectionSnapshot* result);
    ShareError openMaterial(const QString& token, const QString& materialId, const QString& relative,
        QString* fullPath);
    void logAction(const QString& action, const MaterialShare& share, const Request& request,
        int count = -1, const QString& materialId = {});
    void releaseConnection(Connection* connection, quint64 id);
    void expireArchives();
    void releaseJob(const QString& ticket);
    void writeResponse(Connection* connection, Response response, bool head);
    void writeRangeOrWhole(Connection* connection, Response response, const Request& request, bool head);
    QByteArray etagFor(const QString& token, const ShareMaterial& material, const QString& fullPath,
        const QFileInfo& info) const;

    ShareStore& store_;
    ShareHttpServerOptions options_;
    ShareRelayAccess relay_;
    QTcpServer server_;
    QHash<Connection*, std::shared_ptr<Connection>> connections_;
    QHash<QString, Ticket> tickets_;
    QHash<QString, std::shared_ptr<ArchiveJob>> archives_;
    int activeArchiveSlots_ = 0;
    quint64 nextConnectionId_ = 0;
    mutable QMutex stateMutex_;
    QByteArray cookieKey_;
    QTimer archiveTimer_;
};

} // namespace cj::sharing
