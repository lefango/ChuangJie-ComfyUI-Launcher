#pragma once

#include <QMap>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <stdexcept>

namespace cj::repositories {

struct ProcessCommand {
    QString executable;
    QStringList arguments;
    QString workingDirectory;
    QMap<QString, QString> environment;
    QString operationId;
};

struct ProcessResult {
    int exitCode = -1;
    QString standardOutput;
    QString standardError;
    bool timedOut = false;
    bool cancelled = false;

    [[nodiscard]] bool succeeded() const
    {
        return exitCode == 0 && !timedOut && !cancelled;
    }
};

using ProcessRunner = std::function<ProcessResult(const ProcessCommand&)>;
using DependencyInspector = std::function<QStringList(const QString& pythonPath, const QString& comfyPath)>;
using DependencyInstaller = std::function<void(const QStringList& missing)>;
using DependencyRepair = std::function<QJsonObject(const std::function<void()>& validateCheckout)>;
using LogCallback = std::function<void(const QString&)>;

struct RepositoryHooks {
    ProcessRunner processRunner;
    DependencyInspector inspectDependencies;
    DependencyInstaller installDependencies;
    LogCallback log;
    std::function<bool()> isCancelled;
    QString operationId;
    DependencyRepair repairDependencies;
};

class RepositoryError final : public std::runtime_error {
public:
    RepositoryError(QString code, QString message);

    [[nodiscard]] const QString& code() const;

private:
    QString code_;
};

class RepositoryService final {
public:
    explicit RepositoryService(RepositoryHooks hooks = {});

    [[nodiscard]] QStringList operations() const;
    [[nodiscard]] QJsonObject invoke(const QString& operation, const QJsonObject& request) const;

    static QStringList operationNames();

private:
    RepositoryHooks hooks_;
};

QStringList operations();
QJsonObject invoke(const QString& operation, const QJsonObject& request);

} // namespace cj::repositories
