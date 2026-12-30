#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>

namespace cj::sharing {

struct ShareError {
    QString code;
    QString message;

    bool ok() const { return code.isEmpty(); }
    static ShareError success() { return {}; }
    static ShareError failure(const QString& code, const QString& message)
    {
        return ShareError{code, message};
    }
};

struct ShareCategory {
    QString id;
    QString name;
    QString parent;
    std::optional<QString> cover;
};

struct ShareMaterial {
    QString id;
    QString name;
    QString categoryId;
    QString note;
    std::optional<QString> cover;
    QString updatedAt;
};

struct ShareLibrary {
    qint64 revision = 0;
    QVector<ShareCategory> categories;
    QVector<ShareMaterial> materials;
};

struct ShareSelectionSnapshot {
    qint64 revision = 0;
    QVector<ShareCategory> categories;
    QVector<ShareMaterial> materials;
};

struct ShareSelection {
    bool all = false;
    QMap<QString, bool> categories;
    QMap<QString, bool> materials;

    static ShareSelection empty() { return {}; }
    QJsonObject toJson() const;
    static ShareError fromJson(const QJsonObject& object, ShareSelection* selection);
    ShareError validateForRequest() const;
    ShareError apply(const ShareLibrary& library, ShareSelectionSnapshot* snapshot) const;
};

struct ShareDefaults {
    ShareSelection selection;
    int duration = 1;
    QString unit = QStringLiteral("hours");
    QString note;
    std::optional<QString> protectedPassword;
};

struct MaterialShare {
    QString token;
    ShareSelection selection;
    QDateTime expiresAt;
    QString note;
    std::optional<QString> salt;
    std::optional<QString> passwordHash;
    bool cancelled = false;

    bool hasPassword() const { return passwordHash.has_value(); }
    bool verifyPassword(const QString& password) const;
    bool isExpired(const QDateTime& current) const { return expiresAt <= current; }
    QJsonObject toJson() const;
};

struct ShareSecretProtector {
    std::function<ShareError(const QString& plain, QString* protectedValue)> protect;
    std::function<ShareError(const QString& protectedValue, QString* plain)> unprotect;

    static ShareSecretProtector identity();
    static ShareSecretProtector windowsDpapi(
        const QByteArray& entropy = QByteArrayLiteral("ChuangJie Launcher Shares/LastDownloadPassword.v1"),
        const QString& description = QStringLiteral("ChuangJie Launcher share password"));
    static ShareSecretProtector defaultProtector();
    static ShareSecretProtector compatibleWithLegacy(const QString& executablePath, const QString& keyDirectory);
};

class ShareStore final {
public:
    using Clock = std::function<QDateTime()>;

    explicit ShareStore(QString directory, ShareSecretProtector protector = ShareSecretProtector::defaultProtector(),
        Clock clock = {});

    QString directory() const { return directory_; }
    QString filePath() const { return path_; }

    ShareError list(QVector<MaterialShare>* shares, ShareDefaults* defaults);
    ShareError find(const QString& token, std::optional<MaterialShare>* share, bool includeCancelled = false);
    ShareError create(const ShareSelection& selection, int duration, const QString& unit, const QString& note,
        const QString& password, bool reusePassword, MaterialShare* created);
    ShareError change(const QString& token, const QString& action,
        const std::optional<ShareSelection>& selection = std::nullopt);

    static bool isValidToken(const QString& token);
    static bool verifyPassword(const QString& password, const QString& saltBase64, const QString& hashBase64);
    static QByteArray derivePassword(const QString& password, const QByteArray& salt, int iterations = 600'000);

private:
    struct State {
        int version = 1;
        QVector<MaterialShare> shares;
        ShareDefaults defaults;
    };

    ShareError loadState(State* state, bool* changed);
    ShareError saveState(const State& state) const;
    QDateTime now() const;

    mutable QMutex mutex_;
    QString directory_;
    QString path_;
    ShareSecretProtector protector_;
    Clock clock_;
};

QString isoTime(const QDateTime& value);
QDateTime parseIsoTime(const QString& value);

} // namespace cj::sharing
