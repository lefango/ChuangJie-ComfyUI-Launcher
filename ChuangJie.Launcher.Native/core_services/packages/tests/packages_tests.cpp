#include "cj/core/packages.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

using namespace cj::packages;

void require(bool condition, const std::string& message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void writeFile(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
        "failed to write fixture file: " + path.toStdString());
    require(file.write(bytes) == bytes.size(), "failed to write fixture bytes");
}

QString seedPython()
{
    const QString configured = qEnvironmentVariable("CJ_TEST_PYTHON");
    if (!configured.isEmpty() && QFileInfo(configured).isFile())
        return configured;
    for (const QString& name : {QStringLiteral("python"), QStringLiteral("python3")}) {
        const QString found = QStandardPaths::findExecutable(name);
        if (!found.isEmpty())
            return found;
    }
    return {};
}

QString createFixtureWheel(const QString& root)
{
    const QString source = QDir(root).filePath(QStringLiteral("wheel-src"));
    writeFile(QDir(source).filePath(QStringLiteral("fixture_pkg/__init__.py")),
        "VALUE = 1\n");
    writeFile(QDir(source).filePath(QStringLiteral("fixture_pkg-0.1.0.dist-info/METADATA")),
        "Metadata-Version: 2.1\nName: fixture-pkg\nVersion: 0.1.0\n");
    writeFile(QDir(source).filePath(QStringLiteral("fixture_pkg-0.1.0.dist-info/WHEEL")),
        "Wheel-Version: 1.0\nGenerator: cj-packages-test\nRoot-Is-Purelib: true\nTag: py3-none-any\n");
    writeFile(QDir(source).filePath(QStringLiteral("fixture_pkg-0.1.0.dist-info/RECORD")),
        "fixture_pkg/__init__.py,,\n"
        "fixture_pkg-0.1.0.dist-info/METADATA,,\n"
        "fixture_pkg-0.1.0.dist-info/WHEEL,,\n"
        "fixture_pkg-0.1.0.dist-info/RECORD,,\n");
    const QString wheel = QDir(root).filePath(QStringLiteral("fixture_pkg-0.1.0-py3-none-any.whl"));
    const QString script = QStringLiteral(
        "import pathlib, sys, zipfile\n"
        "root = pathlib.Path(sys.argv[1])\n"
        "out = pathlib.Path(sys.argv[2])\n"
        "with zipfile.ZipFile(out, 'w') as archive:\n"
        "    for path in sorted(root.rglob('*')):\n"
        "        if path.is_file():\n"
        "            archive.write(path, path.relative_to(root).as_posix())\n");
    QProcess process;
    process.start(seedPython(), {QStringLiteral("-I"), QStringLiteral("-c"), script, source, wheel});
    require(process.waitForFinished(60'000) && process.exitStatus() == QProcess::NormalExit
            && process.exitCode() == 0,
        "failed to create fixture wheel: " + process.readAllStandardError().toStdString());
    require(QFileInfo(wheel).isFile(), "fixture wheel was not created");
    return wheel;
}

QJsonObject invoke(const QString& operation, QJsonObject request)
{
    return cj::packages::invoke(operation, request);
}

void testVenvAndList(const QString& python, const QString& root, QString* venvPython)
{
    const QString venvPath = QDir(root).filePath(QStringLiteral("venv"));
    QJsonObject request{
        {QStringLiteral("pythonPath"), python},
        {QStringLiteral("venvPath"), venvPath},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("timeoutMs"), 600'000},
    };
    const QJsonObject created = invoke(QStringLiteral("packages.venv"), request);
    require(created.value(QStringLiteral("ok")).toBool(),
        "venv creation failed: " + created.value(QStringLiteral("message")).toString().toStdString());
    require(created.value(QStringLiteral("created")).toBool(), "first venv call did not create a venv");
    *venvPython = created.value(QStringLiteral("pythonPath")).toString();
    require(QFileInfo(*venvPython).isFile(), "venv python path was not created");

    const QJsonObject reused = invoke(QStringLiteral("packages.venv"), request);
    require(reused.value(QStringLiteral("ok")).toBool() && reused.value(QStringLiteral("reused")).toBool(),
        "venv reuse did not report reused");

    const QJsonObject listed = invoke(QStringLiteral("packages.list"), {
        {QStringLiteral("pythonPath"), *venvPython},
        {QStringLiteral("workingDirectory"), root},
    });
    require(listed.value(QStringLiteral("ok")).toBool(),
        "pip list failed: " + listed.value(QStringLiteral("message")).toString().toStdString());
    require(listed.value(QStringLiteral("packages")).isArray(), "pip list did not return packages");
}

void testProbe(const QString& python, const QString& venvPython, const QString& root)
{
    const QJsonObject seed = invoke(QStringLiteral("packages.probe"), {
        {QStringLiteral("pythonPath"), python},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("probeSystemTools"), true},
    });
    require(seed.value(QStringLiteral("ok")).toBool(),
        "seed python probe failed: " + seed.value(QStringLiteral("message")).toString().toStdString());
    require(!seed.value(QStringLiteral("version")).toString().isEmpty(), "probe omitted Python version");
    require(!seed.value(QStringLiteral("venv")).toBool(), "seed interpreter was reported as a venv");
    const auto identity = seed.value(QStringLiteral("python")).toObject();
    require(!identity.value(QStringLiteral("baseExecutable")).toString().isEmpty(),
        "probe omitted the base interpreter");
    require(identity.contains(QStringLiteral("torchvisionVersion"))
        && identity.contains(QStringLiteral("torchaudioVersion")), "probe omitted PyTorch companion metadata");
    require(seed.value(QStringLiteral("warnings")).isArray(), "system probes omitted warnings");
    if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
        require(QFileInfo(seed.value(QStringLiteral("gitPath")).toString()).isFile()
            && !seed.value(QStringLiteral("gitVersion")).toString().isEmpty(), "system Git probe failed");
    }

    const QJsonObject venv = invoke(QStringLiteral("packages.probe"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
    });
    require(venv.value(QStringLiteral("ok")).toBool(), "venv probe failed");
    require(venv.value(QStringLiteral("venv")).toBool(), "venv interpreter was not detected");
}

void testWheelInstallAndUninstall(const QString& venvPython, const QString& root, const QString& wheel)
{
    const QJsonObject rejected = invoke(QStringLiteral("packages.install"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("packages"), QJsonArray{QStringLiteral("--target=../outside")}},
        {QStringLiteral("noIndex"), true},
    });
    require(!rejected.value(QStringLiteral("ok")).toBool()
            && rejected.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_arguments"),
        "pip option injection was not rejected");

    const QJsonObject installed = invoke(QStringLiteral("packages.install"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("packages"), QJsonArray{wheel}},
        {QStringLiteral("noIndex"), true},
        {QStringLiteral("timeoutMs"), 300'000},
    });
    require(installed.value(QStringLiteral("ok")).toBool(),
        "local wheel install failed: " + installed.value(QStringLiteral("message")).toString().toStdString());

    const QJsonObject listed = invoke(QStringLiteral("packages.list"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
    });
    const QJsonArray packages = listed.value(QStringLiteral("packages")).toArray();
    bool found = false;
    for (const QJsonValue& value : packages) {
        if (value.toObject().value(QStringLiteral("name")).toString().compare(
                QStringLiteral("fixture-pkg"), Qt::CaseInsensitive) == 0)
            found = true;
    }
    require(found, "installed wheel was missing from pip list");

    const QJsonObject removed = invoke(QStringLiteral("packages.uninstall"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("packages"), QJsonArray{QStringLiteral("fixture-pkg")}},
        {QStringLiteral("timeoutMs"), 120'000},
    });
    require(removed.value(QStringLiteral("ok")).toBool(),
        "uninstall failed: " + removed.value(QStringLiteral("message")).toString().toStdString());
}

void testRequirements(const QString& venvPython, const QString& root, const QString& wheel)
{
    const QString requirements = QDir(root).filePath(QStringLiteral("requirements.txt"));
    writeFile(requirements, (wheel + "\n").toUtf8());
    const QJsonObject installed = invoke(QStringLiteral("packages.installRequirements"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("requirementsPath"), requirements},
        {QStringLiteral("noIndex"), true},
        {QStringLiteral("timeoutMs"), 300'000},
    });
    require(installed.value(QStringLiteral("ok")).toBool(),
        "requirements install failed: " + installed.value(QStringLiteral("message")).toString().toStdString());
    const QJsonObject checked = invoke(QStringLiteral("packages.check"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
    });
    require(checked.value(QStringLiteral("ok")).toBool(),
        "pip check failed: " + checked.value(QStringLiteral("message")).toString().toStdString());
}

void testEnvironmentCreate(const QString& python, const QString& root, const QString& wheel)
{
    const QString target = QDir(root).filePath(QStringLiteral("environment"));
    QDir().mkpath(target);
    writeFile(QDir(target).filePath(QStringLiteral("requirements.txt")), (wheel + "\n").toUtf8());
    const QJsonObject created = invoke(QStringLiteral("packages.environment.create"), {
        {QStringLiteral("target"), target},
        {QStringLiteral("seedPython"), python},
        {QStringLiteral("profile"), QJsonObject{
            {QStringLiteral("id"), QStringLiteral("fixture-profile")},
            {QStringLiteral("name"), QStringLiteral("Fixture environment")},
        }},
        {QStringLiteral("ownershipToken"), QStringLiteral("fixture-token")},
        {QStringLiteral("noIndex"), true},
        {QStringLiteral("timeoutMs"), 600'000},
    });
    require(created.value(QStringLiteral("ok")).toBool(),
        "environment create failed: " + created.value(QStringLiteral("message")).toString().toStdString());
    const QJsonObject profile = created.value(QStringLiteral("profile")).toObject();
    require(profile.value(QStringLiteral("id")).toString() == QStringLiteral("fixture-profile"),
        "environment create lost the profile id");
    require(profile.value(QStringLiteral("comfyPath")).toString() == target,
        "environment create reported the wrong target");
    const QJsonArray createdPaths = created.value(QStringLiteral("createdPaths")).toArray();
    require(createdPaths.size() == 1 && createdPaths.first().toString().startsWith(target),
        "environment create did not report the venv it created");
    const QJsonObject ownership = created.value(QStringLiteral("ownership")).toObject();
    require(ownership.value(QStringLiteral("token")).toString() == QStringLiteral("fixture-token")
            && ownership.value(QStringLiteral("owned")).toBool(),
        "environment create did not return the operation ownership");

    const QJsonObject listed = invoke(QStringLiteral("packages.list"), {
        {QStringLiteral("pythonPath"), profile.value(QStringLiteral("pythonPath")).toString()},
        {QStringLiteral("workingDirectory"), target},
    });
    require(listed.value(QStringLiteral("ok")).toBool(), "environment create venv could not run pip");

    const QString userFile = QDir(target).filePath(QStringLiteral("user-file.txt"));
    writeFile(userFile, "keep me\n");
    const QString lateVenvFile = QDir(target).filePath(QStringLiteral(".venv/later-user-file.txt"));
    writeFile(lateVenvFile, "keep venv user file\n");

    const QJsonObject forged = invoke(QStringLiteral("packages.environment.rollback"), {
        {QStringLiteral("ownership"), QJsonObject{
            {QStringLiteral("token"), QStringLiteral("forged-token")},
            {QStringLiteral("owned"), true},
            {QStringLiteral("target"), target},
            {QStringLiteral("createdPaths"), QJsonArray{QDir(target).filePath(QStringLiteral(".venv"))}},
        }},
    });
    require(!forged.value(QStringLiteral("ok")).toBool()
            && forged.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_ownership"),
        "forged rollback token was accepted");

    const QJsonObject rolledBack = invoke(QStringLiteral("packages.environment.rollback"), {
        {QStringLiteral("ownership"), ownership},
    });
    require(rolledBack.value(QStringLiteral("ok")).toBool(),
        "environment rollback failed: " + rolledBack.value(QStringLiteral("message")).toString().toStdString());
    require(!QFileInfo(QDir(target).filePath(QStringLiteral(".venv/Scripts/python.exe"))).exists(),
        "environment rollback did not remove its venv interpreter");
    require(QFileInfo(userFile).isFile(), "environment rollback removed a user file");
    require(QFileInfo(lateVenvFile).isFile(), "environment rollback removed a later venv file");
}

void testFailedCandidateRollback(const QString& python, const QString& root)
{
    const QString target = QDir(root).filePath(QStringLiteral("failed-environment"));
    QDir().mkpath(target);
    const QJsonObject failed = invoke(QStringLiteral("packages.environment.create"), {
        {QStringLiteral("target"), target},
        {QStringLiteral("seedPython"), python},
        {QStringLiteral("ownershipToken"), QStringLiteral("failed-token")},
        {QStringLiteral("noIndex"), true},
        {QStringLiteral("timeoutMs"), 600'000},
    });
    require(!failed.value(QStringLiteral("ok")).toBool()
            && failed.value(QStringLiteral("code")).toString() == QStringLiteral("requirements_missing"),
        "failed environment candidate did not report missing requirements");
    const QJsonObject ownership = failed.value(QStringLiteral("ownership")).toObject();
    require(ownership.value(QStringLiteral("token")).toString() == QStringLiteral("failed-token")
            && ownership.value(QStringLiteral("owned")).toBool(),
        "failed environment candidate did not retain its ownership");
    const QString lateFile = QDir(target).filePath(QStringLiteral(".venv/failed-candidate-user.txt"));
    writeFile(lateFile, "preserve\n");
    const QJsonObject rolledBack = invoke(QStringLiteral("packages.environment.rollback"), {
        {QStringLiteral("ownership"), ownership},
    });
    require(rolledBack.value(QStringLiteral("ok")).toBool(), "failed candidate rollback failed");
    require(QFileInfo(lateFile).isFile(), "failed candidate rollback removed a later user file");
}

void testRoutes()
{
    const QJsonObject configured = invoke(QStringLiteral("packages.routes"), {
        {QStringLiteral("network"), QJsonObject{
            {QStringLiteral("pipIndexUrl"), QStringLiteral("https://custom.example/simple")},
        }},
    });
    require(configured.value(QStringLiteral("ok")).toBool(), "configured route failed");
    require(configured.value(QStringLiteral("indexUrls")).toArray().first().toString()
            == QStringLiteral("https://custom.example/simple"),
        "configured route did not preserve its index");

    const QJsonObject automatic = invoke(QStringLiteral("packages.routes"), {
        {QStringLiteral("network"), QJsonObject{
            {QStringLiteral("mirrors"), QJsonObject{{QStringLiteral("pip"), QStringLiteral("auto")}}},
        }},
    });
    require(automatic.value(QStringLiteral("ok")).toBool(), "automatic route failed");
    const QJsonArray indexes = automatic.value(QStringLiteral("indexUrls")).toArray();
    require(!indexes.isEmpty() && indexes.first().toString() == QStringLiteral("https://pypi.org/simple"),
        "automatic route did not keep the official source first");
    bool mirror = false;
    for (const QJsonValue& value : indexes)
        mirror |= value.toString().contains(QStringLiteral("aliyun.com"));
    require(mirror, "automatic route omitted the Aliyun fallback");
}

void testDependencyAudit(const QString& venvPython, const QString& root)
{
    const QString target = QDir(root).filePath(QStringLiteral("audit-target-\u5ba1\u8ba1"));
    QDir().mkpath(target);
    const QString included = QDir(target).filePath(QStringLiteral("\u5b50 \u76ee\u5f55/extra.txt"));
    writeFile(included, "-r ../nested.txt\nthird-missing-cj-pkg>=2\n");
    const QString nested = QDir(target).filePath(QStringLiteral("nested.txt"));
    writeFile(nested, "second-missing-cj-pkg\n");
    writeFile(QDir(target).filePath(QStringLiteral("requirements.txt")),
        "pip>=1\n"
        "first-missing-cj-pkg==1.0\n"
        "not-real-cj-pkg; sys_platform == 'not-real'\n"
        "-r \u5b50 \u76ee\u5f55/extra.txt\n");

    const QJsonObject audit = invoke(QStringLiteral("packages.dependencies.audit"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("comfyPath"), target},
    });
    require(audit.value(QStringLiteral("ok")).toBool(),
        "dependency audit failed: " + audit.value(QStringLiteral("message")).toString().toStdString());
    QStringList missing;
    for (const QJsonValue& value : audit.value(QStringLiteral("missing")).toArray())
        missing.append(value.toString());
    require(missing.join(QLatin1Char('\n')).contains(QStringLiteral("first-missing-cj-pkg")),
        "dependency audit missed the direct requirement");
    require(missing.join(QLatin1Char('\n')).contains(QStringLiteral("second-missing-cj-pkg")),
        "dependency audit missed the included requirement");
    require(missing.join(QLatin1Char('\n')).contains(QStringLiteral("third-missing-cj-pkg")),
        "dependency audit missed the nested requirement");
    require(!missing.join(QLatin1Char('\n')).contains(QStringLiteral("not-real-cj-pkg")),
        "dependency audit ignored the platform marker");
    const QString stamp = audit.value(QStringLiteral("stamp")).toString();
    require(stamp.size() == 64, "dependency audit did not return a SHA-256 stamp");

    const QJsonObject unchanged = invoke(QStringLiteral("packages.dependencies.stamp"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("comfyPath"), target},
    });
    require(unchanged.value(QStringLiteral("stamp")).toString() == stamp,
        "dependency stamp changed without requirement changes");
    writeFile(nested, "second-missing-cj-pkg\nfourth-missing-cj-pkg\n");
    const QJsonObject changed = invoke(QStringLiteral("packages.dependencies.stamp"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("comfyPath"), target},
    });
    require(changed.value(QStringLiteral("stamp")).toString() != stamp,
        "dependency stamp ignored included requirements changes");
}

void testCancellation(const QString& python, const QString& root)
{
    std::atomic_bool cancelled = false;
    std::thread trigger([&cancelled] {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        cancelled.store(true);
    });
    const QJsonObject result = cj::packages::invoke(QStringLiteral("packages.toolVersion"), {
        {QStringLiteral("executable"), python},
        {QStringLiteral("arguments"), QJsonArray{
            QStringLiteral("-c"), QStringLiteral("import time; time.sleep(30)")}},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("timeoutMs"), 60'000},
    }, {}, [&cancelled] { return cancelled.load(); });
    trigger.join();
    require(!result.value(QStringLiteral("ok")).toBool(), "cancelled process reported success");
    require(result.value(QStringLiteral("code")).toString() == QStringLiteral("cancelled"),
        "cancelled process reported the wrong error: "
            + result.value(QStringLiteral("code")).toString().toStdString());
}

void testComponentHealthAndCache(const QString& venvPython, const QString& root)
{
    const QJsonObject health = invoke(QStringLiteral("packages.components.health"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("comfyPath"), root},
        {QStringLiteral("device"), QStringLiteral("cpu")},
    });
    require(health.value(QStringLiteral("ok")).toBool(),
        "component health failed: " + health.value(QStringLiteral("message")).toString().toStdString());
    const QJsonArray checks = health.value(QStringLiteral("checks")).toArray();
    require(checks.contains(QStringLiteral("pip check")) && checks.contains(QStringLiteral("torch")),
        "component health omitted its checks");

    const QString cache = QDir(root).filePath(QStringLiteral("component-cache"));
    const QJsonObject page{
        {QStringLiteral("key"), QStringLiteral("identity-1")},
        {QStringLiteral("component"), QStringLiteral("python")},
        {QStringLiteral("options"), QJsonArray{QJsonObject{
            {QStringLiteral("id"), QStringLiteral("python-3.13")},
            {QStringLiteral("version"), QStringLiteral("3.13.11")},
        }}},
    };
    const QJsonObject saved = invoke(QStringLiteral("packages.components.cache.save"), {
        {QStringLiteral("directory"), cache},
        {QStringLiteral("component"), QStringLiteral("python")},
        {QStringLiteral("key"), QStringLiteral("identity-1")},
        {QStringLiteral("page"), page},
    });
    require(saved.value(QStringLiteral("ok")).toBool(), "component cache save failed");
    const QJsonObject loaded = invoke(QStringLiteral("packages.components.cache.load"), {
        {QStringLiteral("directory"), cache},
        {QStringLiteral("component"), QStringLiteral("python")},
        {QStringLiteral("key"), QStringLiteral("identity-1")},
    });
    require(loaded.value(QStringLiteral("page")).toObject().value(QStringLiteral("options")).toArray().size() == 1,
        "component cache load did not return the saved page");
    const QJsonObject mismatch = invoke(QStringLiteral("packages.components.cache.load"), {
        {QStringLiteral("directory"), cache},
        {QStringLiteral("component"), QStringLiteral("python")},
        {QStringLiteral("key"), QStringLiteral("identity-2")},
    });
    require(mismatch.value(QStringLiteral("page")).isNull(),
        "component cache accepted a mismatched identity");
    const QJsonObject identity = invoke(QStringLiteral("packages.components.cache.identity"), {
        {QStringLiteral("profile"), QJsonObject{
            {QStringLiteral("id"), QStringLiteral("fixture-profile")},
            {QStringLiteral("comfyPath"), root},
            {QStringLiteral("pythonPath"), venvPython},
        }},
        {QStringLiteral("network"), QJsonObject{}},
    });
    require(identity.value(QStringLiteral("identity")).toString().size() == 64,
        "component cache identity was not a SHA-256 digest");
}

void testAttentionDetect(const QString& venvPython, const QString& root)
{
    const QJsonObject detected = invoke(QStringLiteral("packages.attention.detect"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
    });
    require(detected.value(QStringLiteral("ok")).toBool(),
        "attention detect failed: " + detected.value(QStringLiteral("message")).toString().toStdString());
    require(!detected.value(QStringLiteral("available")).toBool(),
        "attention detect reported Sage without installed packages");
    const QJsonObject missingOverlay = invoke(QStringLiteral("packages.attention.detect"), {
        {QStringLiteral("pythonPath"), venvPython},
        {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("overlayPath"), QDir(root).filePath(QStringLiteral("absent-overlay"))},
    });
    require(!missingOverlay.value(QStringLiteral("ok")).toBool()
            && missingOverlay.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_arguments"),
        "attention detect accepted a missing overlay directory");
}

void testCandidate(const QString& venvPython, const QString& root)
{
    const QJsonObject profile{
        {QStringLiteral("Id"), QStringLiteral("candidate-fixture")},
        {QStringLiteral("ComfyPath"), root},
        {QStringLiteral("RootPath"), root},
        {QStringLiteral("PythonPath"), venvPython},
    };
    const QJsonObject sourceRequest{{QStringLiteral("pythonPath"), venvPython}, {QStringLiteral("workingDirectory"), root}};
    const auto original = invoke(QStringLiteral("packages.freeze"), sourceRequest);
    require(original.value(QStringLiteral("ok")).toBool(), "cannot read source packages");
    require(QJsonDocument(original).toJson().contains("fixture_pkg"), "test requires source wheel installed");
    QJsonObject request{
        {QStringLiteral("profile"), profile},
        {QStringLiteral("candidateRoot"), root},
        {QStringLiteral("wheelDirectory"), root},
        {QStringLiteral("noIndex"), true},
        {QStringLiteral("change"), QJsonObject{
            {QStringLiteral("action"), QStringLiteral("uninstall")},
            {QStringLiteral("packages"), QJsonArray{QStringLiteral("fixture-pkg")}},
        }},
    };
    const auto prepared = invoke(QStringLiteral("packages.candidate.prepare"), request);
    require(prepared.value(QStringLiteral("ok")).toBool(),
        "cannot prepare candidate: " + QJsonDocument(prepared).toJson(QJsonDocument::Compact).toStdString());
    const auto replacement = prepared.value(QStringLiteral("preparedProfile")).toObject();
    require(replacement.value(QStringLiteral("Id")) == profile.value(QStringLiteral("Id")), "candidate changed profile identity");
    const QString candidatePython = replacement.value(QStringLiteral("PythonPath")).toString();
    require(candidatePython != venvPython && QFileInfo(candidatePython).isFile(), "candidate reused the active Python");
    auto candidateRequest = sourceRequest;
    candidateRequest.insert(QStringLiteral("pythonPath"), candidatePython);
    const auto finalPackages = invoke(QStringLiteral("packages.freeze"), candidateRequest);
    require(finalPackages.value(QStringLiteral("ok")).toBool()
        && !QJsonDocument(finalPackages).toJson().contains("fixture_pkg"), "candidate uninstall did not complete");
    require(invoke(QStringLiteral("packages.freeze"), sourceRequest) == original, "candidate operation modified the source");
    require(invoke(QStringLiteral("packages.candidate.get"), {
        {QStringLiteral("candidateToken"), prepared.value(QStringLiteral("candidateToken"))},
    }) == prepared, "candidate token did not resolve the verified profiles");
    require(!invoke(QStringLiteral("packages.candidate.get"), {
        {QStringLiteral("candidateToken"), QStringLiteral("unissued")},
    }).value(QStringLiteral("ok")).toBool(), "caller-provided token was accepted");
    require(invoke(QStringLiteral("packages.candidate.release"), {
        {QStringLiteral("candidateToken"), prepared.value(QStringLiteral("candidateToken"))},
    }).value(QStringLiteral("released")).toBool() && QFileInfo(candidatePython).isFile(),
        "releasing the candidate metadata removed its files");

    request.insert(QStringLiteral("change"), QJsonObject{
        {QStringLiteral("action"), QStringLiteral("torch")},
        {QStringLiteral("packages"), QJsonArray{QStringLiteral("torch"),
            QStringLiteral("torchvision==0.1.0"), QStringLiteral("torchaudio==0.1.0")}},
        {QStringLiteral("indexUrl"), QStringLiteral("https://download.pytorch.org/whl/cpu")},
    });
    const auto unpinned = invoke(QStringLiteral("packages.candidate.prepare"), request);
    require(unpinned.value(QStringLiteral("code")).toString() == QStringLiteral("invalid_arguments")
        && !unpinned.contains(QStringLiteral("candidatePath")), "unversioned Torch created a candidate");

    const auto identity = invoke(QStringLiteral("packages.probe"), sourceRequest);
    const auto pythonVersion = identity.value(QStringLiteral("python")).toObject().value(QStringLiteral("version"));
    require(pythonVersion.isString(), "source interpreter version missing");
    request.insert(QStringLiteral("seedPython"), venvPython);
    request.insert(QStringLiteral("change"), QJsonObject{
        {QStringLiteral("action"), QStringLiteral("python")},
        {QStringLiteral("expectedVersion"), pythonVersion},
    });
    const auto migrated = invoke(QStringLiteral("packages.candidate.prepare"), request);
    require(migrated.value(QStringLiteral("ok")).toBool(), "Python candidate did not accept the probed version");
    candidateRequest.insert(QStringLiteral("pythonPath"), migrated.value(QStringLiteral("preparedProfile")).toObject()
        .value(QStringLiteral("PythonPath")));
    require(invoke(QStringLiteral("packages.freeze"), candidateRequest).value(QStringLiteral("packages"))
        == original.value(QStringLiteral("packages")), "Python replacement changed installed packages");
}

void testGitCandidate(const QString& venvPython, const QString& root)
{
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    require(!git.isEmpty(), "git executable is required");
    QJsonObject change{
        {QStringLiteral("action"), QStringLiteral("git")},
        {QStringLiteral("gitPath"), git},
        {QStringLiteral("expectedVersion"), QStringLiteral("0.0.fixture")},
    };
    QJsonObject request{
        {QStringLiteral("change"), change},
        {QStringLiteral("profile"), QJsonObject{
            {QStringLiteral("id"), QStringLiteral("component-fixture")},
            {QStringLiteral("comfyPath"), root},
            {QStringLiteral("pythonPath"), venvPython},
        }},
    };
    require(invoke(QStringLiteral("packages.candidate.prepare"), request).value(QStringLiteral("code")).toString()
        == QStringLiteral("component_health"), "Git candidate did not verify selected version");
    change.remove(QStringLiteral("expectedVersion"));
    request.insert(QStringLiteral("change"), change);
    const auto prepared = invoke(QStringLiteral("packages.candidate.prepare"), request);
    require(prepared.value(QStringLiteral("ok")).toBool()
        && prepared.value(QStringLiteral("preparedProfile")).toObject().value(QStringLiteral("gitPath")).toString() == git
        && !prepared.contains(QStringLiteral("candidatePath")), "Git candidate did not preserve tool ownership");
}

void testAttentionInstallGuards(const QString& venvPython, const QString& root)
{
    const QJsonObject wheel{
        {QStringLiteral("name"), QStringLiteral("sageattention-2.0.0-py3-none-any.whl")},
        {QStringLiteral("sha256"), QString(64, QLatin1Char('0'))},
        {QStringLiteral("sources"), QJsonArray{QStringLiteral("https://example.invalid/wheel.whl")}},
    };
    auto triton = wheel;
    triton.insert(QStringLiteral("name"), QStringLiteral("triton_windows-3.0.0-py3-none-any.whl"));
    QJsonObject request{
        {QStringLiteral("pythonPath"), venvPython}, {QStringLiteral("workingDirectory"), root},
        {QStringLiteral("overlayRoot"), root},
        {QStringLiteral("compatibility"), QJsonObject{{QStringLiteral("caps"), QJsonArray{QStringLiteral("8.6")}}}},
        {QStringLiteral("wheels"), QJsonArray{wheel, triton}},
    };
    const auto unsupported = invoke(QStringLiteral("packages.attention.install"), request);
    require(unsupported.value(QStringLiteral("code")).toString() == QStringLiteral("unsupported")
        && !unsupported.contains(QStringLiteral("candidatePath")), "CUDA guard ran after creating an overlay or downloading");
    triton.insert(QStringLiteral("sha256"), QStringLiteral("invalid"));
    request.insert(QStringLiteral("wheels"), QJsonArray{wheel, triton});
    require(invoke(QStringLiteral("packages.attention.install"), request).value(QStringLiteral("code")).toString()
        == QStringLiteral("invalid_arguments"), "Sage installer accepted a malformed SHA-256");
}

void testToolArchive(const QString& python, const QString& root)
{
    const QString archive = QDir(root).filePath(QStringLiteral("private-tool-fixture.zip"));
    const auto makeArchive = [&](const QString& entry) {
        const QString script = QStringLiteral("import sys, zipfile\n"
            "with zipfile.ZipFile(sys.argv[1], 'w') as package:\n"
            "    package.writestr(sys.argv[2], 'fixture data')\n");
        QProcess process;
        process.start(python, {QStringLiteral("-I"), QStringLiteral("-c"), script, archive, entry});
        require(process.waitForFinished(30'000) && process.exitCode() == 0, "private tool archive fixture failed");
        QFile file(archive);
        require(file.open(QIODevice::ReadOnly), "cannot open private tool archive fixture");
        return QString::fromLatin1(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha512).toBase64());
    };
    QJsonObject request{
        {QStringLiteral("tool"), QStringLiteral("git")},
        {QStringLiteral("version"), QStringLiteral("2.39.2.windows.1")},
        {QStringLiteral("seedPython"), python},
        {QStringLiteral("toolRoot"), root},
        {QStringLiteral("archivePath"), archive},
    };
    request.insert(QStringLiteral("sha512"), makeArchive(QStringLiteral("../must-not-escape")));
    const auto traversing = invoke(QStringLiteral("packages.tools.stage"), request);
    const QString rejectedPath = traversing.value(QStringLiteral("candidatePath")).toString();
    require(!rejectedPath.isEmpty() && !traversing.value(QStringLiteral("ok")).toBool()
        && traversing.value(QStringLiteral("standardError")).toString().contains(QStringLiteral("invalid path in tool archive"))
        && !QFileInfo(QDir(rejectedPath).filePath(QStringLiteral("must-not-escape"))).exists(),
        "archive path traversal was not rejected before writing");
    const QString cleanDigest = makeArchive(QStringLiteral("test/fixture.txt"));
    const auto outdated = invoke(QStringLiteral("packages.tools.stage"), request);
    require(outdated.value(QStringLiteral("code")).toString() == QStringLiteral("integrity"), "SHA-512 mismatch did not stop extraction");
    request.insert(QStringLiteral("sha512"), cleanDigest);
    const auto incomplete = invoke(QStringLiteral("packages.tools.stage"), request);
    const QDir candidate(incomplete.value(QStringLiteral("candidatePath")).toString());
    require(incomplete.value(QStringLiteral("code")).toString() == QStringLiteral("component_health")
        && QFileInfo(candidate.filePath(QStringLiteral("distribution/test/fixture.txt"))).isFile(),
        "verified archive did not extract before executable verification");

    const QString minGit = qEnvironmentVariable("CJ_PACKAGES_TEST_MINGIT_ARCHIVE");
    if (!minGit.isEmpty()) {
        request.insert(QStringLiteral("archivePath"), minGit);
        request.remove(QStringLiteral("sha512"));
        request.insert(QStringLiteral("sha256"),
            QStringLiteral("A53B90A42D9A5E3AC992F525B5805C4DBB8A013B09A32EDFDCF9A551FD8CFE2D"));
        const auto staged = invoke(QStringLiteral("packages.tools.stage"), request);
        require(staged.value(QStringLiteral("ok")).toBool()
            && staged.value(QStringLiteral("version")) == request.value(QStringLiteral("version")),
            "real MinGit package did not stage: " + QJsonDocument(staged).toJson(QJsonDocument::Compact).toStdString());
    }
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QString python = seedPython();
    if (python.isEmpty()) {
        std::cerr << "FAIL python interpreter is not available\n";
        return 1;
    }
    const QString runtimeRoot = qEnvironmentVariable("CJ_PACKAGES_TEST_ROOT");
    QTemporaryDir temporary;
    const QString root = runtimeRoot.isEmpty() ? temporary.path()
        : QDir(runtimeRoot).filePath(QStringLiteral("packages-")
            + QString::number(QCoreApplication::applicationPid()));
    QDir().mkpath(root);

    int failures = 0;
    const auto run = [&failures](const char* name, const auto& test) {
        try {
            test();
            std::cout << "PASS " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    };

    QString venvPython;
    QString wheel;
    try {
        wheel = createFixtureWheel(root);
    } catch (const std::exception& error) {
        std::cerr << "FAIL fixture wheel: " << error.what() << '\n';
        return 1;
    }

    run("venv creation and pip list", [&] { testVenvAndList(python, root, &venvPython); });
    if (venvPython.isEmpty()) {
        std::cerr << "venv python was not prepared; dependent tests skipped\n";
        return 1;
    }
    run("python probe", [&] { testProbe(python, venvPython, root); });
    run("wheel install/uninstall and option rejection",
        [&] { testWheelInstallAndUninstall(venvPython, root, wheel); });
    run("requirements and pip check", [&] { testRequirements(venvPython, root, wheel); });
    run("environment workflow entry", [&] { testEnvironmentCreate(python, root, wheel); });
    run("failed candidate rollback", [&] { testFailedCandidateRollback(python, root); });
    run("dependency audit and stamp", [&] { testDependencyAudit(venvPython, root); });
    run("component health and cache", [&] { testComponentHealthAndCache(venvPython, root); });
    run("attention detection", [&] { testAttentionDetect(venvPython, root); });
    run("verified independent component candidate", [&] { testCandidate(venvPython, root); });
    run("verified Git component candidate", [&] { testGitCandidate(venvPython, root); });
    run("digest-verified private tool archive", [&] { testToolArchive(python, root); });
    run("SageAttention install preconditions", [&] { testAttentionInstallGuards(venvPython, root); });
    run("network route selection", testRoutes);
    run("cancellation", [&] { testCancellation(python, root); });

    std::cout << (15 - failures) << "/15 tests passed\n";
    return failures == 0 ? 0 : 1;
}
