#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariant>
#include <QVariantMap>

// Persists a small, fixed set of QML-owned JSON values below --data-root.
// It is deliberately separate from settings.json so UI drafts and browser-era
// state cannot overwrite launcher configuration.
class LauncherLocalStore final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    explicit LauncherLocalStore(QString dataRoot, QObject* parent = nullptr);

    [[nodiscard]] QString error() const;
    [[nodiscard]] QString filePath() const;
    [[nodiscard]] QStringList allowedKeys() const;

    Q_INVOKABLE QVariant read(const QString& key);
    Q_INVOKABLE bool write(const QString& key, const QVariant& value);
    Q_INVOKABLE bool remove(const QString& key);
    Q_INVOKABLE QVariantMap importLegacyJsonFile(const QUrl& fileUrl,
                                                 const QStringList& allowedKeys);
    Q_INVOKABLE void readLegacyAgentStorage();

signals:
    void valueChanged(const QString& key);
    void storeError(const QString& message);
    void errorChanged();
    void legacyAgentStorageRead(const QVariantMap& result);

private:
    [[nodiscard]] bool validateKey(const QString& key);
    [[nodiscard]] bool load();
    [[nodiscard]] bool mutate(const QString& key, const QVariant* value, QString* error,
                              QVariantMap* merged = nullptr);
    void setError(const QString& message);

    QString m_dataRoot;
    QString m_filePath;
    QVariantMap m_values;
    QString m_error;
    bool m_loaded = false;
    bool m_readingLegacyAgents = false;
};
