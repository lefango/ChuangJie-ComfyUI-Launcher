#include "cj/core/repositories_composition.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <stdexcept>

namespace {

struct RequirementFailure final : public std::runtime_error {
    using std::runtime_error::runtime_error;
};

void require(bool condition, const char* expression, int line)
{
    if (!condition) {
        throw RequirementFailure(
            QStringLiteral("line %1: %2").arg(line).arg(QLatin1String(expression))
                .toStdString());
    }
}

#define REQUIRE(expression) require(static_cast<bool>(expression), #expression, __LINE__)

QString git(const QString& directory, const QStringList& arguments)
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
        throw RequirementFailure(
            QStringLiteral("git did not complete: %1").arg(arguments.join(QLatin1Char(' ')))
                .toStdString());
    }
    const QString standardOutput = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    const QString standardError = QString::fromUtf8(process.readAllStandardError()).trimmed();
    if (process.exitCode() != 0) {
        throw RequirementFailure(
            QStringLiteral("git %1 failed: %2\n%3")
                .arg(arguments.join(QLatin1Char(' ')), standardError, standardOutput)
                .toStdString());
    }
    return standardOutput;
}

void configureRepository(const QString& directory)
{
    git(directory, {QStringLiteral("config"), QStringLiteral("user.name"),
                    QStringLiteral("Fixture")});
    git(directory, {QStringLiteral("config"), QStringLiteral("user.email"),
                    QStringLiteral("test@example.invalid")});
    git(directory, {QStringLiteral("config"), QStringLiteral("core.autocrlf"),
                    QStringLiteral("false")});
}

void writeFile(const QString& path, const QByteArray& content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || file.write(content) != content.size()) {
        throw RequirementFailure(
            QStringLiteral("unable to write fixture: %1").arg(path).toStdString());
    }
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        throw RequirementFailure(
            QStringLiteral("unable to read fixture: %1").arg(path).toStdString());
    }
    return file.readAll();
}

void commitAll(const QString& directory, const QString& message)
{
    git(directory, {QStringLiteral("add"), QStringLiteral("--all")});
    git(directory, {QStringLiteral("commit"), QStringLiteral("-m"), message});
}

QJsonObject profile(const QString& comfyPath)
{
    return QJsonObject{
        {QStringLiteral("id"), QStringLiteral("composition-profile")},
        {QStringLiteral("comfyPath"), QDir::cleanPath(comfyPath)},
        {QStringLiteral("pythonPath"), QStringLiteral("C:/fixture/python.exe")},
        {QStringLiteral("gitPath"), QStringLiteral("git")},
    };
}

QJsonObject requireFailure(cj::repositories::CompositionService& service,
    const QString& operation, const QJsonObject& request, const QString& expectedCode)
{
    const QJsonObject response = service.invoke(operation, request);
    if (response.value(QStringLiteral("ok")).toBool()) {
        throw RequirementFailure(QStringLiteral("expected failure: %1").arg(operation).toStdString());
    }
    const QString code = response.value(QStringLiteral("code")).toString();
    if (code != expectedCode) {
        throw RequirementFailure(
            QStringLiteral("%1 returned %2, expected %3")
                .arg(operation, code, expectedCode)
                .toStdString());
    }
    return response;
}

void kernelSwitchUsesAuditAndFailsClosed()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("组合 内核"));
    REQUIRE(QDir().mkpath(root));
    git(root, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("original")});
    configureRepository(root);
    writeFile(QDir(root).filePath(QStringLiteral(".gitattributes")),
        "* text=auto eol=lf\n");
    writeFile(QDir(root).filePath(QStringLiteral("requirements.txt")),
        "composition-missing-fixture==999999\n");
    writeFile(QDir(root).filePath(QStringLiteral("local.cfg")), "base\n");
    commitAll(root, QStringLiteral("target version"));
    const QString target = git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(root, {QStringLiteral("tag"), QStringLiteral("v1.0.0"), target});
    writeFile(QDir(root).filePath(QStringLiteral("requirements.txt")),
        "# current\n");
    commitAll(root, QStringLiteral("current version"));
    const QString initial = git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    writeFile(QDir(root).filePath(QStringLiteral("local.cfg")), "user edit\n");
    REQUIRE(QDir().mkpath(QDir(root).filePath(QStringLiteral("custom_nodes"))));
    writeFile(QDir(root).filePath(QStringLiteral("custom_nodes/user.py")),
        "preserve\n");

    int auditCalls = 0;
    QJsonObject lastAudit;
    QStringList missing;
    cj::repositories::CompositionOptions options;
    options.packageDefaults = QJsonObject{{QStringLiteral("timeoutMs"), 4321}};
    options.packageInvoker = [&](const QString& operation, const QJsonObject& request) {
        REQUIRE(operation == QStringLiteral("packages.dependencies.audit"));
        ++auditCalls;
        lastAudit = request;
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("missing"), QJsonArray::fromStringList(missing)},
        };
    };
    cj::repositories::CompositionService service(options);
    const QString cache = QDir(root).filePath(QStringLiteral("cache"));
    const QJsonObject switchRequest{
        {QStringLiteral("profile"), profile(root)},
        {QStringLiteral("cacheDirectory"), cache},
        {QStringLiteral("revision"), QStringLiteral("v1.0.0")},
        {QStringLiteral("network"), QJsonObject{{QStringLiteral("proxy"), QStringLiteral("fixture")}}},
    };
    REQUIRE(service.invoke(QStringLiteral("kernel.refreshCheckout"), switchRequest)
                .value(QStringLiteral("ok"))
                .toBool());

    missing = {QStringLiteral("composition-missing-fixture==999999")};
    requireFailure(service, QStringLiteral("kernel.switch"), switchRequest,
        QStringLiteral("dependency_install_unavailable"));
    REQUIRE(auditCalls == 1);
    REQUIRE(lastAudit.value(QStringLiteral("pythonPath")).toString()
            == QStringLiteral("C:/fixture/python.exe"));
    REQUIRE(lastAudit.value(QStringLiteral("comfyPath")).toString() == QDir::cleanPath(root));
    REQUIRE(lastAudit.value(QStringLiteral("timeoutMs")).toInt() == 4321);
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == initial);
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("local.cfg")))
            == QByteArray("user edit\n"));

    missing.clear();
    const QJsonObject switched = service.invoke(QStringLiteral("kernel.switch"), switchRequest);
    REQUIRE(switched.value(QStringLiteral("ok")).toBool(true));
    REQUIRE(auditCalls == 2);
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == target);
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("local.cfg")))
            == QByteArray("user edit\n"));
    REQUIRE(readFile(QDir(root).filePath(QStringLiteral("custom_nodes/user.py")))
            == QByteArray("preserve\n"));
}

void explicitPackageEntryPointsDelegate()
{
    QJsonObject lastRequest;
    QStringList operations;
    cj::repositories::CompositionOptions options;
    options.packageDefaults =
        QJsonObject{{QStringLiteral("network"), QJsonObject{{QStringLiteral("proxy"),
                                                        QStringLiteral("fixture")}}}};
    options.packageInvoker = [&](const QString& operation, const QJsonObject& request) {
        operations.append(operation);
        lastRequest = request;
        return QJsonObject{{QStringLiteral("ok"), true}};
    };
    cj::repositories::CompositionService service(options);

    REQUIRE(service.auditDependencies(QStringLiteral("C:/fixture/python.exe"),
                QStringLiteral("C:/fixture/ComfyUI"),
                QJsonObject{{QStringLiteral("timeoutMs"), 777}})
                .value(QStringLiteral("ok"))
                .toBool());
    REQUIRE(operations.last() == QStringLiteral("packages.dependencies.audit"));
    REQUIRE(lastRequest.value(QStringLiteral("timeoutMs")).toInt() == 777);
    REQUIRE(lastRequest.value(QStringLiteral("network")).toObject()
                .value(QStringLiteral("proxy"))
                .toString()
            == QStringLiteral("fixture"));

    REQUIRE(service.installRequirements(QStringLiteral("C:/fixture/python.exe"),
                QStringLiteral("C:/fixture/ComfyUI"),
                QStringLiteral("C:/fixture/ComfyUI/custom_nodes/plugin/requirements.txt"))
                .value(QStringLiteral("ok"))
                .toBool());
    REQUIRE(operations.last() == QStringLiteral("packages.installRequirements"));
    REQUIRE(lastRequest.value(QStringLiteral("workingDirectory")).toString()
            == QStringLiteral("C:/fixture/ComfyUI"));
    REQUIRE(lastRequest.value(QStringLiteral("requirementsPath")).toString()
            == QStringLiteral("C:/fixture/ComfyUI/custom_nodes/plugin/requirements.txt"));

    const QStringList names = service.operations();
    REQUIRE(names.contains(QStringLiteral("packages.dependencies.audit")));
    REQUIRE(names.contains(QStringLiteral("environment.create")));
    REQUIRE(names.contains(QStringLiteral("launch.waitReady")));
    REQUIRE(names.contains(QStringLiteral("plugins.install")));
    REQUIRE(names.contains(QStringLiteral("kernel.switch")));
}

void componentCommitUsesVerifiedCandidate()
{
    QTemporaryDir temporary;
    REQUIRE(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("候选 环境"));
    const QString comfy = QDir(root).filePath(QStringLiteral("ComfyUI"));
    const QString originalPython = QDir(root).filePath(QStringLiteral("python/python.exe"));
    const QString candidatePython = QDir(root).filePath(QStringLiteral("candidate/python.exe"));
    const QString settings = QDir(root).filePath(QStringLiteral("settings.json"));
    writeFile(originalPython, "fixture");
    writeFile(candidatePython, "fixture");
    const QJsonObject original{
        {QStringLiteral("Id"), QStringLiteral("composition-profile")},
        {QStringLiteral("Name"), QStringLiteral("环境")},
        {QStringLiteral("RootPath"), root},
        {QStringLiteral("ComfyPath"), comfy},
        {QStringLiteral("PythonPath"), originalPython},
        {QStringLiteral("GitPath"), QStringLiteral("git")},
    };
    QJsonObject prepared = original;
    prepared.insert(QStringLiteral("PythonPath"), candidatePython);
    writeFile(settings, QJsonDocument(QJsonObject{
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("Profiles"), QJsonArray{original}},
        {QStringLiteral("ActiveProfileId"), QStringLiteral("composition-profile")},
    }).toJson(QJsonDocument::Indented));

    QStringList calls;
    cj::repositories::CompositionOptions options;
    options.packageInvoker = [&](const QString& operation, const QJsonObject& request) {
        calls.append(operation);
        if (operation != QStringLiteral("packages.candidate.get")
            || request.value(QStringLiteral("candidateToken")).toString()
                != QStringLiteral("candidate-1")) {
            return QJsonObject{{QStringLiteral("ok"), false},
                {QStringLiteral("code"), QStringLiteral("invalid_candidate")}};
        }
        return QJsonObject{
            {QStringLiteral("ok"), true},
            {QStringLiteral("originalProfile"), original},
            {QStringLiteral("preparedProfile"), prepared},
            {QStringLiteral("candidatePath"), QDir(root).filePath(QStringLiteral("candidate"))},
        };
    };
    cj::repositories::CompositionService service(options);
    const QJsonObject unverified = service.invoke(
        QStringLiteral("environment.component.commit"),
        QJsonObject{{QStringLiteral("candidateToken"), QStringLiteral("unknown")}});
    REQUIRE(!unverified.value(QStringLiteral("ok")).toBool());
    REQUIRE(unverified.value(QStringLiteral("code")).toString()
            == QStringLiteral("invalid_candidate"));

    const QJsonObject committed = service.invoke(
        QStringLiteral("environment.component.commit"),
        QJsonObject{
            {QStringLiteral("candidateToken"), QStringLiteral("candidate-1")},
            {QStringLiteral("SettingsPath"), settings},
            {QStringLiteral("ProfileId"), QStringLiteral("composition-profile")},
            {QStringLiteral("preparedProfile"),
             QJsonObject{{QStringLiteral("PythonPath"), QStringLiteral("C:/untrusted/python.exe")}}},
        });
    if (!committed.value(QStringLiteral("ok")).toBool()) {
        throw RequirementFailure(
            QStringLiteral("component commit failed: %1")
                .arg(committed.value(QStringLiteral("message")).toString())
                .toStdString());
    }
    REQUIRE(calls.last() == QStringLiteral("packages.candidate.get"));
    QJsonObject stored = QJsonDocument::fromJson(readFile(settings)).object();
    REQUIRE(stored.value(QStringLiteral("Profiles")).toArray().at(0).toObject()
                .value(QStringLiteral("PythonPath")).toString()
            == candidatePython);
    REQUIRE(stored.value(QStringLiteral("PreviousComponents")).toObject()
                .value(QStringLiteral("composition-profile")).toObject()
                .value(QStringLiteral("PythonPath")).toString()
            == originalPython);
    REQUIRE(committed.value(QStringLiteral("candidateToken")).toString()
            == QStringLiteral("candidate-1"));

    const QJsonObject rolledBack = service.invoke(
        QStringLiteral("environment.component.rollback"),
        QJsonObject{
            {QStringLiteral("SettingsPath"), settings},
            {QStringLiteral("ProfileId"), QStringLiteral("composition-profile")},
        });
    REQUIRE(rolledBack.value(QStringLiteral("ok")).toBool());
    stored = QJsonDocument::fromJson(readFile(settings)).object();
    REQUIRE(stored.value(QStringLiteral("Profiles")).toArray().at(0).toObject()
                .value(QStringLiteral("PythonPath")).toString()
            == originalPython);
}

void kernelSwitchInstallsCandidateDependencies()
{
    QTemporaryDir temporary(QDir::current().filePath(QStringLiteral("kernel-repair-XXXXXX")));
    REQUIRE(temporary.isValid());
    const QDir fixture(temporary.path());
    const QString root = fixture.filePath(QStringLiteral("ComfyUI"));
    REQUIRE(QDir().mkpath(root));
    const QString python = QStandardPaths::findExecutable(QStringLiteral("python"));
    REQUIRE(!python.isEmpty());
    const QJsonObject source = cj::repositories::compositionInvoke(QStringLiteral("packages.venv"), {
        {QStringLiteral("pythonPath"), python},
        {QStringLiteral("venvPath"), fixture.filePath(QStringLiteral("source"))},
        {QStringLiteral("workingDirectory"), root},
    });
    REQUIRE(source.value(QStringLiteral("ok")).toBool());
    const QString sourcePython = source.value(QStringLiteral("pythonPath")).toString();
    const QString wheel = fixture.filePath(QStringLiteral("kernel_fixture-1.0-py3-none-any.whl"));
    const QString sourceWheel = fixture.filePath(QStringLiteral("source_only-1.0-py3-none-any.whl"));
    const QString wheelScript = QStringLiteral(R"PY(
import sys, zipfile
for path, module in zip(sys.argv[1:], ('kernel_fixture', 'source_only')):
    with zipfile.ZipFile(path, 'w') as archive:
        archive.writestr(module + '.py', 'VERSION = 1\n')
        prefix = module + '-1.0.dist-info/'
        archive.writestr(prefix + 'METADATA', 'Metadata-Version: 2.1\nName: ' + module + '\nVersion: 1.0\n')
        archive.writestr(prefix + 'WHEEL', 'Wheel-Version: 1.0\nRoot-Is-Purelib: true\nTag: py3-none-any\n')
        archive.writestr(prefix + 'RECORD', '')
)PY");
    QProcess wheelBuilder;
    wheelBuilder.start(python, {QStringLiteral("-I"), QStringLiteral("-c"), wheelScript, wheel, sourceWheel});
    REQUIRE(wheelBuilder.waitForFinished(30'000) && wheelBuilder.exitCode() == 0);
    QProcess installSourceWheel;
    installSourceWheel.start(sourcePython, {QStringLiteral("-I"), QStringLiteral("-m"), QStringLiteral("pip"),
        QStringLiteral("install"), QStringLiteral("--no-index"), sourceWheel});
    REQUIRE(installSourceWheel.waitForFinished(60'000) && installSourceWheel.exitCode() == 0);
    REQUIRE(QFile::remove(sourceWheel));

    git(root, {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("original")});
    configureRepository(root);
    const QString requirements = QDir(root).filePath(QStringLiteral("requirements.txt"));
    writeFile(requirements, "kernel-fixture==1.0\nsource-only==1.0\n");
    commitAll(root, QStringLiteral("local wheel"));
    git(root, {QStringLiteral("tag"), QStringLiteral("v1.0.0")});
    const QString target = git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    writeFile(requirements, "kernel-fixture==2.0\n");
    commitAll(root, QStringLiteral("unavailable wheel"));
    git(root, {QStringLiteral("tag"), QStringLiteral("v1.1.0")});
    writeFile(requirements, "# original\n");
    commitAll(root, QStringLiteral("initial"));

    auto original = profile(root);
    original.insert(QStringLiteral("rootPath"), temporary.path());
    original.insert(QStringLiteral("pythonPath"), sourcePython);
    const QString settings = fixture.filePath(QStringLiteral("settings.json"));
    writeFile(settings, QJsonDocument(QJsonObject{
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("Profiles"), QJsonArray{original}},
        {QStringLiteral("ActiveProfileId"), original.value(QStringLiteral("id"))},
    }).toJson());
    const auto before = cj::repositories::compositionInvoke(QStringLiteral("packages.freeze"), {
        {QStringLiteral("pythonPath"), sourcePython}, {QStringLiteral("workingDirectory"), root},
    });
    REQUIRE(before.value(QStringLiteral("ok")).toBool());
    QJsonObject request{
        {QStringLiteral("profile"), original},
        {QStringLiteral("cacheDirectory"), fixture.filePath(QStringLiteral("kernel-cache"))},
        {QStringLiteral("revision"), QStringLiteral("v1.0.0")},
        {QStringLiteral("dependencyRepair"), QJsonObject{
            {QStringLiteral("settingsPath"), settings}, {QStringLiteral("candidateRoot"), temporary.path()},
            {QStringLiteral("noIndex"), true}, {QStringLiteral("wheelDirectory"), temporary.path()},
        }},
    };
    cj::repositories::CompositionService service;
    REQUIRE(service.invoke(QStringLiteral("kernel.refreshCheckout"), request).value(QStringLiteral("ok")).toBool());
    const auto switched = service.invoke(QStringLiteral("kernel.switch"), request);
    if (!switched.value(QStringLiteral("ok")).toBool())
        throw RequirementFailure(QJsonDocument(switched).toJson(QJsonDocument::Compact).toStdString());
    REQUIRE(switched.value(QStringLiteral("componentRepair")).toObject().value(QStringLiteral("ok")).toBool());
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == target);
    const QByteArray committedSettings = readFile(settings);
    const auto current = QJsonDocument::fromJson(committedSettings).object().value(QStringLiteral("Profiles")).toArray().at(0).toObject();
    const QString candidate = current.value(QStringLiteral("pythonPath")).toString();
    REQUIRE(candidate != sourcePython && QFileInfo(candidate).isFile());
    const auto installed = service.auditDependencies(candidate, root);
    REQUIRE(installed.value(QStringLiteral("ok")).toBool() && installed.value(QStringLiteral("missing")).toArray().isEmpty());
    const auto sourceAfter = service.invoke(QStringLiteral("packages.freeze"), {
        {QStringLiteral("pythonPath"), sourcePython}, {QStringLiteral("workingDirectory"), root},
    });
    REQUIRE(sourceAfter.value(QStringLiteral("packages")) == before.value(QStringLiteral("packages")));
    request.insert(QStringLiteral("profile"), current);
    request.insert(QStringLiteral("revision"), QStringLiteral("v1.1.0"));
    const auto failed = service.invoke(QStringLiteral("kernel.switch"), request);
    REQUIRE(!failed.value(QStringLiteral("ok")).toBool());
    REQUIRE(git(root, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}) == target);
    REQUIRE(readFile(settings) == committedSettings);
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const QList<QPair<QString, std::function<void()>>> cases{
        {QStringLiteral("kernelSwitchUsesAuditAndFailsClosed"),
            kernelSwitchUsesAuditAndFailsClosed},
        {QStringLiteral("explicitPackageEntryPointsDelegate"),
            explicitPackageEntryPointsDelegate},
        {QStringLiteral("componentCommitUsesVerifiedCandidate"),
            componentCommitUsesVerifiedCandidate},
        {QStringLiteral("kernelSwitchInstallsCandidateDependencies"),
            kernelSwitchInstallsCandidateDependencies},
    };
    int failures = 0;
    for (const auto& [name, callback] : cases) {
        try {
            callback();
            std::cout << "PASS " << name.toStdString() << std::endl;
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name.toStdString() << ": " << error.what() << '\n';
        }
    }
    return failures == 0 ? 0 : 1;
}
