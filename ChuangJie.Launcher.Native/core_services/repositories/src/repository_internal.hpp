#pragma once

#include "cj/core/repositories.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace cj::repositories::detail {

QJsonObject ok();
QJsonObject okWith(const QJsonObject& fields);
QJsonObject failure(const QString& code, const QString& message);

QString stringValue(const QJsonObject& object, const QString& name);
QString optionalString(const QJsonObject& object, const QString& name, const QString& fallback = {});
bool boolValue(const QJsonObject& object, const QString& name, bool fallback = false);
int intValue(const QJsonObject& object, const QString& name, int fallback, int minimum, int maximum);

bool containsControl(const QString& value);
void requireSafeName(const QString& value, const QString& label, const QString& code);
void validateRevision(const QString& revision);
void validateRepository(const QString& repository);

QString normalizeAbsolutePath(const QString& value, const QString& label);
QString normalizeGitMirrorPrefix(const QString& value);
QString joinFailure(const ProcessResult& result);

struct GitProfile {
    QString id;
    QString comfyPath;
    QString pythonPath;
    QString gitPath = QStringLiteral("git");
};

GitProfile parseProfile(const QJsonObject& request);
QJsonObject parseNetwork(const QJsonObject& request);
QString requestGitMirrorPrefix(const QJsonObject& request);

struct GitContext {
    QString repositoryPath;
    QString gitPath;
    QString channel = QStringLiteral("git");
    QString gitMirrorPrefix;
    QString proxyAddress;
    bool mirrorsEnabled = false;
    QJsonObject mirrors;
};

GitContext makeGitContext(const GitProfile& profile, const QJsonObject& request,
    const QString& channel, const QString& repositoryPath = {});

struct GitState {
    QString branch;
    QString head;
    bool isDirty = false;
    QString remote;
    QStringList changes;
};

struct GitRevision {
    QString hash;
    QString subject;
    QString date;
    QString refs;
};

struct GitReference {
    QString name;
    QString commitHash;
    QString subject;
    QString date;
    QString kind;
    bool isCurrent = false;
    bool isRemote = false;
    QString publishedAt;
};

class GitService final {
public:
    explicit GitService(const RepositoryHooks& hooks);

    GitState status(const GitContext& context) const;
    QVector<GitRevision> history(const GitContext& context, int count) const;
    QVector<GitReference> references(const GitContext& context, const GitState* knownState = nullptr) const;
    QStringList branches(const GitContext& context) const;
    void fetch(const GitContext& context) const;
    void update(const GitContext& context) const;
    void updateDefault(const GitContext& context) const;
    void fastForward(const GitContext& context, const QString& revision) const;
    void checkout(const GitContext& context, const QString& revision) const;
    void switchBranch(const GitContext& context, const QString& branchOrRemote) const;
    void clone(const GitContext& context, const QString& repository, const QString& target) const;
    void requireClean(const GitContext& context) const;
    QString remoteUrl(const GitContext& context) const;
    bool revisionExists(const GitContext& context, const QString& revision) const;
    bool referenceExists(const GitContext& context, const QString& reference) const;
    ProcessResult run(const GitContext& context, const QStringList& arguments, bool allowFailure = false) const;

private:
    QVector<QPair<QString, QString>> networkRoutes(
        const GitContext& context, const QStringList& arguments) const;
    QStringList routedNetworkArguments(const GitContext& context, const QString& routeKey,
        const QString& routeUrl, const QStringList& arguments) const;
    ProcessResult runNetwork(const GitContext& context, const QStringList& arguments) const;
    void verifyCommit(const GitContext& context, const QString& revision) const;

    RepositoryHooks hooks_;
};

QJsonObject gitDispatch(const RepositoryHooks& hooks, const QString& operation, const QJsonObject& request);

ProcessRunner defaultProcessRunner();

} // namespace cj::repositories::detail
