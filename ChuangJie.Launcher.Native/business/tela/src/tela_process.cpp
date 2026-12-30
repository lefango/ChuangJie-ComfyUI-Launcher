#include "cj/business/tela/tela_service.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QThread>

#include <algorithm>
#include <cstddef>
#include <vector>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <Windows.h>
#endif

namespace cj::tela {

namespace {

#if defined(_WIN32)
class WindowsJobLaunch final {
public:
    WindowsJobLaunch()
    {
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_ == nullptr) {
            error_ = QStringLiteral("无法创建 Tela 进程作业对象。");
            return;
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits,
                sizeof(limits))) {
            error_ = QStringLiteral("无法配置 Tela 进程作业对象。");
            return;
        }
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        storage_.resize(size);
        attributes_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
        if (!InitializeProcThreadAttributeList(attributes_, 1, 0, &size)) {
            error_ = QStringLiteral("无法初始化 Tela 进程启动属性。");
            return;
        }
        attributesInitialized_ = true;
        if (!UpdateProcThreadAttribute(attributes_, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job_,
                sizeof(job_), nullptr, nullptr)) {
            error_ = QStringLiteral("无法把 Tela 进程加入作业对象。");
        }
    }

    ~WindowsJobLaunch()
    {
        if (attributesInitialized_)
            DeleteProcThreadAttributeList(attributes_);
        close();
    }

    WindowsJobLaunch(const WindowsJobLaunch&) = delete;
    WindowsJobLaunch& operator=(const WindowsJobLaunch&) = delete;

    bool valid() const { return error_.isEmpty() && job_ != nullptr; }
    const QString& error() const { return error_; }

    void modify(QProcess::CreateProcessArguments* arguments)
    {
        startup_.StartupInfo = *arguments->startupInfo;
        startup_.StartupInfo.cb = sizeof(startup_);
        startup_.lpAttributeList = attributes_;
        arguments->startupInfo = &startup_.StartupInfo;
        arguments->flags |= EXTENDED_STARTUPINFO_PRESENT;
    }

    void terminate()
    {
        if (job_ != nullptr)
            TerminateJobObject(job_, 1);
    }

    void close()
    {
        if (job_ != nullptr) {
            CloseHandle(job_);
            job_ = nullptr;
        }
    }

private:
    HANDLE job_ = nullptr;
    STARTUPINFOEXW startup_{};
    std::vector<std::byte> storage_;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes_ = nullptr;
    bool attributesInitialized_ = false;
    QString error_;
};
#endif

void configureProcess(QProcess& process, const TelaProcessLaunch& launch,
    const std::shared_ptr<void>& jobHolder)
{
    process.setProgram(launch.executable);
    process.setArguments(launch.arguments);
    process.setWorkingDirectory(launch.workingDirectory);
    process.setProcessEnvironment(launch.environment);
    process.setProcessChannelMode(QProcess::SeparateChannels);
#if defined(_WIN32)
    auto* job = static_cast<WindowsJobLaunch*>(jobHolder.get());
    if (job != nullptr) {
        process.setCreateProcessArgumentsModifier(
            [job](QProcess::CreateProcessArguments* arguments) { job->modify(arguments); });
    }
#else
    (void)jobHolder;
#endif
}

QStringList splitOutput(const QByteArray& data)
{
    QStringList lines = QString::fromUtf8(data).split(QLatin1Char('\n'));
    for (QString& line : lines)
        line.remove(QLatin1Char('\r'));
    return lines;
}

class QtTelaProcessSession final : public TelaProcessSession {
public:
    QtTelaProcessSession(QProcess* process, std::shared_ptr<void> job)
        : process_(process)
        , job_(std::move(job))
    {
    }

    ~QtTelaProcessSession() override { stop(); }

    bool running() const override { return process_->state() != QProcess::NotRunning; }
    int exitCode() const override { return process_->exitCode(); }

    void stop() override
    {
        if (!process_) {
            job_.reset();
            return;
        }
#if defined(_WIN32)
        if (job_ && process_->state() != QProcess::NotRunning)
            static_cast<WindowsJobLaunch*>(job_.get())->terminate();
#endif
        if (process_->state() != QProcess::NotRunning) {
            process_->kill();
            process_->waitForFinished(5000);
        }
#if defined(_WIN32)
        if (job_)
            static_cast<WindowsJobLaunch*>(job_.get())->close();
#endif
        job_.reset();
        process_.reset();
    }

private:
    std::unique_ptr<QProcess> process_;
    std::shared_ptr<void> job_;
};

} // namespace

QProcessEnvironment managedProcessEnvironment(const QString& installationRoot)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    const QString tools = QDir(installationRoot).filePath(QStringLiteral("tools"));
    const QString temp = QDir(tools).filePath(QStringLiteral("temp"));
    const QString cache = QDir(tools).filePath(QStringLiteral("cache"));
    const QStringList directories{
        temp,
        QDir(cache).filePath(QStringLiteral("pip")),
        QDir(cache).filePath(QStringLiteral("torch")),
        QDir(cache).filePath(QStringLiteral("huggingface")),
        QDir(cache).filePath(QStringLiteral("huggingface/hub")),
        QDir(cache).filePath(QStringLiteral("xdg")),
        QDir(cache).filePath(QStringLiteral("torchinductor")),
        QDir(cache).filePath(QStringLiteral("triton")),
        QDir(cache).filePath(QStringLiteral("cuda")),
        QDir(tools).filePath(QStringLiteral("extensions")),
    };
    for (const QString& directory : directories)
        QDir().mkpath(directory);
    environment.insert(QStringLiteral("TEMP"), temp);
    environment.insert(QStringLiteral("TMP"), temp);
    environment.insert(QStringLiteral("PIP_CACHE_DIR"), QDir(cache).filePath(QStringLiteral("pip")));
    environment.insert(QStringLiteral("PIP_CONFIG_FILE"), QStringLiteral("NUL"));
    environment.insert(QStringLiteral("TORCH_HOME"), QDir(cache).filePath(QStringLiteral("torch")));
    environment.insert(QStringLiteral("HF_HOME"),
        QDir(cache).filePath(QStringLiteral("huggingface")));
    environment.insert(QStringLiteral("HF_HUB_CACHE"),
        QDir(cache).filePath(QStringLiteral("huggingface/hub")));
    environment.insert(QStringLiteral("XDG_CACHE_HOME"),
        QDir(cache).filePath(QStringLiteral("xdg")));
    environment.insert(QStringLiteral("TORCHINDUCTOR_CACHE_DIR"),
        QDir(cache).filePath(QStringLiteral("torchinductor")));
    environment.insert(QStringLiteral("TRITON_CACHE_DIR"),
        QDir(cache).filePath(QStringLiteral("triton")));
    environment.insert(QStringLiteral("CUDA_CACHE_PATH"),
        QDir(cache).filePath(QStringLiteral("cuda")));
    environment.insert(QStringLiteral("TORCH_EXTENSIONS_DIR"),
        QDir(tools).filePath(QStringLiteral("extensions")));
    return environment;
}

TelaError QtTelaProcessPort::run(const TelaProcessLaunch& launch,
    std::chrono::milliseconds timeout, TelaCancelled cancelled, TelaProcessResult* result)
{
    if (result == nullptr)
        return failure(QStringLiteral("invalid_argument"), QStringLiteral("Tela 进程输出为空。"));
    *result = {};
    if (launch.executable.trimmed().isEmpty() || !QFileInfo(launch.executable).isFile())
        return failure(QStringLiteral("process_missing"),
            QStringLiteral("Tela 可执行文件不存在：") + launch.executable);
    std::shared_ptr<void> job;
#if defined(_WIN32)
    auto windowsJob = std::make_shared<WindowsJobLaunch>();
    if (!windowsJob->valid())
        return failure(QStringLiteral("process_job"), windowsJob->error());
    job = windowsJob;
#endif
    QProcess process;
    configureProcess(process, launch, job);
    process.start();
    if (!process.waitForStarted(10'000))
        return failure(QStringLiteral("process_start"),
            QStringLiteral("Tela 进程启动失败：") + process.errorString());

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (process.state() != QProcess::NotRunning) {
        if (cancelled && cancelled()) {
            result->cancelled = true;
            result->message = QStringLiteral("Tela 进程已取消。");
            process.kill();
            process.waitForFinished(5000);
            result->standardOutput = process.readAllStandardOutput();
            result->standardError = process.readAllStandardError();
            return failure(QStringLiteral("cancelled"), result->message);
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            result->timedOut = true;
            result->message = QStringLiteral("Tela 进程执行超时。");
            process.kill();
            process.waitForFinished(5000);
            result->standardOutput = process.readAllStandardOutput();
            result->standardError = process.readAllStandardError();
            return failure(QStringLiteral("timeout"), result->message);
        }
        process.waitForFinished(100);
    }
    result->standardOutput = process.readAllStandardOutput();
    result->standardError = process.readAllStandardError();
    result->exitCode = process.exitCode();
    result->ok = process.exitStatus() == QProcess::NormalExit && result->exitCode == 0;
    if (!result->ok) {
        result->message = QString::fromUtf8(result->standardError).trimmed();
        if (result->message.isEmpty())
            result->message = QStringLiteral("Tela 进程退出码为 %1。").arg(result->exitCode);
        return failure(QStringLiteral("process_failed"), result->message);
    }
    return {};
}

std::unique_ptr<TelaProcessSession> QtTelaProcessPort::start(const TelaProcessLaunch& launch,
    std::function<void(const TelaProcessOutput&)> output, TelaError* error)
{
    if (error != nullptr)
        *error = {};
    if (launch.executable.trimmed().isEmpty() || !QFileInfo(launch.executable).isFile()) {
        if (error != nullptr)
            *error = failure(QStringLiteral("process_missing"),
                QStringLiteral("Tela 可执行文件不存在：") + launch.executable);
        return nullptr;
    }
    std::shared_ptr<void> job;
#if defined(_WIN32)
    auto windowsJob = std::make_shared<WindowsJobLaunch>();
    if (!windowsJob->valid()) {
        if (error != nullptr)
            *error = failure(QStringLiteral("process_job"), windowsJob->error());
        return nullptr;
    }
    job = windowsJob;
#endif
    auto process = std::make_unique<QProcess>();
    configureProcess(*process, launch, job);
    QObject::connect(process.get(), &QProcess::readyReadStandardOutput, process.get(),
        [process = process.get(), output]() {
            for (const QString& line : splitOutput(process->readAllStandardOutput())) {
                if (!line.isEmpty() && output)
                    output(TelaProcessOutput{false, line});
            }
        });
    QObject::connect(process.get(), &QProcess::readyReadStandardError, process.get(),
        [process = process.get(), output]() {
            for (const QString& line : splitOutput(process->readAllStandardError())) {
                if (!line.isEmpty() && output)
                    output(TelaProcessOutput{true, line});
            }
        });
    process->start();
    if (!process->waitForStarted(10'000)) {
        if (error != nullptr)
            *error = failure(QStringLiteral("process_start"),
                QStringLiteral("Tela 服务启动失败：") + process->errorString());
#if defined(_WIN32)
        if (job)
            static_cast<WindowsJobLaunch*>(job.get())->close();
#endif
        return nullptr;
    }
    return std::make_unique<QtTelaProcessSession>(process.release(), std::move(job));
}

} // namespace cj::tela
