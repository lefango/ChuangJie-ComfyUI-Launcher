#pragma once

#include <QJsonObject>
#include <QList>
#include <QNetworkProxy>
#include <QString>
#include <QStringList>

#include <functional>

namespace cj::native {

struct AttentionWheel {
    QString name;
    QString url;
    QString sha256;
};

struct AttentionCatalogRequest {
    QString pythonTag;
    QString torchVersion;
    QString cudaRuntime;
    QStringList caps;
    QNetworkProxy proxy = QNetworkProxy(QNetworkProxy::DefaultProxy);
    int timeoutMs = 120'000;
};

struct AttentionCatalogResult {
    bool ok = false;
    QList<AttentionWheel> wheels;
    QString code;
    QString message;
    bool retryable = false;
};

using AttentionCatalogCancelled = std::function<bool()>;
using AttentionCatalogProgress = std::function<void(const QJsonObject&)>;

// Synchronous, read-only selection of the official Windows x64 SageAttention and
// Triton wheels. Call from a background thread. Never installs, never changes
// PyTorch, and never writes to disk. Cancellation is polled during network I/O
// and retry delays; timeoutMs bounds the whole selection.
AttentionCatalogResult selectAttentionWheels(
    const AttentionCatalogRequest& request,
    AttentionCatalogCancelled cancelled = {},
    AttentionCatalogProgress progress = {});

QJsonObject attentionWheelsToJson(const AttentionCatalogResult& result);
QStringList attentionCatalogOperations();

} // namespace cj::native
