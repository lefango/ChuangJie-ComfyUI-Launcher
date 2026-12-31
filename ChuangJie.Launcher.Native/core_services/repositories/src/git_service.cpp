#include "repository_internal.hpp"

#include "filesystem_support.hpp"
#include "network_transport.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QUrl>
#include <QUuid>

#include <algorithm>

namespace cj::repositories::detail {
namespace {

QJsonValue objectProperty(const QJsonObject& object, const QString& name)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value();
        }
    }
    return QJsonValue(QJsonValue::Undefined);
}

QStringList lines(const QString& text)
{
    QStringList result;
    for (QString line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        if (!line.isEmpty()) {
            result.append(line);
        }
    }
    return result;
}

QString trimmedLine(const QString& text)
{
    QString value = text;
    while (value.endsWith(QLatin1Char('\n')) || value.endsWith(QLatin1Char('\r'))) {
        value.chop(1);
    }
    return value;
}

QJsonObject stateToJson(const GitState& state)
{
    QJsonArray changes;
    for (const QString& change : state.changes) {
        changes.append(change);
    }
    return QJsonObject{
        {QStringLiteral("branch"), state.branch},
        {QStringLiteral("head"), state.head},
        {QStringLiteral("isDirty"), state.isDirty},
        {QStringLiteral("remote"), state.remote},
        {QStringLiteral("changes"), changes},
    };
}

QJsonObject revisionToJson(const GitRevision& revision)
{
    return QJsonObject{
        {QStringLiteral("hash"), revision.hash},
        {QStringLiteral("subject"), revision.subject},
        {QStringLiteral("date"), revision.date},
        {QStringLiteral("refs"), revision.refs},
    };
}

QJsonObject referenceToJson(const GitReference& reference)
{
    return QJsonObject{
        {QStringLiteral("name"), reference.name},
        {QStringLiteral("commitHash"), reference.commitHash},
        {QStringLiteral("subject"), reference.subject},
        {QStringLiteral("date"), reference.date},
        {QStringLiteral("kind"), reference.kind},
        {QStringLiteral("isCurrent"), reference.isCurrent},
        {QStringLiteral("isRemote"), reference.isRemote},
    };
}

QJsonArray changesToJson(const QStringList& changes)
{
    QJsonArray array;
    for (const QString& change : changes) {
        array.append(change);
    }
    return array;
}

} // namespace

GitService::GitService(const RepositoryHooks& hooks)
    : hooks_(hooks)
{
}

QStringList GitService::routedNetworkArguments(const GitContext& context, const QString& routeKey,
    const QString& routeUrl, const QStringList& arguments) const
{
    QStringList configured;
    if (routeKey != QStringLiteral("official") && !routeUrl.isEmpty()) {
        const QUrl url(routeUrl, QUrl::StrictMode);
        if (!cj::network::MirrorRouter::isValidCustomMirror(url)) {
            throw RepositoryError(QStringLiteral("invalid_network"),
                QStringLiteral("Git 线路地址无效，已停止网络操作。"));
        }
        QString prefix = url.toString(QUrl::FullyEncoded);
        while (prefix.endsWith(QLatin1Char('/'))) {
            prefix.chop(1);
        }
        if (context.channel == QStringLiteral("kernel") && routeKey == QStringLiteral("jihulab")) {
            configured.append(QStringLiteral("-c"));
            configured.append(QStringLiteral("url.%1.insteadOf=https://github.com/Comfy-Org/ComfyUI")
                                  .arg(prefix));
        } else {
            configured.append(QStringLiteral("-c"));
            configured.append(
                QStringLiteral("url.%1/https://github.com/.insteadOf=https://github.com/").arg(prefix));
        }
        configured.append(QStringLiteral("-c"));
        configured.append(QStringLiteral("credential.helper="));
        configured.append(QStringLiteral("-c"));
        configured.append(QStringLiteral("http.extraHeader="));
    }
    configured.append(arguments);
    return configured;
}

QVector<QPair<QString, QString>> GitService::networkRoutes(
    const GitContext& context, const QStringList& arguments) const
{
    QVector<QPair<QString, QString>> routes;

    if (context.mirrorsEnabled) {
        QString channel = context.channel.isEmpty() ? QStringLiteral("git") : context.channel;
        QString choice = QStringLiteral("auto");
        const QJsonValue selected = objectProperty(context.mirrors, channel);
        if (!selected.isUndefined() && !selected.isNull()) {
            if (!selected.isString()) {
                throw RepositoryError(QStringLiteral("invalid_network"),
                    QStringLiteral("Git 网络线路设置必须为字符串。"));
            }
            choice = selected.toString();
        }
        cj::network::RoutePolicy policy;
        policy.channel = channel;
        policy.choice = choice;
        policy.configuredUrl = context.gitMirrorPrefix;
        policy.enabled = true;
        const auto plan = cj::network::NetworkCommandRunner::plan(
            context.gitPath, arguments, cj::network::RoutePolicy{}, policy, cj::network::RoutePolicy{});
        for (const auto& source : plan.indexSources) {
            routes.append({source.key, source.url.toString(QUrl::FullyEncoded)});
        }
    }
    if (routes.isEmpty() && !context.gitMirrorPrefix.isEmpty()) {
        routes.append({QStringLiteral("custom"), context.gitMirrorPrefix});
    }
    if (routes.isEmpty()) {
        routes.append({QStringLiteral("official"), QStringLiteral("https://github.com")});
    }

    return routes;
}

ProcessResult GitService::runNetwork(const GitContext& context, const QStringList& arguments) const
{
    const QVector<QPair<QString, QString>> routes = networkRoutes(context, arguments);
    for (qsizetype index = 0; index < routes.size(); ++index) {
        const QString& routeKey = routes.at(index).first;
        const QString& routeUrl = routes.at(index).second;
        const ProcessResult result =
            run(context, routedNetworkArguments(context, routeKey, routeUrl, arguments), true);
        if (result.succeeded()) {
            return result;
        }
        if (index + 1 == routes.size()) {
            throw RepositoryError(QStringLiteral("command_failed"), joinFailure(result));
        }
        if (hooks_.log) {
            hooks_.log(QStringLiteral("Git 网络命令失败，切换备用线路 (%1/%2)")
                           .arg(index + 2)
                           .arg(routes.size()));
        }
    }
    throw RepositoryError(QStringLiteral("command_failed"), QStringLiteral("Git 网络命令失败"));
}

ProcessResult GitService::run(const GitContext& context, const QStringList& arguments, bool allowFailure) const
{
    if (hooks_.isCancelled && hooks_.isCancelled()) {
        throw RepositoryError(QStringLiteral("cancelled"), QStringLiteral("操作已取消"));
    }
    ProcessCommand command;
    command.executable = context.gitPath.isEmpty() ? QStringLiteral("git") : context.gitPath;
    command.arguments = QStringList{QStringLiteral("-c"), QStringLiteral("core.longpaths=true")};
    command.arguments.append(arguments);
    command.workingDirectory = context.repositoryPath;
    command.operationId = hooks_.operationId;
    if (!context.proxyAddress.isEmpty()) {
        command.environment.insert(QStringLiteral("HTTP_PROXY"), context.proxyAddress);
        command.environment.insert(QStringLiteral("HTTPS_PROXY"), context.proxyAddress);
        command.environment.insert(QStringLiteral("http_proxy"), context.proxyAddress);
        command.environment.insert(QStringLiteral("https_proxy"), context.proxyAddress);
    }
    if (!context.gitMirrorPrefix.isEmpty() || context.mirrorsEnabled) {
        command.environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
        command.environment.insert(QStringLiteral("GCM_INTERACTIVE"), QStringLiteral("Never"));
    }

    ProcessResult result;
    try {
        result = hooks_.processRunner(command);
    } catch (const RepositoryError&) {
        throw;
    } catch (const std::exception& error) {
        throw RepositoryError(QStringLiteral("command_failed"), QString::fromUtf8(error.what()));
    }
    if (hooks_.isCancelled && hooks_.isCancelled()) {
        throw RepositoryError(QStringLiteral("cancelled"), QStringLiteral("操作已取消"));
    }
    if (result.cancelled) {
        throw RepositoryError(QStringLiteral("cancelled"), QStringLiteral("操作已取消"));
    }
    if (result.timedOut) {
        throw RepositoryError(QStringLiteral("timeout"), QStringLiteral("命令执行超时"));
    }
    if (!allowFailure && !result.succeeded()) {
        throw RepositoryError(QStringLiteral("command_failed"), joinFailure(result));
    }
    return result;
}

void GitService::verifyCommit(const GitContext& context, const QString& revision) const
{
    validateRevision(revision);
    run(context, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), revision + QStringLiteral("^{commit}")});
}

bool GitService::revisionExists(const GitContext& context, const QString& revision) const
{
    if (revision.isEmpty() || revision.startsWith(QLatin1Char('-')) || containsControl(revision)) {
        return false;
    }
    return run(context,
               {QStringLiteral("rev-parse"), QStringLiteral("--verify"), revision + QStringLiteral("^{commit}")},
               true)
        .succeeded();
}

bool GitService::referenceExists(const GitContext& context, const QString& reference) const
{
    if (reference.isEmpty() || reference.startsWith(QLatin1Char('-')) || containsControl(reference)) {
        return false;
    }
    return run(context,
               {QStringLiteral("rev-parse"), QStringLiteral("--verify"), reference + QStringLiteral("^{commit}")},
               true)
        .succeeded();
}

GitState GitService::status(const GitContext& context) const
{
    GitState state;
    state.branch = trimmedLine(run(context, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")}).standardOutput);
    state.head = trimmedLine(run(context, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}).standardOutput);
    const ProcessResult changesResult =
        run(context, {QStringLiteral("status"), QStringLiteral("--porcelain=v1"), QStringLiteral("--untracked-files=normal")});
    state.changes = lines(changesResult.standardOutput);
    state.isDirty = !state.changes.isEmpty();
    const ProcessResult remoteResult =
        run(context, {QStringLiteral("config"), QStringLiteral("--get"), QStringLiteral("remote.origin.url")}, true);
    state.remote = trimmedLine(remoteResult.standardOutput);
    return state;
}

QVector<GitRevision> GitService::history(const GitContext& context, int count) const
{
    if (count < 1 || count > 1000) {
        throw RepositoryError(QStringLiteral("invalid_arguments"), QStringLiteral("count must be between 1 and 1000"));
    }
    const QString format = QStringLiteral("%H%x1f%s%x1f%ad%x1f%D%x1e");
    const ProcessResult result = run(context,
        {QStringLiteral("log"), QStringLiteral("-%1").arg(count), QStringLiteral("--date=short"),
         QStringLiteral("--pretty=format:") + format});
    QVector<GitRevision> revisions;
    const QStringList records = result.standardOutput.split(QChar(0x1e), Qt::SkipEmptyParts);
    revisions.reserve(records.size());
    for (const QString& record : records) {
        const QStringList fields = record.trimmed().split(QChar(0x1f));
        if (fields.size() != 4) {
            continue;
        }
        revisions.append(GitRevision{fields.at(0), fields.at(1), fields.at(2), fields.at(3)});
    }
    return revisions;
}

QVector<GitReference> GitService::references(const GitContext& context, const GitState* knownState) const
{
    // %00 becomes a NUL byte in Git's output. Embedding NUL in argv truncates
    // the argument on Windows, so the delimiter must stay an escape sequence.
    const QString format = QStringLiteral(
        "%(refname:short)%00%(objectname)%00%(*objectname)%00%(subject)%00%(*subject)%00"
        "%(committerdate:iso8601-strict)%00%(*committerdate:iso8601-strict)%00%(refname)");
    const QString tagPrefix = QStringLiteral("refs/tags/");
    const GitState state = knownState == nullptr ? status(context) : *knownState;
    const ProcessResult tagsResult = run(context,
        {QStringLiteral("for-each-ref"), QStringLiteral("--sort=-version:refname"),
         QStringLiteral("--format=") + format, QStringLiteral("refs/tags")});
    const ProcessResult branchesResult = run(context,
        {QStringLiteral("for-each-ref"), QStringLiteral("--sort=refname"),
         QStringLiteral("--format=") + format, QStringLiteral("refs/heads"), QStringLiteral("refs/remotes")});

    QVector<GitReference> all;
    QStringList combined = (tagsResult.standardOutput + QLatin1Char('\n') + branchesResult.standardOutput)
                               .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& entry : combined) {
        QString record = entry;
        if (record.endsWith(QLatin1Char('\r'))) {
            record.chop(1);
        }
        const QStringList fields = record.split(QChar(0));
        if (fields.size() != 8) {
            continue;
        }
        const QString fullRef = fields.at(7);
        const bool isTag = fullRef.startsWith(tagPrefix);
        const QString name = context.channel == QStringLiteral("kernel") && isTag
            ? fullRef.mid(tagPrefix.size())
            : fields.at(0);
        if (name.endsWith(QStringLiteral("/HEAD"))) {
            continue;
        }
        const QString peeledCommit = fields.at(2);
        const QString commit = peeledCommit.trimmed().isEmpty() ? fields.at(1) : peeledCommit;
        if (commit.trimmed().isEmpty()) {
            continue;
        }
        const QString peeledSubject = fields.at(4);
        const QString subject = peeledSubject.trimmed().isEmpty() ? fields.at(3) : peeledSubject;
        const QString peeledDate = fields.at(6);
        const QString date = peeledDate.trimmed().isEmpty() ? fields.at(5) : peeledDate;
        const QString kind = isTag ? QStringLiteral("稳定版") : QStringLiteral("开发版");
        const bool current = kind == QStringLiteral("稳定版")
            ? commit.compare(state.head, Qt::CaseInsensitive) == 0
            : name == state.branch;
        all.append(GitReference{
            name,
            commit,
            subject,
            date,
            kind,
            current,
            fullRef.startsWith(QStringLiteral("refs/remotes/")),
        });
    }
    return all;
}

QStringList GitService::branches(const GitContext& context) const
{
    const ProcessResult result = run(context,
        {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"),
         QStringLiteral("refs/heads"), QStringLiteral("refs/remotes"), QStringLiteral("refs/tags")});
    return lines(result.standardOutput);
}

void GitService::fetch(const GitContext& context) const
{
    runNetwork(context,
        {QStringLiteral("fetch"), QStringLiteral("--progress"), QStringLiteral("--prune"), QStringLiteral("--tags"),
         QStringLiteral("origin")});
}

void GitService::requireClean(const GitContext& context) const
{
    if (status(context).isDirty) {
        throw RepositoryError(QStringLiteral("dirty_worktree"),
            QStringLiteral("仓库有未提交修改，已停止版本操作；请先保存你的修改。"));
    }
}

void GitService::update(const GitContext& context) const
{
    requireClean(context);
    runNetwork(context, {QStringLiteral("pull"), QStringLiteral("--ff-only")});
}

void GitService::updateDefault(const GitContext& context) const
{
    requireClean(context);
    fetch(context);
    const ProcessResult head = run(context,
        {QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"), QStringLiteral("--short"),
         QStringLiteral("refs/remotes/origin/HEAD")}, true);
    QString target = head.succeeded() ? trimmedLine(head.standardOutput) : QString();
    if (target.trimmed().isEmpty()) {
        for (const QString& candidate : {QStringLiteral("origin/main"), QStringLiteral("origin/master")}) {
            if (revisionExists(context, candidate)) {
                target = candidate;
                break;
            }
        }
    }
    if (target.trimmed().isEmpty()) {
        throw RepositoryError(QStringLiteral("default_branch_missing"),
            QStringLiteral("未找到 origin 的默认分支，无法自动更新。"));
    }
    if (!revisionExists(context, target)) {
        throw RepositoryError(QStringLiteral("invalid_default_branch"),
            QStringLiteral("origin 默认分支无效，已保留当前版本。"));
    }
    const GitState state = status(context);
    const int separator = target.indexOf(QLatin1Char('/'));
    const QString targetBranch = separator < 0 ? target : target.mid(separator + 1);
    if (state.branch == targetBranch) {
        fastForward(context, target);
    } else {
        checkout(context, target);
    }
}

void GitService::fastForward(const GitContext& context, const QString& revision) const
{
    validateRevision(revision);
    requireClean(context);
    verifyCommit(context, revision);
    run(context, {QStringLiteral("merge"), QStringLiteral("--ff-only"), revision});
}

void GitService::checkout(const GitContext& context, const QString& revision) const
{
    validateRevision(revision);
    requireClean(context);
    verifyCommit(context, revision);
    run(context, {QStringLiteral("checkout"), revision});
}

void GitService::switchBranch(const GitContext& context, const QString& branchOrRemote) const
{
    validateRevision(branchOrRemote);
    requireClean(context);
    const ProcessResult localResult = run(context,
        {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/heads")});
    const QStringList local = lines(localResult.standardOutput);
    if (local.contains(branchOrRemote)) {
        run(context, {QStringLiteral("switch"), branchOrRemote});
        return;
    }

    const ProcessResult remoteResult = run(context,
        {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/remotes")});
    const QStringList remote = lines(remoteResult.standardOutput);
    if (!remote.contains(branchOrRemote) || branchOrRemote.endsWith(QStringLiteral("/HEAD"))) {
        throw RepositoryError(QStringLiteral("invalid_branch"), QStringLiteral("分支不存在或已过期"));
    }
    const int separator = branchOrRemote.indexOf(QLatin1Char('/'));
    if (separator <= 0 || separator == branchOrRemote.size() - 1) {
        throw RepositoryError(QStringLiteral("invalid_branch"), QStringLiteral("远程分支名称无效"));
    }
    const QString localName = branchOrRemote.mid(separator + 1);
    const ProcessResult format = run(context,
        {QStringLiteral("check-ref-format"), QStringLiteral("--branch"), localName}, true);
    if (!format.succeeded()) {
        throw RepositoryError(QStringLiteral("invalid_branch"), QStringLiteral("远程分支名称无效"));
    }
    if (local.contains(localName)) {
        run(context, {QStringLiteral("switch"), localName});
        return;
    }
    run(context, {QStringLiteral("switch"), QStringLiteral("--track"), QStringLiteral("--create"), localName, branchOrRemote});
}

void GitService::clone(const GitContext& context, const QString& repository, const QString& target) const
{
    validateRepository(repository);
    if (!QFileInfo(target).isAbsolute()) {
        throw RepositoryError(QStringLiteral("invalid_path"), QStringLiteral("克隆目标必须为绝对路径"));
    }
    const QString cleanTarget = QDir::cleanPath(QFileInfo(target).absoluteFilePath());
    if (pathExistsNoFollow(cleanTarget)) {
        throw RepositoryError(QStringLiteral("target_exists"),
            QStringLiteral("克隆目标已存在，已保留原目录。"));
    }
    const QFileInfo targetInfo(cleanTarget);
    const QString parentPath = targetInfo.absolutePath();
    if (!QDir().mkpath(parentPath)) {
        throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法创建克隆目标目录"));
    }
    const QString stage = QDir(parentPath).filePath(
        QStringLiteral(".chuangjie-clone-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    const QStringList cloneArguments{
        QStringLiteral("clone"), QStringLiteral("--progress"), QStringLiteral("--"), repository, stage,
    };
    const QVector<QPair<QString, QString>> routes = networkRoutes(context, cloneArguments);

    const auto removeStage = [&stage] {
        if (pathExistsNoFollow(stage) && !removeTreeNoFollow(stage)) {
            throw RepositoryError(QStringLiteral("io_error"), QStringLiteral("无法清理克隆临时目录"));
        }
    };
    auto fail = [&](const QString& code, const QString& message) {
        try {
            removeStage();
        } catch (const RepositoryError&) {
        }
        throw RepositoryError(code, message);
    };

    for (qsizetype index = 0; index < routes.size(); ++index) {
        removeStage();
        const ProcessResult result = run(
            context,
            routedNetworkArguments(context, routes.at(index).first, routes.at(index).second, cloneArguments),
            true);
        if (result.succeeded()) {
            if (pathExistsNoFollow(cleanTarget)) {
                fail(QStringLiteral("target_exists"),
                    QStringLiteral("克隆完成时目标目录已被创建，已保留目标目录。"));
            }
            if (!QFileInfo(stage).isDir()) {
                fail(QStringLiteral("clone_failed"), QStringLiteral("克隆结束后未找到源码目录。"));
            }
            if (!QDir().rename(stage, cleanTarget)) {
                fail(QStringLiteral("io_error"), QStringLiteral("无法将克隆结果移动到目标目录。"));
            }
            return;
        }
        if (index + 1 == routes.size()) {
            const QString message = joinFailure(result);
            fail(QStringLiteral("command_failed"), message);
        }
        if (hooks_.log) {
            hooks_.log(QStringLiteral("Git 克隆失败，切换备用线路 (%1/%2)")
                           .arg(index + 2)
                           .arg(routes.size()));
        }
    }
}

QString GitService::remoteUrl(const GitContext& context) const
{
    const ProcessResult result =
        run(context, {QStringLiteral("config"), QStringLiteral("--get"), QStringLiteral("remote.origin.url")}, true);
    return trimmedLine(result.standardOutput);
}

QJsonObject gitDispatch(const RepositoryHooks& hooks, const QString& operation, const QJsonObject& request)
{
    if (operation == QStringLiteral("git.validateRepository")) {
        const QString repository = stringValue(request, QStringLiteral("repository"));
        validateRepository(repository);
        return okWith(QJsonObject{{QStringLiteral("valid"), true}});
    }

    const GitProfile profile = parseProfile(request);
    const GitService git(hooks);

    const GitContext context = makeGitContext(
        profile, request, optionalString(request, QStringLiteral("channel"), QStringLiteral("git")));

    if (operation == QStringLiteral("git.status")) {
        return okWith(stateToJson(git.status(context)));
    }
    if (operation == QStringLiteral("git.history")) {
        const int count = intValue(request, QStringLiteral("count"), 50, 1, 1000);
        QJsonArray revisions;
        for (const GitRevision& revision : git.history(context, count)) {
            revisions.append(revisionToJson(revision));
        }
        return okWith(QJsonObject{{QStringLiteral("revisions"), revisions}});
    }
    if (operation == QStringLiteral("git.references")) {
        QJsonArray references;
        for (const GitReference& reference : git.references(context)) {
            references.append(referenceToJson(reference));
        }
        return okWith(QJsonObject{{QStringLiteral("references"), references}});
    }
    if (operation == QStringLiteral("git.branches")) {
        return okWith(QJsonObject{{QStringLiteral("branches"), changesToJson(git.branches(context))}});
    }
    if (operation == QStringLiteral("git.fetch")) {
        git.fetch(context);
        return ok();
    }
    if (operation == QStringLiteral("git.update")) {
        git.update(context);
        return ok();
    }
    if (operation == QStringLiteral("git.updateDefault")) {
        git.updateDefault(context);
        return ok();
    }
    if (operation == QStringLiteral("git.fastForward")) {
        git.fastForward(context, stringValue(request, QStringLiteral("revision")));
        return okWith(stateToJson(git.status(context)));
    }
    if (operation == QStringLiteral("git.checkout")) {
        git.checkout(context, stringValue(request, QStringLiteral("revision")));
        return okWith(stateToJson(git.status(context)));
    }
    if (operation == QStringLiteral("git.switchBranch")) {
        git.switchBranch(context, stringValue(request, QStringLiteral("branch")));
        return okWith(stateToJson(git.status(context)));
    }
    return failure(QStringLiteral("invalid_operation"), QStringLiteral("unsupported git operation"));
}

} // namespace cj::repositories::detail
