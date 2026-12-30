#include "cj/core/environment.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cstdlib>
#include <iostream>

namespace {

QString g_root;
int g_failures = 0;

void check(bool condition, const char* expression, int line)
{
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL line " << line << ": " << expression << '\n';
}

#define CHECK(value) check((value), #value, __LINE__)

QString pathOf(const QString& relative)
{
    return QDir(g_root).filePath(relative);
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QJsonObject readObject(const QString& path)
{
    return QJsonDocument::fromJson(readFile(path)).object();
}

void makeComfy(const QString& root, const QString& pythonDirectory = QStringLiteral("python"))
{
    CHECK(writeFile(QDir(root).filePath(QStringLiteral("ComfyUI/main.py")), "print('fixture')\n"));
    CHECK(writeFile(QDir(root).filePath(pythonDirectory + QStringLiteral("/python.exe")),
                    "fixture-python"));
    CHECK(writeFile(QDir(root).filePath(QStringLiteral("git/cmd/git.exe")), "fixture-git"));
}

QJsonObject jsonRequest(const QString& operation, QJsonObject fields)
{
    fields.insert(QStringLiteral("op"), operation);
    return fields;
}

void testDetectAndImport()
{
    const QString envRoot = pathOf(QStringLiteral("中文 空格/绘世整合包"));
    makeComfy(envRoot, QStringLiteral("python_embeded"));
    CHECK(writeFile(
        QDir(envRoot).filePath(QStringLiteral(".launcher/preference.json")),
        R"({"args":{"server_name":"0.0.0.0","port":8765,"lowvram":true,"cpu":true,"force_fp32":true,"disable_xformers":true,"disable_all_custom_nodes":true,"disable_cuda_malloc":true,"preview_method":"taesd","unknown_kept":true},"patch":"missing"})"));

    const QJsonObject detect = cj::environment::invoke(
        QStringLiteral("environment.detect"),
        QJsonObject{{QStringLiteral("Path"), envRoot}});
    CHECK(detect.value(QStringLiteral("ok")).toBool());
    CHECK(detect.value(QStringLiteral("readOnly")).toBool());
    CHECK(detect.value(QStringLiteral("kind")).toString() == QStringLiteral("drawthing"));
    const QJsonObject profile = detect.value(QStringLiteral("profile")).toObject();
    CHECK(profile.value(QStringLiteral("RootPath")).toString() == QDir(envRoot).absolutePath());
    CHECK(profile.value(QStringLiteral("ComfyPath")).toString()
          == QDir(envRoot).filePath(QStringLiteral("ComfyUI")));
    CHECK(profile.value(QStringLiteral("PythonPath")).toString()
          == QDir(envRoot).filePath(QStringLiteral("python_embeded/python.exe")));
    CHECK(!QFileInfo::exists(QDir(envRoot).filePath(QStringLiteral("settings.json"))));

    const QJsonObject imported = cj::environment::invoke(
        QStringLiteral("environment.import"),
        QJsonObject{{QStringLiteral("Path"), envRoot}});
    if (!imported.value(QStringLiteral("ok")).toBool()) {
        std::cerr << QJsonDocument(imported).toJson(QJsonDocument::Compact).constData() << '\n';
    }
    CHECK(imported.value(QStringLiteral("ok")).toBool());
    CHECK(imported.value(QStringLiteral("sourceModified")).toBool() == false);
    CHECK(imported.value(QStringLiteral("persisted")).toBool() == false);
    const QJsonObject launch =
        imported.value(QStringLiteral("profile")).toObject().value(QStringLiteral("Launch")).toObject();
    CHECK(launch.value(QStringLiteral("Host")).toString() == QStringLiteral("0.0.0.0"));
    CHECK(launch.value(QStringLiteral("Port")).toInt() == 8765);
    CHECK(launch.value(QStringLiteral("VramMode")).toString() == QStringLiteral("lowvram"));
    CHECK(launch.value(QStringLiteral("Device")).toString() == QStringLiteral("cpu"));
    CHECK(launch.value(QStringLiteral("Precision")).toString() == QStringLiteral("fp32"));
    CHECK(launch.value(QStringLiteral("Attention")).toString()
          == QStringLiteral("disable-xformers"));
    CHECK(launch.value(QStringLiteral("PreviewMethod")).toString() == QStringLiteral("taesd"));
}

void testFirstSaveAndSettingsCompatibility()
{
    const QString firstEnv = pathOf(QStringLiteral("新环境/首次保存/绘世"));
    makeComfy(firstEnv, QStringLiteral("python_embeded"));
    CHECK(writeFile(
        QDir(firstEnv).filePath(QStringLiteral(".launcher/preference.json")),
        R"({"args":{"port":9001,"highvram":true}})"));
    const QString newSettings = pathOf(QStringLiteral("新配置目录/深一层/settings.json"));
    CHECK(!QFileInfo::exists(QFileInfo(newSettings).absolutePath()));
    const QJsonObject firstImport = cj::environment::invoke(
        QStringLiteral("environment.import"),
        QJsonObject{{QStringLiteral("Path"), firstEnv},
                    {QStringLiteral("SettingsPath"), newSettings}});
    CHECK(firstImport.value(QStringLiteral("ok")).toBool());
    CHECK(firstImport.value(QStringLiteral("persisted")).toBool());
    CHECK(QFileInfo(newSettings).isFile());
    CHECK(!QFileInfo::exists(newSettings + QStringLiteral(".bak")));

    const QString secondEnv = pathOf(QStringLiteral("第二环境 中文"));
    makeComfy(secondEnv);
    CHECK(writeFile(
        QDir(secondEnv).filePath(QStringLiteral(".launcher/preference.json")),
        R"({"args":{"port":9001}})"));
    const QJsonObject secondImport = cj::environment::invoke(
        QStringLiteral("environment.import"),
        QJsonObject{{QStringLiteral("Path"), secondEnv},
                    {QStringLiteral("SettingsPath"), newSettings}});
    CHECK(secondImport.value(QStringLiteral("ok")).toBool());
    CHECK(secondImport.value(QStringLiteral("portAdjusted")).toBool());
    const QJsonObject secondLaunch = secondImport.value(QStringLiteral("profile"))
                                         .toObject()
                                         .value(QStringLiteral("Launch"))
                                         .toObject();
    CHECK(secondLaunch.value(QStringLiteral("Port")).toInt() != 9001);
    CHECK(QFileInfo(newSettings + QStringLiteral(".bak")).isFile());

    QJsonObject raw = readObject(newSettings);
    raw.insert(QStringLiteral("Ai"),
               QJsonObject{{QStringLiteral("Configs"),
                            QJsonArray{QJsonObject{{QStringLiteral("ApiKey"),
                                                    QStringLiteral("sk-never-snapshot")}}}}});
    raw.insert(QStringLiteral("UnknownModule"),
               QJsonObject{{QStringLiteral("BusinessSecret"), QStringLiteral("business-secret")}});
    raw.insert(QStringLiteral("lowerUnknown"), true);
    CHECK(writeFile(newSettings,
                    QJsonDocument(raw).toJson(QJsonDocument::Indented)));

    const QString secondId = secondImport.value(QStringLiteral("profile"))
                                 .toObject()
                                 .value(QStringLiteral("Id"))
                                 .toString();
    const QJsonObject edit = cj::environment::invoke(
        QStringLiteral("environment.edit"),
        QJsonObject{{QStringLiteral("SettingsPath"), newSettings},
                    {QStringLiteral("ProfileId"), secondId},
                    {QStringLiteral("Profile"),
                     QJsonObject{{QStringLiteral("name"), QStringLiteral("编辑后的 环境")},
                                 {QStringLiteral("CustomNative"), QStringLiteral("保留值")}}}});
    CHECK(edit.value(QStringLiteral("ok")).toBool());
    CHECK(edit.value(QStringLiteral("profile")).toObject().value(QStringLiteral("Name")).toString()
          == QStringLiteral("编辑后的 环境"));
    CHECK(edit.value(QStringLiteral("profile")).toObject().value(QStringLiteral("CustomNative")).toString()
          == QStringLiteral("保留值"));
    QJsonObject afterEdit = readObject(newSettings);
    CHECK(afterEdit.value(QStringLiteral("Ai")).toObject()
              .value(QStringLiteral("Configs")).toArray().at(0).toObject()
              .value(QStringLiteral("ApiKey")).toString()
          == QStringLiteral("sk-never-snapshot"));
    CHECK(afterEdit.value(QStringLiteral("UnknownModule")).toObject()
              .value(QStringLiteral("BusinessSecret")).toString()
          == QStringLiteral("business-secret"));
    CHECK(afterEdit.value(QStringLiteral("lowerUnknown")).toBool());

    const QJsonObject conflictEdit = cj::environment::invoke(
        QStringLiteral("environment.edit"),
        QJsonObject{
            {QStringLiteral("SettingsPath"), newSettings},
            {QStringLiteral("ProfileId"), secondId},
            {QStringLiteral("Profile"),
             QJsonObject{{QStringLiteral("Launch"), QJsonObject{{QStringLiteral("Port"), 9001}}}}},
        });
    CHECK(!conflictEdit.value(QStringLiteral("ok")).toBool());
    CHECK(conflictEdit.value(QStringLiteral("code")).toString()
          == QStringLiteral("environment_port_conflict"));

    const QByteArray beforeFailure = readFile(newSettings);
    CHECK(QDir().mkpath(newSettings + QStringLiteral(".bak.tmp-dir")));
    // The regular .bak target is temporarily replaced by a directory so backup creation fails.
    CHECK(QFile::remove(newSettings + QStringLiteral(".bak")));
    CHECK(QDir().mkdir(newSettings + QStringLiteral(".bak")));
    const QJsonObject failingEdit = cj::environment::invoke(
        QStringLiteral("environment.edit"),
        QJsonObject{{QStringLiteral("SettingsPath"), newSettings},
                    {QStringLiteral("ProfileId"), secondId},
                    {QStringLiteral("Profile"),
                     QJsonObject{{QStringLiteral("Name"), QStringLiteral("不应落盘")}}}});
    CHECK(!failingEdit.value(QStringLiteral("ok")).toBool());
    CHECK(failingEdit.value(QStringLiteral("code")).toString()
          == QStringLiteral("backup_failed"));
    CHECK(readFile(newSettings) == beforeFailure);
}

void testPortSwitchAndWorkflow()
{
    const QString settings = pathOf(QStringLiteral("workflow/settings.json"));
    const QString root = pathOf(QStringLiteral("workflow/new-env-中文"));
    CHECK(writeFile(settings,
                    R"({"schemaVersion":1,"profiles":[],"activeProfileId":null,"Preserved":{"x":7}})"));
    cj::environment::clearWorkflowExecutor();
    const QJsonObject createRequest{
        {QStringLiteral("TargetRoot"), root},
        {QStringLiteral("Name"), QStringLiteral("工作流环境")},
        {QStringLiteral("SeedPython"), pathOf(QStringLiteral("seed/python.exe"))},
        {QStringLiteral("Repository"), QStringLiteral("https://example.invalid/ComfyUI.git")},
        {QStringLiteral("SettingsPath"), settings},
        {QStringLiteral("LauncherRoot"), pathOf(QStringLiteral("managed"))},
    };
    const QJsonObject missingExecutor = cj::environment::invoke(
        QStringLiteral("environment.create"), createRequest);
    CHECK(!missingExecutor.value(QStringLiteral("ok")).toBool());
    CHECK(missingExecutor.value(QStringLiteral("code")).toString()
          == QStringLiteral("workflow_executor_missing"));
    CHECK(missingExecutor.value(QStringLiteral("plan")).isObject());
    CHECK(!QFileInfo::exists(root));

    QString observedAction;
    QString observedToken;
    QString observedWorkflow;
    QJsonObject observedRequest;
    cj::environment::setWorkflowExecutor(
        [&](const cj::environment::WorkflowContext& context) -> QJsonObject {
            observedAction = context.action;
            observedToken = context.ownershipToken;
            observedWorkflow = context.workflowId;
            observedRequest = context.request;
            return QJsonObject{{QStringLiteral("ok"), true},
                               {QStringLiteral("installed"), true}};
        });
    const QJsonObject created =
        cj::environment::invoke(QStringLiteral("environment.create"), createRequest);
    CHECK(created.value(QStringLiteral("ok")).toBool());
    CHECK(observedAction == QStringLiteral("environment.create"));
    CHECK(!observedToken.isEmpty());
    CHECK(observedWorkflow == created.value(QStringLiteral("workflowId")).toString());
    CHECK(observedRequest.value(QStringLiteral("plan")).isObject());
    const QString profileId = created.value(QStringLiteral("profile")).toObject()
                                  .value(QStringLiteral("Id")).toString();
    CHECK(!profileId.isEmpty());
    CHECK(created.value(QStringLiteral("backupWritten")).toBool());
    CHECK(created.value(QStringLiteral("profile")).toObject()
              .value(QStringLiteral("InstanceRoot")).toString().contains(profileId));
    const QJsonObject raw = readObject(settings);
    CHECK(raw.value(QStringLiteral("Preserved")).toObject().value(QStringLiteral("x")).toInt() == 7);
    CHECK(raw.value(QStringLiteral("activeProfileId")).toString() == profileId);

    cj::environment::setWorkflowExecutor(
        [](const cj::environment::WorkflowContext& context) -> QJsonObject {
            if (context.action == QStringLiteral("environment.rollback")) {
                return QJsonObject{{QStringLiteral("ok"), true},
                                   {QStringLiteral("removed"), QJsonArray{}}};
            }
            return QJsonObject{
                {QStringLiteral("ok"), false},
                {QStringLiteral("code"), QStringLiteral("package_failed")},
                {QStringLiteral("message"), QStringLiteral("fixture failure")},
                {QStringLiteral("Rollback"),
                 QJsonObject{{QStringLiteral("Owned"), true},
                             {QStringLiteral("Token"), context.ownershipToken}}},
            };
        });
    const QJsonObject failed = cj::environment::invoke(
        QStringLiteral("environment.create"),
        QJsonObject{{QStringLiteral("TargetRoot"), pathOf(QStringLiteral("workflow/failed"))},
                    {QStringLiteral("Repository"), QStringLiteral("https://example.invalid/fail.git")}});
    CHECK(!failed.value(QStringLiteral("ok")).toBool());
    CHECK(failed.value(QStringLiteral("rollback")).toObject()
              .value(QStringLiteral("owned")).toBool());
    CHECK(!QFileInfo::exists(pathOf(QStringLiteral("workflow/failed"))));
    cj::environment::clearWorkflowExecutor();

    const QJsonObject switched = cj::environment::invoke(
        QStringLiteral("environment.switch"),
        QJsonObject{{QStringLiteral("SettingsPath"), settings},
                    {QStringLiteral("ProfileId"), profileId}});
    CHECK(switched.value(QStringLiteral("ok")).toBool());
    CHECK(switched.value(QStringLiteral("activeProfileId")).toString() == profileId);
    const QJsonObject listed = cj::environment::invoke(
        QStringLiteral("environment.list"),
        QJsonObject{{QStringLiteral("SettingsPath"), settings}});
    CHECK(listed.value(QStringLiteral("portsUnique")).toBool());
    CHECK(!listed.value(QStringLiteral("settingsExists")).toBool() == false);
}

void testCreatePersistenceConflictsRollbackOnlyOwnedFiles()
{
    const QString settings = pathOf(QStringLiteral("create-conflicts/settings.json"));
    const QString existingTarget = pathOf(QStringLiteral("create-conflicts/existing"));
    const QJsonObject existingProfile{
        {QStringLiteral("Id"), QStringLiteral("duplicate-id")},
        {QStringLiteral("Name"), QStringLiteral("已存在")},
        {QStringLiteral("RootPath"), existingTarget},
        {QStringLiteral("ComfyPath"), QDir(existingTarget).filePath(QStringLiteral("ComfyUI"))},
        {QStringLiteral("PythonPath"), QDir(existingTarget).filePath(QStringLiteral("python.exe"))},
        {QStringLiteral("GitPath"), QStringLiteral("git")},
        {QStringLiteral("Launch"), QJsonObject{{QStringLiteral("Port"), 8188}}},
    };
    CHECK(writeFile(settings,
                    QJsonDocument(QJsonObject{
                                      {QStringLiteral("SchemaVersion"), 1},
                                      {QStringLiteral("Profiles"), QJsonArray{existingProfile}},
                                      {QStringLiteral("ActiveProfileId"),
                                       QStringLiteral("duplicate-id")},
                                      {QStringLiteral("UnknownUserBusiness"),
                                       QStringLiteral("retain")},
                                  })
                        .toJson(QJsonDocument::Indented)));
    const QByteArray originalSettings = readFile(settings);

    int createCalls = 0;
    int rollbackCalls = 0;
    QString lastRollbackReason;
    cj::environment::setWorkflowExecutor(
        [&](const cj::environment::WorkflowContext& context) -> QJsonObject {
            const QJsonObject planProfile =
                context.request.value(QStringLiteral("plan")).toObject();
            const QString target =
                planProfile.value(QStringLiteral("RootPath")).toString();
            if (context.action == QStringLiteral("environment.rollback")) {
                ++rollbackCalls;
                lastRollbackReason =
                    context.request.value(QStringLiteral("reason")).toString();
                QFile owned(QDir(target).filePath(QStringLiteral("executor-owned.tmp")));
                if (owned.exists()) owned.remove();
                return QJsonObject{{QStringLiteral("ok"), true},
                                   {QStringLiteral("removed"),
                                    QJsonArray{QStringLiteral("executor-owned.tmp")}},
                                   {QStringLiteral("owned"), true}};
            }
            ++createCalls;
            CHECK(QDir().mkpath(target));
            CHECK(writeFile(QDir(target).filePath(QStringLiteral("executor-owned.tmp")),
                            "owned"));
            CHECK(writeFile(QDir(target).filePath(QStringLiteral("用户后来新增.txt")),
                            "must survive rollback"));
            return QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("Rollback"),
                 QJsonObject{{QStringLiteral("Owned"), true},
                             {QStringLiteral("Token"), context.ownershipToken}}},
            };
        });
    const QString targetDuplicateId = pathOf(QStringLiteral("create-conflicts/id-target"));
    const QJsonObject duplicateId = cj::environment::invoke(
        QStringLiteral("environment.create"),
        QJsonObject{
            {QStringLiteral("TargetRoot"), targetDuplicateId},
            {QStringLiteral("ProfileId"), QStringLiteral("duplicate-id")},
            {QStringLiteral("SettingsPath"), settings},
            {QStringLiteral("Repository"), QStringLiteral("https://example.invalid/id.git")},
        });
    CHECK(!duplicateId.value(QStringLiteral("ok")).toBool());
    CHECK(duplicateId.value(QStringLiteral("code")).toString()
          == QStringLiteral("duplicate_profile_id"));
    CHECK(duplicateId.value(QStringLiteral("workflowId")).toString().startsWith(
        QStringLiteral("env-create-")));
    CHECK(!duplicateId.value(QStringLiteral("ownershipToken")).toString().isEmpty());
    CHECK(duplicateId.value(QStringLiteral("rollbackAttempted")).toBool());
    CHECK(duplicateId.value(QStringLiteral("rollbackFailed")).toBool() == false);
    CHECK(duplicateId.value(QStringLiteral("rollbackResult")).toObject()
              .value(QStringLiteral("ok")).toBool());
    CHECK(rollbackCalls == 1);
    CHECK(lastRollbackReason.contains(QStringLiteral("duplicate_profile_id")));
    CHECK(QFileInfo(QDir(targetDuplicateId).filePath(QStringLiteral("executor-owned.tmp")))
              .exists() == false);
    CHECK(readFile(QDir(targetDuplicateId).filePath(QStringLiteral("用户后来新增.txt")))
          == QByteArrayLiteral("must survive rollback"));
    CHECK(readFile(settings) == originalSettings);

    const QString targetSamePath = pathOf(QStringLiteral("create-conflicts/path-target"));
    const QString alreadyRegisteredComfy =
        QDir(targetSamePath).filePath(QStringLiteral("ComfyUI"));
    QJsonObject secondExisting = existingProfile;
    secondExisting.insert(QStringLiteral("Id"), QStringLiteral("path-owner"));
    secondExisting.insert(QStringLiteral("RootPath"), targetSamePath);
    secondExisting.insert(QStringLiteral("ComfyPath"), alreadyRegisteredComfy);
    QJsonObject settingsDoc = readObject(settings);
    QJsonArray profiles = settingsDoc.value(QStringLiteral("Profiles")).toArray();
    profiles.append(secondExisting);
    settingsDoc.insert(QStringLiteral("Profiles"), profiles);
    CHECK(writeFile(settings, QJsonDocument(settingsDoc).toJson(QJsonDocument::Indented)));
    const QByteArray settingsBeforePathConflict = readFile(settings);

    const QJsonObject pathConflict = cj::environment::invoke(
        QStringLiteral("environment.create"),
        QJsonObject{
            {QStringLiteral("TargetRoot"), targetSamePath},
            {QStringLiteral("ProfileId"), QStringLiteral("new-path-id")},
            {QStringLiteral("SettingsPath"), settings},
            {QStringLiteral("Repository"), QStringLiteral("https://example.invalid/path.git")},
        });
    CHECK(!pathConflict.value(QStringLiteral("ok")).toBool());
    CHECK(pathConflict.value(QStringLiteral("code")).toString()
          == QStringLiteral("profile_identity_conflict"));
    CHECK(pathConflict.value(QStringLiteral("rollbackAttempted")).toBool());
    CHECK(pathConflict.value(QStringLiteral("rollbackFailed")).toBool() == false);
    CHECK(rollbackCalls == 2);
    CHECK(readFile(settings) == settingsBeforePathConflict);
    CHECK(readFile(QDir(targetSamePath).filePath(QStringLiteral("用户后来新增.txt")))
          == QByteArrayLiteral("must survive rollback"));
    CHECK(createCalls == 2);
    cj::environment::clearWorkflowExecutor();

    const QString rollbackFailureSettings =
        pathOf(QStringLiteral("create-conflicts/rollback-failure.json"));
    CHECK(writeFile(rollbackFailureSettings,
                    R"({"SchemaVersion":1,"Profiles":[],"ActiveProfileId":null})"));
    cj::environment::setWorkflowExecutor(
        [](const cj::environment::WorkflowContext& context) -> QJsonObject {
            if (context.action == QStringLiteral("environment.rollback")) {
                return QJsonObject{
                    {QStringLiteral("ok"), false},
                    {QStringLiteral("code"), QStringLiteral("rollback_locked")},
                    {QStringLiteral("message"), QStringLiteral("file still in use")},
                };
            }
            return QJsonObject{
                {QStringLiteral("ok"), false},
                {QStringLiteral("code"), QStringLiteral("install_failed")},
                {QStringLiteral("message"), QStringLiteral("install failed")},
                {QStringLiteral("Rollback"),
                 QJsonObject{{QStringLiteral("Owned"), true},
                             {QStringLiteral("Token"), context.ownershipToken}}},
            };
        });
    const QJsonObject rollbackFailure = cj::environment::invoke(
        QStringLiteral("environment.create"),
        QJsonObject{{QStringLiteral("TargetRoot"), pathOf(QStringLiteral("create-conflicts/rb"))},
                    {QStringLiteral("Repository"), QStringLiteral("https://example.invalid/rb.git")}});
    CHECK(!rollbackFailure.value(QStringLiteral("ok")).toBool());
    CHECK(rollbackFailure.value(QStringLiteral("rollbackAttempted")).toBool());
    CHECK(rollbackFailure.value(QStringLiteral("rollbackFailed")).toBool());
    CHECK(rollbackFailure.value(QStringLiteral("rollback")).toObject()
              .value(QStringLiteral("failureCode")).toString()
          == QStringLiteral("rollback_locked"));
    CHECK(rollbackFailure.value(QStringLiteral("rollback")).toObject()
              .value(QStringLiteral("failureMessage")).toString()
          == QStringLiteral("file still in use"));
    cj::environment::clearWorkflowExecutor();
}

void testSnapshotRestore()
{
    const QString settings = pathOf(QStringLiteral("snapshot/settings.json"));
    const QString snapshotPath = pathOf(QStringLiteral("snapshot/share/env.json"));
    const QString envA = pathOf(QStringLiteral("snapshot/环境 A 中文"));
    const QString envB = pathOf(QStringLiteral("snapshot/环境 B"));
    const QJsonObject profileA{
        {QStringLiteral("Id"), QStringLiteral("profile-a")},
        {QStringLiteral("Name"), QStringLiteral("环境 A")},
        {QStringLiteral("RootPath"), envA},
        {QStringLiteral("ComfyPath"), QDir(envA).filePath(QStringLiteral("ComfyUI"))},
        {QStringLiteral("PythonPath"), QDir(envA).filePath(QStringLiteral("python/python.exe"))},
        {QStringLiteral("GitPath"), QStringLiteral("git")},
        {QStringLiteral("Launch"),
         QJsonObject{{QStringLiteral("Port"), 8188},
                     {QStringLiteral("Host"), QStringLiteral("127.0.0.1")},
                     {QStringLiteral("ExtraArguments"),
                      QJsonArray{QStringLiteral("--use-sage-attention"),
                                 QStringLiteral("--hf-token"),
                                 QStringLiteral("secret-hf-token"),
                                 QStringLiteral("--api-key=secret-inline"),
                                 QStringLiteral("--preview-method"),
                                 QStringLiteral("taesd")}}}},
    };
    const QJsonObject raw{
        {QStringLiteral("SchemaVersion"), 1},
        {QStringLiteral("Profiles"), QJsonArray{profileA}},
        {QStringLiteral("ActiveProfileId"), QStringLiteral("profile-a")},
        {QStringLiteral("Theme"), QStringLiteral("Gold")},
        {QStringLiteral("Ai"),
         QJsonObject{{QStringLiteral("ApiKey"), QStringLiteral("sk-app-secret")}}},
        {QStringLiteral("Network"),
         QJsonObject{{QStringLiteral("ProxyAddress"),
                      QStringLiteral("http://user:proxy-pass@127.0.0.1:8080")}}},
        {QStringLiteral("UnknownBusiness"),
         QJsonObject{{QStringLiteral("Token"), QStringLiteral("business-secret")}}},
    };
    CHECK(writeFile(settings, QJsonDocument(raw).toJson(QJsonDocument::Indented)));
    const QJsonObject snapshot = cj::environment::invoke(
        QStringLiteral("environment.snapshot"),
        QJsonObject{{QStringLiteral("SettingsPath"), settings},
                    {QStringLiteral("SnapshotPath"), snapshotPath}});
    CHECK(snapshot.value(QStringLiteral("ok")).toBool());
    CHECK(snapshot.value(QStringLiteral("exported")).toBool());
    CHECK(snapshot.value(QStringLiteral("redactedArguments")).toInt() == 2);
    const QByteArray bytes = readFile(snapshotPath);
    CHECK(bytes.contains(QStringLiteral("环境 A 中文").toUtf8()));
    CHECK(!bytes.contains("sk-app-secret"));
    CHECK(!bytes.contains("proxy-pass"));
    CHECK(!bytes.contains("business-secret"));
    CHECK(!bytes.contains("secret-hf-token"));
    CHECK(!bytes.contains("secret-inline"));
    const QJsonObject snapshotDoc = QJsonDocument::fromJson(bytes).object();
    CHECK(!snapshotDoc.contains(QStringLiteral("Ai")));
    CHECK(!snapshotDoc.contains(QStringLiteral("Network")));
    CHECK(!snapshotDoc.contains(QStringLiteral("UnknownBusiness")));
    CHECK(snapshotDoc.value(QStringLiteral("secretsIncluded")).toBool() == false);

    const QString target = pathOf(QStringLiteral("snapshot/restore.json"));
    const QJsonObject unrelated{
        {QStringLiteral("Id"), QStringLiteral("profile-b")},
        {QStringLiteral("Name"), QStringLiteral("无关环境")},
        {QStringLiteral("RootPath"), envB},
        {QStringLiteral("ComfyPath"), QDir(envB).filePath(QStringLiteral("ComfyUI"))},
        {QStringLiteral("PythonPath"), QDir(envB).filePath(QStringLiteral("python/python.exe"))},
        {QStringLiteral("GitPath"), QStringLiteral("git")},
        {QStringLiteral("Launch"), QJsonObject{{QStringLiteral("Port"), 8189}}},
        {QStringLiteral("UnknownProfileField"), QStringLiteral("keep-me")},
    };
    CHECK(writeFile(target,
                    QJsonDocument(QJsonObject{
                                      {QStringLiteral("SchemaVersion"), 1},
                                      {QStringLiteral("Profiles"), QJsonArray{unrelated}},
                                      {QStringLiteral("ActiveProfileId"), QStringLiteral("profile-b")},
                                      {QStringLiteral("UnknownTop"), QStringLiteral("preserve-top")},
                                  })
                        .toJson(QJsonDocument::Indented)));
    const QJsonObject mismatch = cj::environment::invoke(
        QStringLiteral("environment.restore"),
        QJsonObject{{QStringLiteral("SettingsPath"), target},
                    {QStringLiteral("SnapshotPath"), snapshotPath},
                    {QStringLiteral("ProfileId"), QStringLiteral("profile-b")}});
    CHECK(!mismatch.value(QStringLiteral("ok")).toBool());
    CHECK(mismatch.value(QStringLiteral("code")).toString()
          == QStringLiteral("profile_mismatch"));
    CHECK(readObject(target).value(QStringLiteral("Profiles")).toArray().size() == 1);

    const QJsonObject restored = cj::environment::invoke(
        QStringLiteral("environment.restore"),
        QJsonObject{{QStringLiteral("SettingsPath"), target},
                    {QStringLiteral("SnapshotPath"), snapshotPath},
                    {QStringLiteral("ProfileId"), QStringLiteral("profile-a")}});
    CHECK(restored.value(QStringLiteral("ok")).toBool());
    CHECK(restored.value(QStringLiteral("created")).toBool());
    CHECK(QFileInfo(target + QStringLiteral(".bak")).isFile());
    const QJsonObject restoredSettings = readObject(target);
    CHECK(restoredSettings.value(QStringLiteral("Profiles")).toArray().size() == 2);
    CHECK(restoredSettings.value(QStringLiteral("UnknownTop")).toString()
          == QStringLiteral("preserve-top"));
    const QJsonObject preservedB =
        restoredSettings.value(QStringLiteral("Profiles")).toArray().at(0).toObject();
    CHECK(preservedB.value(QStringLiteral("Name")).toString() == QStringLiteral("无关环境"));
    CHECK(preservedB.value(QStringLiteral("UnknownProfileField")).toString()
          == QStringLiteral("keep-me"));

    // An existing ID with a different ComfyUI path is an unrelated profile and must not be overwritten.
    const QString colliding = pathOf(QStringLiteral("snapshot/collision.json"));
    QJsonObject collisionProfile = unrelated;
    collisionProfile.insert(QStringLiteral("Id"), QStringLiteral("profile-a"));
    collisionProfile.insert(QStringLiteral("Name"), QStringLiteral("碰撞环境"));
    CHECK(writeFile(colliding,
                    QJsonDocument(QJsonObject{
                                      {QStringLiteral("SchemaVersion"), 1},
                                      {QStringLiteral("Profiles"), QJsonArray{collisionProfile}},
                                  })
                        .toJson(QJsonDocument::Indented)));
    const QJsonObject rejected = cj::environment::invoke(
        QStringLiteral("environment.restore"),
        QJsonObject{{QStringLiteral("SettingsPath"), colliding},
                    {QStringLiteral("SnapshotPath"), snapshotPath}});
    CHECK(!rejected.value(QStringLiteral("ok")).toBool());
    CHECK(rejected.value(QStringLiteral("code")).toString()
          == QStringLiteral("profile_identity_conflict"));
    CHECK(readObject(colliding).value(QStringLiteral("Profiles")).toArray().at(0)
              .toObject().value(QStringLiteral("Name")).toString()
          == QStringLiteral("碰撞环境"));
}

void testComponentProfileTransition()
{
    const QString root = pathOf(QStringLiteral("component-transition"));
    makeComfy(root);
    const QDir layout(root);
    const QString settings = layout.filePath(QStringLiteral("settings.json"));
    const QString candidate = layout.filePath(QStringLiteral("candidate/python.exe"));
    CHECK(writeFile(candidate, "test-candidate"));
    const QString id = QStringLiteral("component-profile");
    const QJsonObject profile{
        {QStringLiteral("Id"), id}, {QStringLiteral("RootPath"), root},
        {QStringLiteral("ComfyPath"), layout.filePath(QStringLiteral("ComfyUI"))},
        {QStringLiteral("PythonPath"), layout.filePath(QStringLiteral("python/python.exe"))},
        {QStringLiteral("Launch"), QJsonObject{{QStringLiteral("Port"), 8791}}},
        {QStringLiteral("ExtensionKey"), QStringLiteral("preserved")},
    };
    const QJsonObject data{
        {QStringLiteral("ActiveProfileId"), id},
        {QStringLiteral("Profiles"), QJsonArray{profile}},
    };
    CHECK(writeFile(settings, QJsonDocument(data).toJson()));
    const QJsonObject request{{QStringLiteral("settingsPath"), settings}, {QStringLiteral("profileId"), id}};
    auto prepared = profile;
    prepared.insert(QStringLiteral("PythonPath"), candidate);
    prepared.insert(QStringLiteral("Launch"), QJsonObject{{QStringLiteral("Port"), 9999}});
    const auto cancelled = cj::environment::commitComponentProfile(request, profile, prepared, [] { return true; });
    CHECK(cancelled.value(QStringLiteral("code")).toString() == QStringLiteral("cancelled"));
    CHECK(readObject(settings) == data);

    const auto committed = cj::environment::commitComponentProfile(request, profile, prepared);
    CHECK(committed.value(QStringLiteral("ok")).toBool());
    const auto updated = readObject(settings);
    const auto active = updated.value(QStringLiteral("Profiles")).toArray().first().toObject();
    CHECK(active.value(QStringLiteral("PythonPath")).toString() == candidate);
    CHECK(active.value(QStringLiteral("Launch")) == profile.value(QStringLiteral("Launch")));
    CHECK(active.value(QStringLiteral("ExtensionKey")) == profile.value(QStringLiteral("ExtensionKey")));
    CHECK(updated.value(QStringLiteral("PreviousComponents")).toObject().value(id) == profile);
    CHECK(readObject(settings + QStringLiteral(".bak")) == data);

    const auto stale = cj::environment::commitComponentProfile(request, profile, prepared);
    CHECK(stale.value(QStringLiteral("code")).toString() == QStringLiteral("component_conflict"));
    CHECK(readObject(settings) == updated);
    const auto rollback = cj::environment::invoke(QStringLiteral("environment.component.rollback"), request);
    CHECK(rollback.value(QStringLiteral("ok")).toBool());
    CHECK(rollback.value(QStringLiteral("profile")).toObject().value(QStringLiteral("PythonPath"))
          == profile.value(QStringLiteral("PythonPath")));
    CHECK(QFileInfo(candidate).isFile());
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    const QString runtimeRoot = QString::fromUtf8(qgetenv("CJ_TEST_RUNTIME_ROOT"));
    if (runtimeRoot.isEmpty()) {
        std::cerr << "CJ_TEST_RUNTIME_ROOT is required\n";
        return 2;
    }
    QDir().mkpath(runtimeRoot);
    QTemporaryDir temporary(QDir(runtimeRoot).filePath(QStringLiteral("environment-test-XXXXXX")));
    if (!temporary.isValid()) {
        std::cerr << "unable to create isolated test directory\n";
        return 2;
    }
    g_root = temporary.path();

    const QJsonObject capabilities = cj::environment::capabilities();
    CHECK(capabilities.value(QStringLiteral("abiVersion")).toInt() == 1);
    CHECK(capabilities.value(QStringLiteral("operations")).toArray().size() >= 9);
    CHECK(cj::environment::operations().contains(QStringLiteral("environment.snapshot")));

    testDetectAndImport();
    testFirstSaveAndSettingsCompatibility();
    testPortSwitchAndWorkflow();
    testCreatePersistenceConflictsRollbackOnlyOwnedFiles();
    testSnapshotRestore();
    testComponentProfileTransition();
    if (g_failures != 0) {
        std::cerr << g_failures << " environment assertions failed\n";
        return 1;
    }
    std::cout << "environment tests passed\n";
    return 0;
}
