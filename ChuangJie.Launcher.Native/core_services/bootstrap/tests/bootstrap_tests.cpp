#include "cj/core/bootstrap.hpp"
#include "bootstrap_filesystem.hpp"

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
#include <QTemporaryDir>
#include <QUuid>

#include <iostream>

namespace {

int g_failures = 0;

void check(bool condition, const char* expression, int line)
{
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL line " << line << ": " << expression << '\n';
}

#define CHECK(value) check((value), #value, __LINE__)

void writeFile(const QString& path, const QByteArray& bytes)
{
    CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    CHECK(file.write(bytes) == bytes.size());
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QStringList lines(const QByteArray& bytes)
{
    QStringList result;
    for (const QString& line : QString::fromUtf8(bytes).split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) result.append(trimmed);
    }
    return result;
}

bool runTool(const QString& program, const QStringList& arguments,
    const QString& workingDirectory, QByteArray* output = nullptr)
{
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GIT_CONFIG_NOSYSTEM"), QStringLiteral("1"));
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(workingDirectory);
    process.setProgram(program);
    process.setArguments(arguments);
    process.start();
    if (!process.waitForStarted(10'000) || !process.waitForFinished(120'000)) {
        process.kill();
        process.waitForFinished(5'000);
        return false;
    }
    const QByteArray standardOutput = process.readAllStandardOutput();
    const QByteArray standardError = process.readAllStandardError();
    if (output) {
        *output = standardOutput + standardError;
    }
    if (process.exitCode() != 0) {
        std::cerr << "tool failed: " << program.toStdString() << ' '
                  << arguments.join(QLatin1Char(' ')).toStdString() << '\n'
                  << standardError.constData() << standardOutput.constData() << '\n';
        return false;
    }
    return true;
}

QString systemPython()
{
    const QString configured = qEnvironmentVariable("CJ_TEST_PYTHON");
    if (!configured.isEmpty() && QFileInfo(configured).isFile()) {
        return QFileInfo(configured).absoluteFilePath();
    }
    return QStandardPaths::findExecutable(QStringLiteral("python.exe"));
}

QString systemGit()
{
    const QString configured = qEnvironmentVariable("CJ_TEST_GIT");
    if (!configured.isEmpty() && QFileInfo(configured).isFile()) {
        return QFileInfo(configured).absoluteFilePath();
    }
    return QStandardPaths::findExecutable(QStringLiteral("git.exe"));
}

struct RepositoryFixture {
    QString path;
    QString commit;
};

RepositoryFixture makeRepository(const QString& root, bool healthy = true)
{
    const QString repository = QDir(root).filePath(QStringLiteral("仓库 空格/ComfyUI"));
    CHECK(QDir().mkpath(repository));
    const QString git = systemGit();
    CHECK(!git.isEmpty());
    CHECK(runTool(git, {QStringLiteral("init"), QStringLiteral("-b"),
                           QStringLiteral("main")},
        repository));
    CHECK(runTool(git, {QStringLiteral("config"), QStringLiteral("user.name"),
                           QStringLiteral("Fixture")},
        repository));
    CHECK(runTool(git, {QStringLiteral("config"), QStringLiteral("user.email"),
                           QStringLiteral("test@example.invalid")},
        repository));
    CHECK(runTool(git, {QStringLiteral("config"), QStringLiteral("core.autocrlf"),
                           QStringLiteral("false")},
        repository));
    writeFile(QDir(repository).filePath(QStringLiteral(".gitattributes")),
        "* text=auto eol=lf\n");
    const QByteArray mainScript = healthy
        ? QByteArrayLiteral(R"PY(
import argparse, json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
parser = argparse.ArgumentParser()
parser.add_argument("--listen", default="127.0.0.1")
parser.add_argument("--port", type=int, required=True)
args, _ = parser.parse_known_args()
class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.split("?", 1)[0] == "/system_stats":
            body = json.dumps({"system": {"os": "Windows", "fixture": True}, "devices": []}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        else:
            self.send_response(404)
            self.end_headers()
    def log_message(self, fmt, *args):
        pass
ThreadingHTTPServer((args.listen, args.port), Handler).serve_forever()
)PY")
        : QByteArrayLiteral("import sys\nsys.exit(3)\n");
    writeFile(QDir(repository).filePath(QStringLiteral("main.py")), mainScript);
    writeFile(QDir(repository).filePath(QStringLiteral("requirements.txt")), {});
    writeFile(QDir(repository).filePath(QStringLiteral("用户 文件.txt")),
        "fixture\n");
    CHECK(runTool(git, {QStringLiteral("add"), QStringLiteral("--all")}, repository));
    CHECK(runTool(git,
        {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("fixture 中文")},
        repository));
    QByteArray output;
    CHECK(runTool(git, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")},
        repository, &output));
    const QStringList commitLines = lines(output);
    return RepositoryFixture{repository,
        commitLines.isEmpty() ? QString() : commitLines.first()};
}

QJsonObject bootstrap(const QString& operation, const QJsonObject& request)
{
    const QJsonObject response = cj::bootstrap::invoke(operation, request);
    if (!response.value(QStringLiteral("ok")).toBool()) {
        std::cerr << operation.toStdString() << " failed: "
                  << QJsonDocument(response).toJson(QJsonDocument::Compact).constData()
                  << '\n';
    }
    return response;
}

void testCatalogAndDetection()
{
    const QJsonObject catalog =
        bootstrap(QStringLiteral("bootstrap.catalog"), QJsonObject{});
    CHECK(catalog.value(QStringLiteral("ok")).toBool());
    const QJsonObject python = catalog.value(QStringLiteral("python")).toObject();
    CHECK(python.value(QStringLiteral("version")).toString() == QStringLiteral("3.13.11"));
    CHECK(python.value(QStringLiteral("sha256")).toString()
          == QStringLiteral("30D4654B3EAC7DDFDF2682DB4C8DCB490F3055F4F33C6906D6B828F680152101"));
    const QJsonObject git = catalog.value(QStringLiteral("git")).toObject();
    CHECK(git.value(QStringLiteral("sha256")).toString()
          == QStringLiteral("A53B90A42D9A5E3AC992F525B5805C4DBB8A013B09A32EDFDCF9A551FD8CFE2D"));
    const QJsonObject torch = catalog.value(QStringLiteral("torch")).toObject();
    CHECK(torch.value(QStringLiteral("indexUrl")).toString()
          == QStringLiteral("https://download.pytorch.org/whl/cu130"));
    CHECK(torch.value(QStringLiteral("packages")).toArray().size() == 3);

    const QString pythonPath = systemPython();
    const QString gitPath = systemGit();
    if (pythonPath.isEmpty() || gitPath.isEmpty()) {
        std::cerr << "SKIP tool detection: python or git is unavailable\n";
        return;
    }
    const QJsonObject detected = bootstrap(QStringLiteral("bootstrap.tools.detect"),
        QJsonObject{
            {QStringLiteral("root"), QDir(QDir::tempPath()).filePath(QStringLiteral("detect-only"))},
            {QStringLiteral("seedPython"), pythonPath},
            {QStringLiteral("gitPath"), gitPath},
        });
    CHECK(detected.value(QStringLiteral("ok")).toBool());
    CHECK(detected.value(QStringLiteral("python")).toObject()
              .value(QStringLiteral("found")).toBool());
    CHECK(detected.value(QStringLiteral("python")).toObject()
              .value(QStringLiteral("source")).toString()
          == QStringLiteral("explicit"));
    CHECK(detected.value(QStringLiteral("git")).toObject()
              .value(QStringLiteral("found")).toBool());
    CHECK(detected.value(QStringLiteral("git")).toObject()
              .value(QStringLiteral("source")).toString()
          == QStringLiteral("explicit"));
}

void testCacheIntegrityAndUnknownTarget()
{
    QTemporaryDir temporary(QDir::currentPath() + QStringLiteral("/.bootstrap-test-XXXXXX"));
    CHECK(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("缓存 根"));
    const QString cached = QDir(root).filePath(
        QStringLiteral("downloads/python-3.13.11-amd64.exe"));
    writeFile(cached, "not the pinned installer");
    const QJsonObject download = cj::bootstrap::invoke(
        QStringLiteral("bootstrap.tools.download"),
        QJsonObject{{QStringLiteral("root"), root},
            {QStringLiteral("tool"), QStringLiteral("python")}});
    CHECK(!download.value(QStringLiteral("ok")).toBool());
    CHECK(download.value(QStringLiteral("code")).toString()
          == QStringLiteral("cache_hash_mismatch"));
    CHECK(readFile(cached) == QByteArray("not the pinned installer"));

    const QString unknownRoot = QDir(temporary.path()).filePath(QStringLiteral("未知 目标"));
    const QString keep = QDir(unknownRoot).filePath(
        QStringLiteral("tools/git-2.39.2.windows.1/用户保留.txt"));
    writeFile(keep, "preserve\n");
    const QJsonObject ensure = cj::bootstrap::invoke(
        QStringLiteral("bootstrap.tools.ensureGit"),
        QJsonObject{{QStringLiteral("root"), unknownRoot}});
    CHECK(!ensure.value(QStringLiteral("ok")).toBool());
    CHECK(ensure.value(QStringLiteral("code")).toString()
          == QStringLiteral("unknown_directory"));
    CHECK(readFile(keep) == QByteArray("preserve\n"));
}

void testOfficialMinGitArchive()
{
    const QString archive = qEnvironmentVariable("CJ_PACKAGES_TEST_MINGIT_ARCHIVE");
    if (archive.isEmpty()) return;
    QTemporaryDir temporary(QDir::currentPath() + QStringLiteral("/.bootstrap-test-XXXXXX"));
    CHECK(temporary.isValid());
    const QString downloads = QDir(temporary.path()).filePath(QStringLiteral("tools/downloads"));
    CHECK(QDir().mkpath(downloads));
    const QString cache = QDir(downloads).filePath(QStringLiteral("mingit-2.39.2-64-bit.zip"));
    if (!QFile::copy(archive, cache)) {
        CHECK(false);
        return;
    }
    const QJsonObject request{{QStringLiteral("root"), temporary.path()}};
    const auto installed = cj::bootstrap::invoke(QStringLiteral("bootstrap.tools.ensureGit"), request);
    CHECK(installed.value(QStringLiteral("ok")).toBool());
    const QString executable = QDir(temporary.path()).filePath(
        QStringLiteral("tools/git-2.39.2.windows.1/cmd/git.exe"));
    CHECK(installed.value(QStringLiteral("git")).toObject().value(QStringLiteral("path")).toString()
          == executable);
    CHECK(QFileInfo(executable).isFile());
    const auto reused = cj::bootstrap::invoke(QStringLiteral("bootstrap.tools.ensureGit"), request);
    CHECK(reused == installed);
}

void testReparseRemovalStaysInsideFixture()
{
    QTemporaryDir temporary(QDir::currentPath() + QStringLiteral("/.bootstrap-test-XXXXXX"));
    CHECK(temporary.isValid());
    const QString outside = QDir(temporary.path()).filePath(QStringLiteral("外部 目录"));
    const QString keep = QDir(outside).filePath(QStringLiteral("keep.txt"));
    writeFile(keep, "external\n");
    const QString holder = QDir(temporary.path()).filePath(QStringLiteral("容器"));
    const QString junction = QDir(holder).filePath(QStringLiteral("链接"));
    CHECK(QDir().mkpath(holder));

    QProcess process;
    process.setProgram(QStringLiteral("cmd.exe"));
    process.setArguments({QStringLiteral("/d"), QStringLiteral("/c"),
        QStringLiteral("mklink"), QStringLiteral("/J"),
        QDir::toNativeSeparators(junction), QDir::toNativeSeparators(outside)});
    process.start();
    if (!process.waitForStarted(10'000) || !process.waitForFinished(30'000)
        || process.exitCode() != 0) {
        std::cerr << "SKIP reparse removal: junction creation is unavailable\n";
        return;
    }
    CHECK(cj::bootstrap::detail::pathExistsNoFollow(junction));
    CHECK(cj::bootstrap::detail::isReparsePoint(junction));
    const QString targetThroughJunction =
        QDir(junction).filePath(QStringLiteral("环境 不进入"));
    const QJsonObject blocked = cj::bootstrap::invoke(
        QStringLiteral("bootstrap.environment.create"),
        QJsonObject{
            {QStringLiteral("TargetRoot"), targetThroughJunction},
            {QStringLiteral("ProfileId"), QStringLiteral("reparse-profile")},
            {QStringLiteral("Repository"), QStringLiteral("https://example.invalid/x.git")},
        });
    CHECK(!blocked.value(QStringLiteral("ok")).toBool());
    CHECK(blocked.value(QStringLiteral("code")).toString()
          == QStringLiteral("reparse_path"));
    CHECK(readFile(keep) == QByteArray("external\n"));
    CHECK(!QFileInfo::exists(targetThroughJunction));

    CHECK(cj::bootstrap::detail::removeTreeNoFollow(holder));
    CHECK(!cj::bootstrap::detail::pathExistsNoFollow(junction));
    CHECK(readFile(keep) == QByteArray("external\n"));
}

void testFirstInstallDriveSafety()
{
    QTemporaryDir temporary(QDir::currentPath() + QStringLiteral("/.bootstrap-test-XXXXXX"));
    CHECK(temporary.isValid());
    if (!QDir::tempPath().startsWith(QStringLiteral("C:"), Qt::CaseInsensitive)) {
        std::cerr << "SKIP C-drive guard: system temp is not on C:\n";
        return;
    }
    const QString target = QDir(QDir::tempPath()).filePath(
        QStringLiteral("cj-bootstrap-c-drive-")
        + QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QJsonObject blocked = cj::bootstrap::invoke(
        QStringLiteral("bootstrap.environment.create"),
        QJsonObject{
            {QStringLiteral("TargetRoot"), target},
            {QStringLiteral("ProfileId"), QStringLiteral("c-drive-profile")},
            {QStringLiteral("Repository"), QStringLiteral("https://example.invalid/x.git")},
        });
    CHECK(!blocked.value(QStringLiteral("ok")).toBool());
    CHECK(blocked.value(QStringLiteral("code")).toString()
          == QStringLiteral("unsafe_install_drive"));
    CHECK(!QFileInfo::exists(target));
}

void testEnvironmentCreateAndRollback()
{
    QTemporaryDir temporary(QDir::currentPath() + QStringLiteral("/.bootstrap-test-XXXXXX"));
    CHECK(temporary.isValid());
    const QString root = QDir(temporary.path()).filePath(QStringLiteral("首装 验收"));
    std::cout << "  makeRepository" << std::endl;
    const RepositoryFixture repository = makeRepository(root);
    const QString python = systemPython();
    const QString git = systemGit();
    if (python.isEmpty() || git.isEmpty()) {
        std::cerr << "SKIP environment create: python or git is unavailable\n";
        return;
    }
    const QString settings = QDir(root).filePath(QStringLiteral("配置 目录/settings.json"));
    CHECK(QDir().mkpath(QFileInfo(settings).absolutePath()));
    const QString target = QDir(root).filePath(QStringLiteral("环境 一"));
    std::cout << "  create one" << std::endl;
    const QJsonObject created = cj::bootstrap::invoke(
        QStringLiteral("bootstrap.environment.create"),
        QJsonObject{
            {QStringLiteral("TargetRoot"), target},
            {QStringLiteral("ProfileId"), QStringLiteral("fixture-profile")},
            {QStringLiteral("Name"), QStringLiteral("首装 环境")},
            {QStringLiteral("SeedPython"), python},
            {QStringLiteral("GitPath"), git},
            {QStringLiteral("Repository"), repository.path},
            {QStringLiteral("revision"), repository.commit},
            {QStringLiteral("enforceFirstInstall"), false},
            {QStringLiteral("SettingsPath"), settings},
            {QStringLiteral("installRequirements"), true},
            {QStringLiteral("noIndex"), true},
            {QStringLiteral("torch"), false},
            {QStringLiteral("healthTimeoutMs"), 30'000},
            {QStringLiteral("timeoutMs"), 180'000},
        },
        [](const QJsonObject& event) {
            std::cerr << "PROGRESS "
                      << event.value(QStringLiteral("stage")).toString().toStdString()
                      << ' ' << event.value(QStringLiteral("message")).toString().toStdString()
                      << std::endl;
        },
        {},
        [](const QString& line) {
            std::cerr << "LOG " << line.toStdString() << std::endl;
        });
    std::cout << "  create one returned" << std::endl;
    CHECK(created.value(QStringLiteral("ok")).toBool());
    const QJsonObject profile = created.value(QStringLiteral("profile")).toObject();
    const QString venvPython = profile.value(QStringLiteral("PythonPath")).toString();
    CHECK(QFileInfo(venvPython).isFile());
    CHECK(venvPython.contains(QStringLiteral(".venv/Scripts/python.exe"),
        Qt::CaseInsensitive));
    CHECK(QFileInfo(QDir(target).filePath(QStringLiteral("ComfyUI/main.py"))).isFile());
    CHECK(QFileInfo(QDir(target).filePath(QStringLiteral("ComfyUI/.git"))).isDir());
    CHECK(QFileInfo(QDir(target).filePath(QStringLiteral("tools/downloads"))).isDir());
    CHECK(QFileInfo(QDir(target).filePath(QStringLiteral("data/logs"))).isDir());
    CHECK(QFileInfo(QDir(target).filePath(QStringLiteral("tools/temp"))).isDir());
    CHECK(QFileInfo(QDir(target).filePath(QStringLiteral("tools"))).isDir());
    CHECK(QFileInfo(QDir(target).filePath(
        QStringLiteral(".venv/.cj-packages-ownership"))).isFile());
    const QString token = created.value(QStringLiteral("ownershipToken")).toString();
    CHECK(!token.isEmpty());
    const QJsonObject workflowResult =
        created.value(QStringLiteral("workflowResult")).toObject();
    const QJsonObject workflowOwnership =
        workflowResult.value(QStringLiteral("Ownership")).toObject();
    CHECK(workflowOwnership
              .value(QStringLiteral("token")).toString()
          == token);
    const QJsonObject kernel = workflowResult.value(QStringLiteral("Kernel")).toObject();
    CHECK(kernel.value(QStringLiteral("commit")).toString() == repository.commit);
    CHECK(kernel.value(QStringLiteral("head")).toString() == repository.commit);
    CHECK(workflowResult.value(QStringLiteral("Health")).toObject()
              .value(QStringLiteral("ok")).toBool());
    writeFile(QDir(target).filePath(QStringLiteral("用户后来新增.txt")),
        "must survive rollback\n");

    const QString rollbackTarget = QDir(root).filePath(QStringLiteral("环境 二"));
    bool userFileWritten = false;
    std::cout << "  create duplicate for rollback" << std::endl;
    const QJsonObject duplicate = cj::bootstrap::invoke(
        QStringLiteral("bootstrap.environment.create"),
        QJsonObject{
            {QStringLiteral("TargetRoot"), rollbackTarget},
            {QStringLiteral("ProfileId"), QStringLiteral("fixture-profile")},
            {QStringLiteral("SeedPython"), python},
            {QStringLiteral("GitPath"), git},
            {QStringLiteral("Repository"), repository.path},
            {QStringLiteral("revision"), repository.commit},
            {QStringLiteral("enforceFirstInstall"), false},
            {QStringLiteral("SettingsPath"), settings},
            {QStringLiteral("installRequirements"), true},
            {QStringLiteral("noIndex"), true},
            {QStringLiteral("torch"), false},
            {QStringLiteral("healthTimeoutMs"), 30'000},
            {QStringLiteral("timeoutMs"), 180'000},
        },
        [&](const QJsonObject& event) {
            if (!userFileWritten
                && event.value(QStringLiteral("stage")).toString()
                    == QStringLiteral("venv")) {
                writeFile(QDir(rollbackTarget).filePath(QStringLiteral("用户后来新增.txt")),
                    "rollback preserves user data\n");
                userFileWritten = true;
            }
        });
    std::cout << "  duplicate returned" << std::endl;
    CHECK(!duplicate.value(QStringLiteral("ok")).toBool());
    CHECK(duplicate.value(QStringLiteral("code")).toString()
          == QStringLiteral("duplicate_profile_id"));
    CHECK(duplicate.value(QStringLiteral("rollbackAttempted")).toBool());
    CHECK(!duplicate.value(QStringLiteral("rollbackFailed")).toBool());
    CHECK(duplicate.value(QStringLiteral("rollbackResult")).toObject()
              .value(QStringLiteral("ok")).toBool());
    CHECK(duplicate.value(QStringLiteral("rollbackResult")).toObject()
              .value(QStringLiteral("preserved")).toArray().contains(
                  QDir(rollbackTarget).filePath(QStringLiteral("ComfyUI"))));
    CHECK(!QFileInfo(QDir(rollbackTarget).filePath(QStringLiteral(".venv"))).exists());
    CHECK(QFileInfo(QDir(rollbackTarget).filePath(QStringLiteral("ComfyUI/main.py"))).isFile());
    CHECK(readFile(QDir(rollbackTarget).filePath(QStringLiteral("用户后来新增.txt")))
          == QByteArray("rollback preserves user data\n"));
    CHECK(readFile(QDir(target).filePath(QStringLiteral("用户后来新增.txt")))
          == QByteArray("must survive rollback\n"));
    CHECK(QFileInfo(venvPython).isFile());

    const RepositoryFixture failing =
        makeRepository(QDir(root).filePath(QStringLiteral("坏 仓库")), false);
    const QString failingTarget = QDir(root).filePath(QStringLiteral("环境 坏"));
    const QJsonObject unhealthy = cj::bootstrap::invoke(
        QStringLiteral("bootstrap.environment.create"),
        QJsonObject{
            {QStringLiteral("TargetRoot"), failingTarget},
            {QStringLiteral("ProfileId"), QStringLiteral("failing-profile")},
            {QStringLiteral("SeedPython"), python},
            {QStringLiteral("GitPath"), git},
            {QStringLiteral("Repository"), failing.path},
            {QStringLiteral("revision"), failing.commit},
            {QStringLiteral("enforceFirstInstall"), false},
            {QStringLiteral("SettingsPath"), settings},
            {QStringLiteral("installRequirements"), true},
            {QStringLiteral("noIndex"), true},
            {QStringLiteral("torch"), false},
            {QStringLiteral("healthTimeoutMs"), 15'000},
            {QStringLiteral("timeoutMs"), 180'000},
        });
    CHECK(!unhealthy.value(QStringLiteral("ok")).toBool());
    CHECK(unhealthy.value(QStringLiteral("code")).toString()
          == QStringLiteral("health_check_failed"));
    CHECK(unhealthy.value(QStringLiteral("rollbackAttempted")).toBool());
    CHECK(!unhealthy.value(QStringLiteral("rollbackFailed")).toBool());
    CHECK(!QFileInfo(QDir(failingTarget).filePath(QStringLiteral(".venv"))).exists());
    CHECK(QFileInfo(QDir(failingTarget).filePath(
        QStringLiteral("ComfyUI/main.py"))).isFile());
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    std::cout << "BEGIN catalog" << std::endl;
    testCatalogAndDetection();
    std::cout << "BEGIN cache" << std::endl;
    testCacheIntegrityAndUnknownTarget();
    testOfficialMinGitArchive();
    std::cout << "BEGIN reparse" << std::endl;
    testReparseRemovalStaysInsideFixture();
    std::cout << "BEGIN drive safety" << std::endl;
    testFirstInstallDriveSafety();
    std::cout << "BEGIN environment" << std::endl;
    testEnvironmentCreateAndRollback();
    cj::bootstrap::clearEnvironmentExecutor();
    return g_failures == 0 ? 0 : 1;
}
