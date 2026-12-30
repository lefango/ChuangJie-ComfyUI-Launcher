#include "cj/core/repositories.hpp"
#include "kernel_service.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringList>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

struct RequirementFailure final : public std::runtime_error {
    using std::runtime_error::runtime_error;
};

void require(bool condition, const char* expression, int line)
{
    if (!condition) {
        throw RequirementFailure(QStringLiteral("line %1: %2").arg(line).arg(QLatin1String(expression))
                                     .toStdString());
    }
}

#define REQUIRE(expression) require(static_cast<bool>(expression), #expression, __LINE__)

QString git(const QString& directory, const QStringList& arguments, bool allowFailure = false)
{
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_CONFIG_NOSYSTEM"), QStringLiteral("1"));
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.setProgram(QStringLiteral("git"));
    process.setArguments(arguments);
    process.start();
    if (!process.waitForStarted(10000)) {
        throw RequirementFailure(QStringLiteral("git did not start: %1").arg(process.errorString()).toStdString());
    }
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        throw RequirementFailure(QStringLiteral("git timed out: %1").arg(arguments.join(QLatin1Char(' '))).toStdString());
    }
    const QString standardOutput = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    const QString standardError = QString::fromUtf8(process.readAllStandardError()).trimmed();
    if (!allowFailure && process.exitCode() != 0) {
        throw RequirementFailure(
            QStringLiteral("git %1 failed (%2): %3\n%4")
                .arg(arguments.join(QLatin1Char(' ')))
                .arg(process.exitCode())
                .arg(standardError, standardOutput)
                .toStdString());
    }
    return standardOutput;
}

void configureRepository(const QString& directory)
{
    git(directory, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    git(directory, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@example.invalid")});
    git(directory, {QStringLiteral("config"), QStringLiteral("core.autocrlf"), QStringLiteral("false")});
}

void writeFile(const QString& path, const QByteArray& content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(content) != content.size()) {
        throw RequirementFailure(QStringLiteral("unable to write fixture file: %1").arg(path).toStdString());
    }
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        throw RequirementFailure(QStringLiteral("unable to read fixture file: %1").arg(path).toStdString());
    }
    return file.readAll();
}

bool gitSucceeds(const QString& directory, const QStringList& arguments)
{
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_CONFIG_NOSYSTEM"), QStringLiteral("1"));
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.setProgram(QStringLiteral("git"));
    process.setArguments(arguments);
    process.start();
    if (!process.waitForStarted(10000) || !process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(5000);
        return false;
    }
    return process.exitCode() == 0;
}

void createJunction(const QString& link, const QString& target)
{
#if defined(_WIN32)
    QProcess process;
    process.setProgram(QStringLiteral("cmd.exe"));
    process.setArguments({
        QStringLiteral("/c"),
        QStringLiteral("mklink"),
        QStringLiteral("/J"),
        QDir::toNativeSeparators(link),
        QDir::toNativeSeparators(target),
    });
    process.start();
    if (!process.waitForStarted(10000) || !process.waitForFinished(15000)
        || process.exitCode() != 0) {
        throw RequirementFailure(
            QStringLiteral("unable to create junction: %1")
                .arg(QString::fromUtf8(process.readAllStandardError()))
                .toStdString());
    }
#else
    Q_UNUSED(link)
    Q_UNUSED(target)
    throw RequirementFailure("junctions are Windows-specific");
#endif
}

void commitAll(const QString& directory, const QString& message)
{
    git(directory, {QStringLiteral("add"), QStringLiteral("--all")});
    git(directory, {QStringLiteral("commit"), QStringLiteral("-m"), message});
}

QJsonObject profile(const QString& repositoryPath)
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("fixture")},
        {QStringLiteral("comfyPath"), QDir::cleanPath(repositoryPath)},
        {QStringLiteral("gitPath"), QStringLiteral("git")},
    };
}

QJsonObject requestFor(const QString& repositoryPath)
{
    return QJsonObject{{QStringLiteral("profile"), profile(repositoryPath)}};
}

QJsonObject call(cj::repositories::RepositoryService& service,
    const QString& operation, const QJsonObject& request)
{
    return service.invoke(operation, request);
}

QJsonObject requireSuccess(cj::repositories::RepositoryService& service,
    const QString& operation, const QJsonObject& request)
{
    const QJsonObject response = call(service, operation, request);
    if (!response.value(QStringLiteral("ok")).toBool()) {
        throw RequirementFailure(
            QStringLiteral("%1 failed: %2 %3")
                .arg(operation,
                     response.value(QStringLiteral("code")).toString(),
                     response.value(QStringLiteral("message")).toString())
                .toStdString());
    }
    return response;
}

QString requireFailure(cj::repositories::RepositoryService& service,
    const QString& operation, const QJsonObject& request, const QString& expectedCode)
{
    const QJsonObject response = call(service, operation, request);
    REQUIRE(!response.value(QStringLiteral("ok")).toBool());
    const QString code = response.value(QStringLiteral("code")).toString();
    REQUIRE(code == expectedCode);
    return response.value(QStringLiteral("message")).toString();
}

QJsonObject findReference(const QJsonObject& response, const QString& name, const QString& kind)
{
    for (const QJsonValue& value : response.value(QStringLiteral("references")).toArray()) {
        const QJsonObject reference = value.toObject();
        if (reference.value(QStringLiteral("name")).toString() == name
            && reference.value(QStringLiteral("kind")).toString() == kind) {
            return reference;
        }
    }
    throw RequirementFailure(QStringLiteral("reference not found: %1").arg(name).toStdString());
}

struct Fixture {
    QTemporaryDir temporary;
    QString root;
    QString remote;

    Fixture()
    {
        REQUIRE(temporary.isValid());
        root = QDir(temporary.path()).filePath(QStringLiteral("仓库 空格"));
        remote = QDir(temporary.path()).filePath(QStringLiteral("远端 仓库.git"));
        REQUIRE(QDir().mkpath(root));
        git(root, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")});
        configureRepository(root);
    }

    void initialCommit()
    {
        writeFile(QDir(root).filePath(QStringLiteral("a.txt")), "one\n");
        commitAll(root, QStringLiteral("第一 次提交"));
        git(root, {QStringLiteral("tag"), QStringLiteral("-a"), QStringLiteral("v1.0.0"),
                   QStringLiteral("-m"), QStringLiteral("发布 标签")});
        writeFile(QDir(root).filePath(QStringLiteral("b.txt")), "two\n");
        commitAll(root, QStringLiteral("主题\t带制表符"));
    }

    void addRemote()
    {
        git(temporary.path(), {QStringLiteral("init"), QStringLiteral("--bare"), remote});
        git(temporary.path(), {QStringLiteral("--git-dir"), remote,
                               QStringLiteral("symbolic-ref"), QStringLiteral("HEAD"),
                               QStringLiteral("refs/heads/main")});
        git(root, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), remote});
        git(root, {QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("origin"), QStringLiteral("main")});
    }
};

void validateRepository()
{
    cj::repositories::RepositoryService service;
    REQUIRE(service.operations().contains(QStringLiteral("git.status")));

    Fixture fixture;
    auto validate = [&](const QString& value) {
        return call(service, QStringLiteral("git.validateRepository"),
            QJsonObject{{QStringLiteral("repository"), value}});
    };
    REQUIRE(validate(fixture.root).value(QStringLiteral("ok")).toBool());
    REQUIRE(validate(QStringLiteral("https://github.com/Comfy-Org/ComfyUI.git"))
                .value(QStringLiteral("ok"))
                .toBool());
    REQUIRE(validate(QStringLiteral("ssh://git@github.com/Comfy-Org/ComfyUI.git"))
                .value(QStringLiteral("ok"))
                .toBool());
    REQUIRE(!validate(QStringLiteral("relative/path")).value(QStringLiteral("ok")).toBool());
    REQUIRE(validate(QStringLiteral("-u")).value(QStringLiteral("code")).toString()
            == QStringLiteral("invalid_repository"));
    REQUIRE(validate(QStringLiteral("https://github.com/a/b\u0001"))
                .value(QStringLiteral("code"))
                .toString()
            == QStringLiteral("invalid_repository"));
}

void statusHistoryBranchesAndReferences()
{
    Fixture fixture;
    fixture.initialCommit();
    const QString firstCommit = git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD~1")});
    const QString secondCommit = git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(fixture.root, {QStringLiteral("branch"), QStringLiteral("feature/中文"), firstCommit});
    fixture.addRemote();

    cj::repositories::RepositoryService service;
    const QJsonObject request = requestFor(fixture.root);
    const QJsonObject state = requireSuccess(service, QStringLiteral("git.status"), request);
    REQUIRE(state.value(QStringLiteral("branch")).toString() == QStringLiteral("main"));
    REQUIRE(state.value(QStringLiteral("head")).toString() == secondCommit);
    REQUIRE(!state.value(QStringLiteral("isDirty")).toBool());
    REQUIRE(state.value(QStringLiteral("remote")).toString().contains(QStringLiteral("远端 仓库.git")));

    const QJsonObject history = requireSuccess(service, QStringLiteral("git.history"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)}, {QStringLiteral("count"), 10}});
    const QJsonArray revisions = history.value(QStringLiteral("revisions")).toArray();
    REQUIRE(revisions.size() == 2);
    REQUIRE(revisions.at(0).toObject().value(QStringLiteral("hash")).toString() == secondCommit);
    REQUIRE(revisions.at(0).toObject().value(QStringLiteral("subject")).toString().contains(QLatin1Char('\t')));
    REQUIRE(revisions.at(1).toObject().value(QStringLiteral("subject")).toString() == QStringLiteral("第一 次提交"));

    const QJsonArray branches = requireSuccess(service, QStringLiteral("git.branches"), request)
                                    .value(QStringLiteral("branches"))
                                    .toArray();
    REQUIRE(branches.contains(QStringLiteral("main")));
    REQUIRE(branches.contains(QStringLiteral("feature/中文")));
    REQUIRE(branches.contains(QStringLiteral("origin/main")));

    const QJsonObject references = requireSuccess(service, QStringLiteral("git.references"), request);
    const QJsonObject tag = findReference(references, QStringLiteral("v1.0.0"), QStringLiteral("稳定版"));
    REQUIRE(tag.value(QStringLiteral("commitHash")).toString() == firstCommit);
    REQUIRE(tag.value(QStringLiteral("subject")).toString() == QStringLiteral("第一 次提交"));
    REQUIRE(!tag.value(QStringLiteral("isCurrent")).toBool());
    const QJsonObject main = findReference(references, QStringLiteral("main"), QStringLiteral("开发版"));
    REQUIRE(main.value(QStringLiteral("commitHash")).toString() == secondCommit);
    REQUIRE(main.value(QStringLiteral("isCurrent")).toBool());
    const QJsonObject remoteMain = findReference(references, QStringLiteral("origin/main"), QStringLiteral("开发版"));
    REQUIRE(remoteMain.value(QStringLiteral("isRemote")).toBool());
    REQUIRE(remoteMain.value(QStringLiteral("commitHash")).toString() == secondCommit);
}

void dirtyProtectionAndSwitch()
{
    Fixture fixture;
    fixture.initialCommit();
    const QString firstCommit = git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD~1")});
    const QString originalHead = git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(fixture.root, {QStringLiteral("branch"), QStringLiteral("feature/中文"), firstCommit});

    cj::repositories::RepositoryService service;
    const QJsonObject cleanRequest = requestFor(fixture.root);
    requireSuccess(service, QStringLiteral("git.switchBranch"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("branch"), QStringLiteral("feature/中文")}});
    REQUIRE(requireSuccess(service, QStringLiteral("git.status"), cleanRequest)
                .value(QStringLiteral("branch"))
                .toString()
            == QStringLiteral("feature/中文"));
    requireSuccess(service, QStringLiteral("git.switchBranch"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("branch"), QStringLiteral("main")}});

    writeFile(QDir(fixture.root).filePath(QStringLiteral("a.txt")), "local edit\n");
    writeFile(QDir(fixture.root).filePath(QStringLiteral("untracked.txt")), "user data\n");

    const QJsonObject fastForwardRequest{
        {QStringLiteral("profile"), profile(fixture.root)},
        {QStringLiteral("revision"), firstCommit},
    };
    requireFailure(service, QStringLiteral("git.fastForward"), fastForwardRequest,
        QStringLiteral("dirty_worktree"));
    requireFailure(service, QStringLiteral("git.checkout"), fastForwardRequest,
        QStringLiteral("dirty_worktree"));
    requireFailure(service, QStringLiteral("git.switchBranch"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("branch"), QStringLiteral("feature/中文")}},
        QStringLiteral("dirty_worktree"));

    REQUIRE(git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == originalHead);
    REQUIRE(readFile(QDir(fixture.root).filePath(QStringLiteral("a.txt"))) == QByteArray("local edit\n"));
    REQUIRE(readFile(QDir(fixture.root).filePath(QStringLiteral("untracked.txt"))) == QByteArray("user data\n"));
}

void fastForwardDivergenceAndOptionInjection()
{
    Fixture fixture;
    fixture.initialCommit();
    fixture.addRemote();

    const QString otherClone = QDir(fixture.temporary.path()).filePath(QStringLiteral("第二个 克隆"));
    git(fixture.temporary.path(), {QStringLiteral("clone"), QStringLiteral("--branch"), QStringLiteral("main"),
                                   fixture.remote, otherClone});
    configureRepository(otherClone);
    writeFile(QDir(otherClone).filePath(QStringLiteral("remote.txt")), "remote advance\n");
    commitAll(otherClone, QStringLiteral("远端推进"));
    git(otherClone, {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")});
    const QString remoteCommit = git(otherClone, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});

    cj::repositories::RepositoryService service;
    const QJsonObject request = requestFor(fixture.root);
    requireSuccess(service, QStringLiteral("git.fetch"), request);
    const QJsonObject advanced = requireSuccess(service, QStringLiteral("git.fastForward"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("revision"), QStringLiteral("origin/main")}});
    REQUIRE(advanced.value(QStringLiteral("head")).toString() == remoteCommit);
    REQUIRE(readFile(QDir(fixture.root).filePath(QStringLiteral("remote.txt"))) == QByteArray("remote advance\n"));

    writeFile(QDir(fixture.root).filePath(QStringLiteral("local.txt")), "local divergence\n");
    commitAll(fixture.root, QStringLiteral("本地分歧"));
    const QString divergentHead = git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    writeFile(QDir(otherClone).filePath(QStringLiteral("remote2.txt")), "remote second\n");
    commitAll(otherClone, QStringLiteral("远端再次推进"));
    git(otherClone, {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")});

    requireSuccess(service, QStringLiteral("git.fetch"), request);
    requireFailure(service, QStringLiteral("git.fastForward"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("revision"), QStringLiteral("origin/main")}},
        QStringLiteral("command_failed"));
    REQUIRE(git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == divergentHead);
    REQUIRE(readFile(QDir(fixture.root).filePath(QStringLiteral("local.txt"))) == QByteArray("local divergence\n"));

    requireFailure(service, QStringLiteral("git.fastForward"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("revision"), QStringLiteral("-b")}},
        QStringLiteral("invalid_revision"));
    requireFailure(service, QStringLiteral("git.checkout"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("revision"), QStringLiteral("HEAD\u0001")}},
        QStringLiteral("invalid_revision"));
    requireFailure(service, QStringLiteral("git.switchBranch"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("branch"), QStringLiteral("--orphan")}},
        QStringLiteral("invalid_revision"));
    REQUIRE(git(fixture.root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == divergentHead);
}

void gitRouteFallbackAndCredentialRedaction()
{
    std::vector<cj::repositories::ProcessCommand> commands;
    cj::repositories::RepositoryHooks hooks;
    hooks.processRunner = [&](const cj::repositories::ProcessCommand& command) {
        commands.push_back(command);
        if (commands.size() == 1) {
            return cj::repositories::ProcessResult{
                1,
                {},
                QStringLiteral("fatal: unable to access 'https://user:super-secret@example.invalid/repo.git'"),
                false,
                false,
            };
        }
        return cj::repositories::ProcessResult{0, {}, {}, false, false};
    };

    Fixture fixture;
    fixture.initialCommit();
    cj::repositories::RepositoryService service(hooks);
    const QJsonObject request{
        {QStringLiteral("profile"), profile(fixture.root)},
        {QStringLiteral("network"), QJsonObject{
            {QStringLiteral("mirrors"), QJsonObject{{QStringLiteral("git"), QStringLiteral("official")}}},
            {QStringLiteral("proxyAddress"), QStringLiteral("http://127.0.0.1:7890")},
        }},
    };
    requireFailure(service, QStringLiteral("git.fetch"), request, QStringLiteral("command_failed"));
    REQUIRE(commands.size() == 1);
    REQUIRE(commands.front().environment.value(QStringLiteral("HTTPS_PROXY")) == QStringLiteral("http://127.0.0.1:7890"));
    REQUIRE(commands.front().arguments.contains(QStringLiteral("fetch")));
    REQUIRE(!commands.front().arguments.join(QLatin1Char(' ')).contains(QStringLiteral("insteadOf")));

    commands.clear();
    hooks.processRunner = [&](const cj::repositories::ProcessCommand& command) {
        commands.push_back(command);
        return cj::repositories::ProcessResult{0, {}, {}, false, false};
    };
    cj::repositories::RepositoryService mirrorService(hooks);
    requireSuccess(mirrorService, QStringLiteral("git.fetch"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("network"), QJsonObject{
                         {QStringLiteral("mirrors"),
                          QJsonObject{{QStringLiteral("git"), QStringLiteral("https://mirror.example.invalid/git")}}},
                     }}});
    REQUIRE(commands.size() == 1);
    REQUIRE(commands.front().arguments.join(QLatin1Char(' ')).contains(
        QStringLiteral("url.https://mirror.example.invalid/git/https://github.com/.insteadOf=https://github.com/")));
    REQUIRE(commands.front().arguments.contains(QStringLiteral("credential.helper=")));
    REQUIRE(commands.front().arguments.contains(QStringLiteral("http.extraHeader=")));

    commands.clear();
    int attempts = 0;
    hooks.processRunner = [&](const cj::repositories::ProcessCommand& command) {
        commands.push_back(command);
        ++attempts;
        return attempts == 1
            ? cj::repositories::ProcessResult{1, {}, QStringLiteral("connection reset"), false, false}
            : cj::repositories::ProcessResult{0, {}, {}, false, false};
    };
    cj::repositories::RepositoryService fallbackService(hooks);
    requireSuccess(fallbackService, QStringLiteral("git.fetch"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)},
                    {QStringLiteral("network"), QJsonObject{
                         {QStringLiteral("mirrors"),
                          QJsonObject{{QStringLiteral("git"), QStringLiteral("auto")}}},
                     }}});
    REQUIRE(commands.size() == 2);
    REQUIRE(!commands.at(0).arguments.join(QLatin1Char(' ')).contains(QStringLiteral("insteadOf")));
    REQUIRE(commands.at(1).arguments.join(QLatin1Char(' ')).contains(QStringLiteral("gh-proxy.com")));

    const QString original = QStringLiteral("fatal: unable to access 'https://user:super-secret@example.invalid/repo.git?token=hidden'");
    hooks.processRunner = [&](const cj::repositories::ProcessCommand&) {
        return cj::repositories::ProcessResult{1, {}, original, false, false};
    };
    cj::repositories::RepositoryService failing(hooks);
    const QString message = requireFailure(failing, QStringLiteral("git.fetch"),
        QJsonObject{{QStringLiteral("profile"), profile(fixture.root)}}, QStringLiteral("command_failed"));
    REQUIRE(!message.contains(QStringLiteral("super-secret")));
    REQUIRE(!message.contains(QStringLiteral("hidden")));
}

QJsonObject findPlugin(const QJsonObject& response, const QString& name)
{
    for (const QJsonValue& value : response.value(QStringLiteral("plugins")).toArray()) {
        const QJsonObject plugin = value.toObject();
        if (plugin.value(QStringLiteral("name")).toString() == name) {
            return plugin;
        }
    }
    throw RequirementFailure(QStringLiteral("plugin not found: %1").arg(name).toStdString());
}

QString createPluginSeed(const QString& root, const QString& pluginName, QString* remoteOut)
{
    const QString seed = QDir(root).filePath(QStringLiteral("seed-") + pluginName);
    const QString remote = QDir(root).filePath(pluginName + QStringLiteral(".git"));
    const QString local = QDir(root).filePath(QStringLiteral("custom_nodes/") + pluginName);
    REQUIRE(QDir().mkpath(seed));
    git(seed, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")});
    configureRepository(seed);
    writeFile(QDir(seed).filePath(QStringLiteral(".gitattributes")),
              "* text=auto eol=lf\n");
    writeFile(QDir(seed).filePath(QStringLiteral("revision.txt")), "first\n");
    commitAll(seed, QStringLiteral("first"));
    git(seed, {QStringLiteral("tag"), QStringLiteral("v1.0.0")});
    git(root, {QStringLiteral("init"), QStringLiteral("--bare"), remote});
    git(root, {QStringLiteral("--git-dir"), remote, QStringLiteral("symbolic-ref"),
               QStringLiteral("HEAD"), QStringLiteral("refs/heads/main")});
    git(seed, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), remote});
    git(seed, {QStringLiteral("push"), QStringLiteral("--set-upstream"), QStringLiteral("origin"),
               QStringLiteral("main"), QStringLiteral("--tags")});
    git(root, {QStringLiteral("clone"), QStringLiteral("--branch"), QStringLiteral("main"),
               remote, local});
    configureRepository(local);
    if (remoteOut != nullptr) {
        *remoteOut = remote;
    }
    return seed;
}

void pluginMetadataCacheAndLifecycle()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("插件 根"));
    REQUIRE(QDir().mkpath(QDir(root).filePath(QStringLiteral("custom_nodes"))));
    QString remote;
    const QString seed = createPluginSeed(root, QStringLiteral("sample-plugin"), &remote);
    const QString local = QDir(root).filePath(QStringLiteral("custom_nodes/sample-plugin"));
    git(seed, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Fixture")});
    git(seed, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@example.invalid")});
    writeFile(QDir(seed).filePath(QStringLiteral("revision.txt")), "second\n");
    commitAll(seed, QStringLiteral("second"));
    git(seed, {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")});
    const QString second = git(seed, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});

    cj::repositories::RepositoryService service;
    const QJsonObject profileObject = profile(root);
    const QJsonObject request = requestFor(root);
    const QJsonObject listed = findPlugin(
        requireSuccess(service, QStringLiteral("plugins.list"), request), QStringLiteral("sample-plugin"));
    REQUIRE(listed.value(QStringLiteral("isGit")).toBool());
    REQUIRE(listed.value(QStringLiteral("enabled")).toBool());
    REQUIRE(listed.value(QStringLiteral("remote")).toString().contains(QStringLiteral(".git")));
    REQUIRE(!listed.value(QStringLiteral("updatedAt")).toString().isEmpty());

    const QJsonObject versions = requireSuccess(service, QStringLiteral("plugins.versions"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("sample-plugin")},
                    {QStringLiteral("fetch"), false}});
    bool foundTag = false;
    for (const QJsonValue& value : versions.value(QStringLiteral("references")).toArray()) {
        if (value.toObject().value(QStringLiteral("name")).toString() == QStringLiteral("v1.0.0")) {
            foundTag = true;
        }
    }
    REQUIRE(foundTag);

    requireSuccess(service, QStringLiteral("plugins.switch"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("sample-plugin")},
                    {QStringLiteral("revision"), QStringLiteral("v1.0.0")}});
    const QString first = git(seed, {QStringLiteral("rev-parse"), QStringLiteral("HEAD~1")});
    REQUIRE(git(local, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == first);

    requireSuccess(service, QStringLiteral("plugins.update"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("sample-plugin")}});
    REQUIRE(git(local, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == second);
    REQUIRE(readFile(QDir(local).filePath(QStringLiteral("revision.txt"))) == QByteArray("second\n"));

    writeFile(QDir(local).filePath(QStringLiteral("revision.txt")), "local edit\n");
    requireFailure(service, QStringLiteral("plugins.update"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("sample-plugin")}},
        QStringLiteral("dirty_worktree"));
    REQUIRE(git(local, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == second);
    REQUIRE(readFile(QDir(local).filePath(QStringLiteral("revision.txt"))) == QByteArray("local edit\n"));
    git(local, {QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("revision.txt")});

    writeFile(QDir(seed).filePath(QStringLiteral("revision.txt")), "third\n");
    commitAll(seed, QStringLiteral("third"));
    git(seed, {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")});
    const QString third = git(seed, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    const QJsonObject updatedAll =
        requireSuccess(service, QStringLiteral("plugins.updateAll"), request);
    REQUIRE(updatedAll.value(QStringLiteral("updated")).toInt() == 1);
    REQUIRE(git(local, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == third);

    requireSuccess(service, QStringLiteral("plugins.disable"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("sample-plugin")}});
    REQUIRE(QDir(root).exists(QStringLiteral("custom_nodes/sample-plugin.disabled")));
    const QJsonObject disabled = findPlugin(
        requireSuccess(service, QStringLiteral("plugins.list"), request),
        QStringLiteral("sample-plugin.disabled"));
    REQUIRE(!disabled.value(QStringLiteral("enabled")).toBool());
    requireSuccess(service, QStringLiteral("plugins.enable"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("sample-plugin.disabled")}});
    REQUIRE(QDir(root).exists(QStringLiteral("custom_nodes/sample-plugin")));

    const QString cacheDirectory = QDir(root).filePath(QStringLiteral("cache/plugins"));
    const QJsonObject currentList = requireSuccess(service, QStringLiteral("plugins.list"), request);
    requireSuccess(service, QStringLiteral("plugins.saveCache"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cacheDirectory},
                    {QStringLiteral("plugins"), currentList.value(QStringLiteral("plugins"))}});
    const QJsonObject loaded = requireSuccess(service, QStringLiteral("plugins.loadCache"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cacheDirectory}});
    REQUIRE(findPlugin(loaded, QStringLiteral("sample-plugin")).value(QStringLiteral("isGit")).toBool());

    const QString unavailableRoot = QDir(temporary.path()).filePath(QStringLiteral("不可用 环境"));
    const QJsonObject unavailableProfile = profile(unavailableRoot);
    requireSuccess(service, QStringLiteral("plugins.saveCache"),
        QJsonObject{{QStringLiteral("profile"), unavailableProfile},
                    {QStringLiteral("cacheDirectory"), cacheDirectory},
                    {QStringLiteral("plugins"), QJsonArray{QJsonObject{
                        {QStringLiteral("name"), QStringLiteral("CachedPlugin")},
                        {QStringLiteral("path"), QDir(unavailableRoot).filePath(QStringLiteral("custom_nodes/CachedPlugin"))},
                        {QStringLiteral("enabled"), true},
                        {QStringLiteral("isGit"), false},
                        {QStringLiteral("remote"), QString()},
                        {QStringLiteral("updatedAt"), QStringLiteral("—")},
                    }}}});
    const QJsonObject offline = requireSuccess(service, QStringLiteral("plugins.loadCache"),
        QJsonObject{{QStringLiteral("profile"), unavailableProfile},
                    {QStringLiteral("cacheDirectory"), cacheDirectory}});
    REQUIRE(findPlugin(offline, QStringLiteral("CachedPlugin")).value(QStringLiteral("enabled")).toBool());
    const QStringList cacheFiles = QDir(cacheDirectory).entryList(
        {QStringLiteral("*.json")}, QDir::Files);
    REQUIRE(!cacheFiles.isEmpty());
    writeFile(QDir(cacheDirectory).filePath(cacheFiles.first()), "broken json");
    const QJsonObject corrupt = requireSuccess(service, QStringLiteral("plugins.loadCache"),
        QJsonObject{{QStringLiteral("profile"), unavailableProfile},
                    {QStringLiteral("cacheDirectory"), cacheDirectory}});
    REQUIRE(corrupt.value(QStringLiteral("plugins")).toArray().isEmpty());

    REQUIRE(QDir().mkpath(QDir(root).filePath(QStringLiteral("custom_nodes/keep-plugin"))));
    requireSuccess(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("sample-plugin")}});
    REQUIRE(!QDir(root).exists(QStringLiteral("custom_nodes/sample-plugin")));
    REQUIRE(QDir(root).exists(QStringLiteral("custom_nodes/keep-plugin")));

    QString installedPath;
    const QJsonObject installed = requireSuccess(service, QStringLiteral("plugins.install"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("repository"), remote}});
    installedPath = installed.value(QStringLiteral("path")).toString();
    REQUIRE(QDir(installedPath).exists());
    REQUIRE(readFile(QDir(installedPath).filePath(QStringLiteral("revision.txt"))) == QByteArray("third\n"));
}

void pluginUninstallReparseAndPathBoundaries()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("插件 边界"));
    const QString custom = QDir(root).filePath(QStringLiteral("custom_nodes"));
    REQUIRE(QDir().mkpath(custom));
    const QString plugin = QDir(custom).filePath(QStringLiteral("linked-plugin"));
    const QString sibling = QDir(custom).filePath(QStringLiteral("keep-plugin"));
    const QString outside = QDir(temporary.path()).filePath(QStringLiteral("迁移 恢复内容"));
    const QString outsideFile = QDir(outside).filePath(QStringLiteral("recover.txt"));
    REQUIRE(QDir().mkpath(plugin));
    REQUIRE(QDir().mkpath(sibling));
    REQUIRE(QDir().mkpath(outside));
    writeFile(QDir(plugin).filePath(QStringLiteral("plugin.txt")), "plugin data\n");
    writeFile(outsideFile, "migration recovery\n");
    createJunction(QDir(plugin).filePath(QStringLiteral("linked-outside")), outside);
    const QString badLink = QDir(custom).filePath(QStringLiteral("bad-link"));
    createJunction(badLink, outside);

    cj::repositories::RepositoryService service;
    const QJsonObject request = requestFor(root);
    requireFailure(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profile(root)},
                    {QStringLiteral("plugin"), QStringLiteral("bad-link")}},
        QStringLiteral("reparse_point"));
    requireFailure(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profile(root)},
                    {QStringLiteral("plugin"), QStringLiteral("../outside")}},
        QStringLiteral("invalid_arguments"));
    REQUIRE(readFile(outsideFile) == QByteArray("migration recovery\n"));

    requireSuccess(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profile(root)},
                    {QStringLiteral("plugin"), QStringLiteral("linked-plugin")}});
    REQUIRE(!QDir(plugin).exists());
    REQUIRE(QDir(sibling).exists());
    REQUIRE(readFile(outsideFile) == QByteArray("migration recovery\n"));
}

void pluginRequiredAndUpdates()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("必需 插件"));
    REQUIRE(QDir().mkpath(QDir(root).filePath(QStringLiteral("custom_nodes"))));
    QString requiredRemote;
    const QString requiredSeed =
        createPluginSeed(root, QStringLiteral("ComfyUI-ChuangJie"), &requiredRemote);
    // createPluginSeed already created a local clone; remove it so ensure installs fresh.
    QDir(QDir(root).filePath(QStringLiteral("custom_nodes/ComfyUI-ChuangJie"))).removeRecursively();

    cj::repositories::RepositoryService service;
    const QJsonObject profileObject = profile(root);
    const QJsonObject request = requestFor(root);
    requireSuccess(service, QStringLiteral("plugins.ensureRequired"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("repository"), requiredRemote}});
    const QString active = QDir(root).filePath(QStringLiteral("custom_nodes/ComfyUI-ChuangJie"));
    REQUIRE(readFile(QDir(active).filePath(QStringLiteral("revision.txt"))) == QByteArray("first\n"));

    writeFile(QDir(requiredSeed).filePath(QStringLiteral("revision.txt")), "latest\n");
    commitAll(requiredSeed, QStringLiteral("latest"));
    git(requiredSeed, {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")});
    const QString disabled = active + QStringLiteral(".disabled");
    REQUIRE(QDir().rename(active, disabled));
    requireFailure(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("ComfyUI-ChuangJie.disabled")}},
        QStringLiteral("required_plugin"));
    requireFailure(service, QStringLiteral("plugins.disable"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("ComfyUI-ChuangJie.disabled")}},
        QStringLiteral("required_plugin"));
    REQUIRE(QDir(disabled).exists());
    requireSuccess(service, QStringLiteral("plugins.ensureRequired"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("repository"), requiredRemote}});
    REQUIRE(QDir(active).exists());
    REQUIRE(!QDir(disabled).exists());
    REQUIRE(readFile(QDir(active).filePath(QStringLiteral("revision.txt"))) == QByteArray("latest\n"));
    requireFailure(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("ComfyUI-ChuangJie")}},
        QStringLiteral("required_plugin"));
    requireFailure(service, QStringLiteral("plugins.disable"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("ComfyUI-ChuangJie")}},
        QStringLiteral("required_plugin"));

    QString thirdRemote;
    const QString thirdSeed =
        createPluginSeed(root, QStringLiteral("third-party-plugin"), &thirdRemote);
    writeFile(QDir(thirdSeed).filePath(QStringLiteral("revision.txt")), "updated\n");
    commitAll(thirdSeed, QStringLiteral("update"));
    git(thirdSeed, {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")});
    const QJsonObject candidates =
        requireSuccess(service, QStringLiteral("plugins.checkUpdates"), request);
    const QJsonArray candidateArray = candidates.value(QStringLiteral("candidates")).toArray();
    REQUIRE(candidateArray.size() == 1);
    REQUIRE(candidateArray.first().toObject().value(QStringLiteral("name")).toString()
            == QStringLiteral("third-party-plugin"));
    const QJsonObject applied =
        requireSuccess(service, QStringLiteral("plugins.applyUpdates"),
            QJsonObject{{QStringLiteral("profile"), profileObject},
                        {QStringLiteral("updates"), candidateArray}});
    REQUIRE(applied.value(QStringLiteral("updated")).toInt() == 1);
    const QString thirdLocal = QDir(root).filePath(QStringLiteral("custom_nodes/third-party-plugin"));
    REQUIRE(readFile(QDir(thirdLocal).filePath(QStringLiteral("revision.txt"))) == QByteArray("updated\n"));

    git(thirdLocal, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("origin"),
                     QDir(root).filePath(QStringLiteral("offline.git"))});
    const QJsonObject offline =
        requireSuccess(service, QStringLiteral("plugins.checkUpdates"), request);
    REQUIRE(offline.value(QStringLiteral("candidates")).toArray().isEmpty());
    REQUIRE(readFile(QDir(thirdLocal).filePath(QStringLiteral("revision.txt"))) == QByteArray("updated\n"));
}

void pluginRequiredStateAndUninstallSafety()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("必需状态 插件"));
    REQUIRE(QDir().mkpath(QDir(root).filePath(QStringLiteral("custom_nodes"))));
    QString requiredRemote;
    createPluginSeed(root, QStringLiteral("ComfyUI-ChuangJie"), &requiredRemote);
    const QString active = QDir(root).filePath(QStringLiteral("custom_nodes/ComfyUI-ChuangJie"));
    const QString disabled = active + QStringLiteral(".disabled");
    REQUIRE(QDir().rename(active, disabled));

    const QJsonObject profileObject = profile(root);
    const QJsonObject requiredRequest{
        {QStringLiteral("profile"), profileObject},
        {QStringLiteral("repository"), requiredRemote},
    };
    cj::repositories::RepositoryService service;
    git(disabled, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("origin"),
                   QDir(root).filePath(QStringLiteral("different-plugin.git"))});
    requireFailure(service, QStringLiteral("plugins.ensureRequired"), requiredRequest,
        QStringLiteral("repository_mismatch"));
    REQUIRE(QDir(disabled).exists());
    REQUIRE(!QDir(active).exists());

    git(disabled, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("origin"),
                   requiredRemote});
    bool cancelDuringUpdate = false;
    cj::repositories::RepositoryHooks hooks;
    hooks.log = [&](const QString& message) {
        if (message.contains(QStringLiteral("检查创界插件最新版"))) {
            cancelDuringUpdate = true;
        }
    };
    hooks.isCancelled = [&]() { return cancelDuringUpdate; };
    cj::repositories::RepositoryService cancelling(hooks);
    requireFailure(cancelling, QStringLiteral("plugins.ensureRequired"), requiredRequest,
        QStringLiteral("cancelled"));
    REQUIRE(QDir(disabled).exists());
    REQUIRE(!QDir(active).exists());

    QString dirtyRemote;
    const QString dirtySeed = createPluginSeed(root, QStringLiteral("dirty-plugin"), &dirtyRemote);
    Q_UNUSED(dirtySeed)
    const QString dirty = QDir(root).filePath(QStringLiteral("custom_nodes/dirty-plugin"));
    writeFile(QDir(dirty).filePath(QStringLiteral("revision.txt")), "local changes\n");
    requireFailure(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("plugin"), QStringLiteral("dirty-plugin")}},
        QStringLiteral("dirty_worktree"));
    REQUIRE(readFile(QDir(dirty).filePath(QStringLiteral("revision.txt")))
            == QByteArray("local changes\n"));

    const QString linkedRoot = QDir(temporary.path()).filePath(QStringLiteral("链接 根"));
    const QString outsideBase = QDir(temporary.path()).filePath(QStringLiteral("外部插件目录"));
    const QString outsidePlugin = QDir(outsideBase).filePath(QStringLiteral("foreign-plugin"));
    REQUIRE(QDir().mkpath(linkedRoot));
    REQUIRE(QDir().mkpath(outsidePlugin));
    const QString outsideFile = QDir(outsidePlugin).filePath(QStringLiteral("keep.txt"));
    writeFile(outsideFile, "outside fixture\n");
    const QString linkedBase = QDir(linkedRoot).filePath(QStringLiteral("custom_nodes"));
    createJunction(linkedBase, outsideBase);
    requireFailure(service, QStringLiteral("plugins.uninstall"),
        QJsonObject{{QStringLiteral("profile"), profile(linkedRoot)},
                    {QStringLiteral("plugin"), QStringLiteral("foreign-plugin")}},
        QStringLiteral("reparse_point"));
    REQUIRE(readFile(outsideFile) == QByteArray("outside fixture\n"));
    QDir().rmdir(linkedBase);
}

void pluginCloneFailureCleanupAndTargetPreservation()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("克隆 插件"));
    const QString custom = QDir(root).filePath(QStringLiteral("custom_nodes"));
    REQUIRE(QDir().mkpath(custom));

    cj::repositories::RepositoryHooks hooks;
    int calls = 0;
    hooks.processRunner = [&](const cj::repositories::ProcessCommand& command) {
        ++calls;
        const QString stage = command.arguments.last();
        REQUIRE(QDir().mkpath(stage));
        writeFile(QDir(stage).filePath(QStringLiteral("partial.txt")), "partial\n");
        return cj::repositories::ProcessResult{
            1, {}, QStringLiteral("fatal: Connection reset by peer"), false, false};
    };
    cj::repositories::RepositoryService failing(hooks);
    requireFailure(failing, QStringLiteral("plugins.install"),
        QJsonObject{{QStringLiteral("profile"), profile(root)},
                    {QStringLiteral("repository"),
                     QStringLiteral("https://github.com/example/failing-plugin.git")}},
        QStringLiteral("command_failed"));
    REQUIRE(calls == 1);
    const QStringList remaining = QDir(custom).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    REQUIRE(remaining.isEmpty());

    const QString existing = QDir(custom).filePath(QStringLiteral("existing-plugin"));
    REQUIRE(QDir().mkpath(existing));
    writeFile(QDir(existing).filePath(QStringLiteral("user.txt")), "keep\n");
    int normalCalls = 0;
    cj::repositories::RepositoryHooks countHooks;
    countHooks.processRunner = [&](const cj::repositories::ProcessCommand&) {
        ++normalCalls;
        return cj::repositories::ProcessResult{0, {}, {}, false, false};
    };
    cj::repositories::RepositoryService counted(countHooks);
    requireFailure(counted, QStringLiteral("plugins.install"),
        QJsonObject{{QStringLiteral("profile"), profile(root)},
                    {QStringLiteral("repository"),
                     QStringLiteral("https://github.com/example/existing-plugin.git")}},
        QStringLiteral("already_exists"));
    REQUIRE(normalCalls == 0);
    REQUIRE(readFile(QDir(existing).filePath(QStringLiteral("user.txt"))) == QByteArray("keep\n"));
}

QJsonObject profileWithId(const QString& repositoryPath, const QString& id)
{
    QJsonObject value = profile(repositoryPath);
    value.insert(QStringLiteral("id"), id);
    return value;
}

void kernelCatalogCacheAndReleaseFeed()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("内核 版本"));
    const QString checkout = QDir(root).filePath(QStringLiteral("comfyui"));
    REQUIRE(QDir().mkpath(root));
    git(root, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main"), checkout});
    configureRepository(checkout);
    git(checkout, {QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
                   QStringLiteral("installed version")});
    git(checkout, {QStringLiteral("tag"), QStringLiteral("v0.49.0")});
    git(checkout, {QStringLiteral("branch"), QStringLiteral("v0.49.1")});
    git(checkout, {QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
                   QStringLiteral("patch one")});
    git(checkout, {QStringLiteral("tag"), QStringLiteral("v0.49.1")});
    git(checkout, {QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
                   QStringLiteral("patch\ttwo")});
    git(checkout, {QStringLiteral("tag"), QStringLiteral("-a"), QStringLiteral("v0.49.2"),
                   QStringLiteral("-m"), QStringLiteral("release notes")});
    const QString annotatedCommit = git(checkout, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(checkout, {QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
                   QStringLiteral("patch three")});
    git(checkout, {QStringLiteral("tag"), QStringLiteral("v0.49.3")});
    git(checkout, {QStringLiteral("tag"), QStringLiteral("v0.50.0-rc1")});
    git(checkout, {QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
                   QStringLiteral("next release")});
    git(checkout, {QStringLiteral("tag"), QStringLiteral("v0.50.0")});
    git(checkout, {QStringLiteral("checkout"), QStringLiteral("--detach"),
                   QStringLiteral("refs/tags/v0.49.0")});

    const QString cache = QDir(root).filePath(QStringLiteral("cache/kernel"));
    cj::repositories::RepositoryService service;
    const QJsonObject profileObject = profileWithId(checkout, QStringLiteral("stable-tags"));
    const QJsonObject refreshed = requireSuccess(service, QStringLiteral("kernel.refreshCheckout"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache}});
    const QJsonArray references = refreshed.value(QStringLiteral("references")).toArray();
    const QStringList expected{
        QStringLiteral("v0.50.0"), QStringLiteral("v0.49.3"), QStringLiteral("v0.49.2"),
        QStringLiteral("v0.49.1"), QStringLiteral("v0.49.0"),
    };
    REQUIRE(references.size() == expected.size());
    for (qsizetype index = 0; index < expected.size(); ++index) {
        REQUIRE(references.at(index).toObject().value(QStringLiteral("name")).toString()
                == expected.at(index));
    }
    REQUIRE(references.last().toObject().value(QStringLiteral("isCurrent")).toBool());
    const QJsonObject annotated = references.at(2).toObject();
    REQUIRE(annotated.value(QStringLiteral("commitHash")).toString() == annotatedCommit);
    REQUIRE(annotated.value(QStringLiteral("subject")).toString() == QStringLiteral("patch\ttwo"));

    const QJsonObject cached = requireSuccess(service, QStringLiteral("kernel.loadCached"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache}});
    REQUIRE(cached.value(QStringLiteral("references")).toArray().size() == expected.size());
    for (const QJsonValue& value : cached.value(QStringLiteral("references")).toArray()) {
        REQUIRE(!value.toObject().value(QStringLiteral("name")).toString().contains(
            QStringLiteral("rc")));
    }

    const QString badRemote = QDir(root).filePath(QStringLiteral("not-a-remote"));
    REQUIRE(QDir().mkpath(badRemote));
    git(checkout, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), badRemote});
    requireFailure(service, QStringLiteral("kernel.refresh"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache}},
        QStringLiteral("command_failed"));
    const QJsonObject afterFailure = requireSuccess(service, QStringLiteral("kernel.loadCached"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache}});
    REQUIRE(afterFailure.value(QStringLiteral("references")).toArray().size() == expected.size());

    QHash<QString, QString> dates;
    dates.insert(QStringLiteral("v0.48.2"), QStringLiteral("2026-12-11T05:24:53Z"));
    cj::repositories::detail::applyReleaseFeed(
        QByteArrayLiteral(
            "<feed xmlns=\"http://www.w3.org/2005/Atom\">"
            "<entry><title>v0.50.0</title><updated>2026-12-15T02:51:13Z</updated></entry>"
            "<entry><title>v0.50.1-rc1</title><updated>2026-12-17T03:00:00Z</updated></entry>"
            "</feed>"),
        &dates);
    REQUIRE(dates.value(QStringLiteral("v0.50.0")).startsWith(QStringLiteral("2026-12-15T02:51:13")));
    REQUIRE(!dates.contains(QStringLiteral("v0.50.1-rc1")));
    REQUIRE(dates.value(QStringLiteral("v0.48.2")).startsWith(QStringLiteral("2026-12-11T05:24:53")));
}

void kernelSwitchPreservesLocalChanges()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("内核 切换"));
    REQUIRE(QDir().mkpath(root));
    git(root, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")});
    configureRepository(root);
    writeFile(QDir(root).filePath(QStringLiteral("requirements.txt")), "# target\n");
    writeFile(QDir(root).filePath(QStringLiteral("local.cfg")), "base\n");
    writeFile(QDir(root).filePath(QStringLiteral("local-unstaged.cfg")), "base\n");
    commitAll(root, QStringLiteral("target version"));
    const QString target = git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(root, {QStringLiteral("tag"), QStringLiteral("v1.0.0"), target});
    writeFile(QDir(root).filePath(QStringLiteral("requirements.txt")), "# current\n");
    commitAll(root, QStringLiteral("current version"));
    const QString initial = git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    writeFile(QDir(root).filePath(QStringLiteral("local.cfg")), "user staged edit\n");
    git(root, {QStringLiteral("add"), QStringLiteral("local.cfg")});
    writeFile(QDir(root).filePath(QStringLiteral("local-unstaged.cfg")), "user unstaged edit\n");
    REQUIRE(QDir().mkpath(QDir(root).filePath(QStringLiteral("custom_nodes"))));
    writeFile(QDir(root).filePath(QStringLiteral("custom_nodes/user-node.py")), "USER DATA - preserve\n");

    const QString cache = QDir(root).filePath(QStringLiteral("cache"));
    const QJsonObject profileObject = profileWithId(root, QStringLiteral("switch-profile"));
    cj::repositories::RepositoryHooks hooks;
    hooks.inspectDependencies = [](const QString&, const QString&) {
        return QStringList{};
    };
    cj::repositories::RepositoryService service(hooks);
    requireSuccess(service, QStringLiteral("kernel.refreshCheckout"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache}});
    requireFailure(service, QStringLiteral("kernel.switch"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache},
                    {QStringLiteral("revision"), QStringLiteral("v1.0.0")},
                    {QStringLiteral("commitHash"), QString(40, QLatin1Char('0'))}},
        QStringLiteral("tag_mismatch"));
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == initial);

    requireSuccess(service, QStringLiteral("kernel.switch"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache},
                    {QStringLiteral("revision"), QStringLiteral("v1.0.0")}});
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == target);
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("local.cfg"))) == QByteArray("user staged edit\n"));
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("local-unstaged.cfg")))
            == QByteArray("user unstaged edit\n"));
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("custom_nodes/user-node.py")))
            == QByteArray("USER DATA - preserve\n"));
    REQUIRE(!gitSucceeds(root, {QStringLiteral("diff"), QStringLiteral("--cached"),
                               QStringLiteral("--quiet"), QStringLiteral("--"),
                               QStringLiteral("local.cfg")}));
    REQUIRE(!gitSucceeds(root, {QStringLiteral("diff"), QStringLiteral("--quiet"),
                               QStringLiteral("--"), QStringLiteral("local-unstaged.cfg")}));
    REQUIRE(git(root, {QStringLiteral("stash"), QStringLiteral("list")})
                .contains(QStringLiteral("ChuangJie kernel before kernel switch")));
    const QStringList worktrees = git(root, {QStringLiteral("worktree"), QStringLiteral("list"),
                                             QStringLiteral("--porcelain")})
                                      .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    REQUIRE(std::count_if(worktrees.cbegin(), worktrees.cend(), [](const QString& line) {
                return line.startsWith(QStringLiteral("worktree "));
            }) == 1);
}

void kernelDependencyRollbackAndConflict()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("内核 回滚"));
    REQUIRE(QDir().mkpath(root));
    git(root, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("original")});
    configureRepository(root);
    writeFile(QDir(root).filePath(QStringLiteral("requirements.txt")),
              "chuangjie-kernel-missing-fixture==999999\n");
    writeFile(QDir(root).filePath(QStringLiteral("local.cfg")), "base\n");
    commitAll(root, QStringLiteral("target version"));
    const QString target = git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(root, {QStringLiteral("tag"), QStringLiteral("v1.0.0"), target});
    writeFile(QDir(root).filePath(QStringLiteral("requirements.txt")), "# current\n");
    commitAll(root, QStringLiteral("current version"));
    const QString initial = git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    writeFile(QDir(root).filePath(QStringLiteral("local.cfg")), "user local edit\n");
    REQUIRE(QDir().mkpath(QDir(root).filePath(QStringLiteral("custom_nodes"))));
    writeFile(QDir(root).filePath(QStringLiteral("custom_nodes/user-node.py")), "USER DATA\n");

    const QString cache = QDir(root).filePath(QStringLiteral("cache"));
    const QJsonObject profileObject = profileWithId(root, QStringLiteral("rollback-profile"));
    cj::repositories::RepositoryHooks hooks;
    hooks.inspectDependencies = [](const QString&, const QString&) {
        return QStringList{QStringLiteral("chuangjie-kernel-missing-fixture==999999")};
    };
    hooks.installDependencies = [](const QStringList&) {
        throw std::runtime_error("simulated dependency failure");
    };
    cj::repositories::RepositoryService service(hooks);
    requireSuccess(service, QStringLiteral("kernel.refreshCheckout"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache}});
    requireFailure(service, QStringLiteral("kernel.switch"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("cacheDirectory"), cache},
                    {QStringLiteral("revision"), QStringLiteral("v1.0.0")}},
        QStringLiteral("dependency_install_failed"));
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == initial);
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"),
                       QStringLiteral("HEAD")}) == QStringLiteral("original"));
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("local.cfg"))) == QByteArray("user local edit\n"));
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("custom_nodes/user-node.py")))
            == QByteArray("USER DATA\n"));
    REQUIRE(git(root, {QStringLiteral("stash"), QStringLiteral("list")})
                .split(QLatin1Char('\n'), Qt::SkipEmptyParts)
                .size() >= 2);
    const QStringList worktrees = git(root, {QStringLiteral("worktree"), QStringLiteral("list"),
                                             QStringLiteral("--porcelain")})
                                      .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    REQUIRE(std::count_if(worktrees.cbegin(), worktrees.cend(), [](const QString& line) {
                return line.startsWith(QStringLiteral("worktree "));
            }) == 1);

    QTemporaryDir conflictTemp;
    REQUIRE(conflictTemp.isValid());
    const QString conflictRoot = QDir(conflictTemp.path()).filePath(QStringLiteral("内核 冲突"));
    REQUIRE(QDir().mkpath(conflictRoot));
    git(conflictRoot, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")});
    configureRepository(conflictRoot);
    writeFile(QDir(conflictRoot).filePath(QStringLiteral("local.cfg")), "target line\n");
    commitAll(conflictRoot, QStringLiteral("target version"));
    const QString conflictTarget =
        git(conflictRoot, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(conflictRoot, {QStringLiteral("tag"), QStringLiteral("v1.0.0"), conflictTarget});
    writeFile(QDir(conflictRoot).filePath(QStringLiteral("local.cfg")), "current line\n");
    commitAll(conflictRoot, QStringLiteral("current version"));
    const QString conflictInitial =
        git(conflictRoot, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    writeFile(QDir(conflictRoot).filePath(QStringLiteral("local.cfg")), "user local edit\n");
    const QString conflictCache = QDir(conflictRoot).filePath(QStringLiteral("cache"));
    const QJsonObject conflictProfile =
        profileWithId(conflictRoot, QStringLiteral("conflict-profile"));
    cj::repositories::RepositoryHooks conflictHooks;
    conflictHooks.inspectDependencies = [](const QString&, const QString&) {
        return QStringList{};
    };
    cj::repositories::RepositoryService conflictService(conflictHooks);
    requireSuccess(conflictService, QStringLiteral("kernel.refreshCheckout"),
        QJsonObject{{QStringLiteral("profile"), conflictProfile},
                    {QStringLiteral("cacheDirectory"), conflictCache}});
    requireFailure(conflictService, QStringLiteral("kernel.switch"),
        QJsonObject{{QStringLiteral("profile"), conflictProfile},
                    {QStringLiteral("cacheDirectory"), conflictCache},
                    {QStringLiteral("revision"), QStringLiteral("v1.0.0")}},
        QStringLiteral("stash_conflict"));
    REQUIRE(git(conflictRoot, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == conflictInitial);
    REQUIRE(readFile(QDir(conflictRoot).filePath(QStringLiteral("local.cfg")))
            == QByteArray("user local edit\n"));
    const QString status = git(conflictRoot, {QStringLiteral("status"), QStringLiteral("--porcelain")});
    REQUIRE(status.contains(QStringLiteral("local.cfg")));
    REQUIRE(!status.contains(QStringLiteral("UU")));
    const QStringList conflictWorktrees =
        git(conflictRoot, {QStringLiteral("worktree"), QStringLiteral("list"),
                           QStringLiteral("--porcelain")})
            .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    REQUIRE(std::count_if(conflictWorktrees.cbegin(), conflictWorktrees.cend(),
                [](const QString& line) { return line.startsWith(QStringLiteral("worktree ")); })
        == 1);
}

void kernelInstallFirst()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("内核 安装"));
    const QString seed = QDir(root).filePath(QStringLiteral("seed"));
    const QString remote = QDir(root).filePath(QStringLiteral("comfy.git"));
    const QString target = QDir(root).filePath(QStringLiteral("installed"));
    REQUIRE(QDir().mkpath(seed));
    git(seed, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")});
    configureRepository(seed);
    writeFile(QDir(seed).filePath(QStringLiteral(".gitattributes")),
              "* text=auto eol=lf\n");
    writeFile(QDir(seed).filePath(QStringLiteral("README.md")), "kernel\n");
    commitAll(seed, QStringLiteral("initial"));
    git(root, {QStringLiteral("init"), QStringLiteral("--bare"), remote});
    git(root, {QStringLiteral("--git-dir"), remote, QStringLiteral("symbolic-ref"),
               QStringLiteral("HEAD"), QStringLiteral("refs/heads/main")});
    git(seed, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), remote});
    git(seed, {QStringLiteral("push"), QStringLiteral("--set-upstream"), QStringLiteral("origin"),
               QStringLiteral("main")});

    cj::repositories::RepositoryService service;
    const QJsonObject profileObject = profileWithId(target, QStringLiteral("install-profile"));
    const QJsonObject installed = requireSuccess(service, QStringLiteral("kernel.installFirst"),
        QJsonObject{{QStringLiteral("profile"), profileObject},
                    {QStringLiteral("repository"), remote}});
    REQUIRE(installed.value(QStringLiteral("path")).toString() == target);
    REQUIRE(readFile(QDir(target).filePath(QStringLiteral("README.md"))) == QByteArray("kernel\n"));
    REQUIRE(git(target, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"),
                         QStringLiteral("HEAD")}) == QStringLiteral("main"));
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const QList<QPair<QString, std::function<void()>>> cases{
        {QStringLiteral("validateRepository"), validateRepository},
        {QStringLiteral("statusHistoryBranchesAndReferences"), statusHistoryBranchesAndReferences},
        {QStringLiteral("dirtyProtectionAndSwitch"), dirtyProtectionAndSwitch},
        {QStringLiteral("fastForwardDivergenceAndOptionInjection"), fastForwardDivergenceAndOptionInjection},
        {QStringLiteral("gitRouteFallbackAndCredentialRedaction"), gitRouteFallbackAndCredentialRedaction},
        {QStringLiteral("pluginMetadataCacheAndLifecycle"), pluginMetadataCacheAndLifecycle},
        {QStringLiteral("pluginUninstallReparseAndPathBoundaries"), pluginUninstallReparseAndPathBoundaries},
        {QStringLiteral("pluginRequiredAndUpdates"), pluginRequiredAndUpdates},
        {QStringLiteral("pluginRequiredStateAndUninstallSafety"), pluginRequiredStateAndUninstallSafety},
        {QStringLiteral("pluginCloneFailureCleanupAndTargetPreservation"),
         pluginCloneFailureCleanupAndTargetPreservation},
        {QStringLiteral("kernelCatalogCacheAndReleaseFeed"), kernelCatalogCacheAndReleaseFeed},
        {QStringLiteral("kernelSwitchPreservesLocalChanges"), kernelSwitchPreservesLocalChanges},
        {QStringLiteral("kernelDependencyRollbackAndConflict"), kernelDependencyRollbackAndConflict},
        {QStringLiteral("kernelInstallFirst"), kernelInstallFirst},
    };
    int failures = 0;
    for (const auto& [name, callback] : cases) {
        try {
            callback();
            std::cout << "PASS " << name.toStdString() << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name.toStdString() << ": " << error.what() << '\n';
        }
    }
    return failures == 0 ? 0 : 1;
}
