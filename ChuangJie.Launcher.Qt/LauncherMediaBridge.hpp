#pragma once

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

// Resolves the two virtual HTTPS origins used by the original web UI into
// root-confined local files. QML can bind Image.source/video source to
// resolveUrl() instead of receiving an unconstrained filesystem API.
class LauncherMediaBridge final : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS

public:
    LauncherMediaBridge(QString installationRoot, QString imageLibraryRoot,
                        QObject* parent = nullptr);

    Q_INVOKABLE QUrl resolveUrl(const QString& virtualUrl) const;
    Q_INVOKABLE QString resolveLocalPath(const QString& virtualUrl) const;
    Q_INVOKABLE bool isSupportedUrl(const QString& virtualUrl) const;
    Q_INVOKABLE QVariantMap prepareCover(const QUrl& selectedFile) const;
    Q_INVOKABLE QVariantMap prepareMaterialImage(const QUrl& selectedFile) const;

private:
    [[nodiscard]] QString resolve(const QString& virtualUrl) const;

    QString m_installationRoot;
    QString m_imageLibraryRoot;
};
