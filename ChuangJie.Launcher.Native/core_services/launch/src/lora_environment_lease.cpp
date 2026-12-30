#include "lora_environment_lease.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <chrono>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <Windows.h>
#else
#    include <cerrno>
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif

namespace cj::launch_control {

LoraEnvironmentLease::LoraEnvironmentLease(QString lockPath)
    : lockPath_(std::move(lockPath))
{
}

LoraEnvironmentLease::~LoraEnvironmentLease()
{
    release();
}

LoraEnvironmentLease::LoraEnvironmentLease(LoraEnvironmentLease&& other) noexcept
    : lockPath_(std::move(other.lockPath_))
    , handle_(other.handle_)
    , locked_(other.locked_)
{
    other.handle_ = nullptr;
    other.locked_ = false;
}

LoraEnvironmentLease& LoraEnvironmentLease::operator=(LoraEnvironmentLease&& other) noexcept
{
    if (this != &other) {
        release();
        lockPath_ = std::move(other.lockPath_);
        handle_ = other.handle_;
        locked_ = other.locked_;
        other.handle_ = nullptr;
        other.locked_ = false;
    }
    return *this;
}

void LoraEnvironmentLease::release()
{
#if defined(_WIN32)
    if (handle_ != nullptr) {
        auto handle = static_cast<HANDLE>(handle_);
        if (locked_) {
            OVERLAPPED overlapped{};
            overlapped.Offset = 0;
            overlapped.OffsetHigh = 0;
            UnlockFileEx(handle, 0, 1, 0, &overlapped);
            locked_ = false;
        }
        CloseHandle(handle);
        handle_ = nullptr;
    }
#else
    if (handle_ != nullptr) {
        const int descriptor = static_cast<int>(reinterpret_cast<std::intptr_t>(handle_));
        if (locked_) {
            struct flock lock {};
            lock.l_type = F_UNLCK;
            lock.l_whence = SEEK_SET;
            lock.l_start = 0;
            lock.l_len = 1;
            ::fcntl(descriptor, F_SETLK, &lock);
            locked_ = false;
        }
        ::close(descriptor);
        handle_ = nullptr;
    }
#endif
}

std::unique_ptr<LoraEnvironmentLease> LoraEnvironmentLease::acquire(
    const QString& comfyPath,
    int timeoutMs,
    const std::function<bool()>& cancelled,
    QString* errorCode,
    QString* errorMessage)
{
    const QFileInfo supplied(comfyPath);
    if (comfyPath.trimmed().isEmpty() || !supplied.isAbsolute()) {
        if (errorCode != nullptr) *errorCode = QStringLiteral("invalid_path");
        if (errorMessage != nullptr) *errorMessage = QStringLiteral("ComfyUI path must be absolute");
        return nullptr;
    }
    const QString fullComfy = QDir::cleanPath(supplied.absoluteFilePath());
    if (!QFileInfo(fullComfy).isDir()) {
        if (errorCode != nullptr) *errorCode = QStringLiteral("invalid_path");
        if (errorMessage != nullptr) *errorMessage = QStringLiteral("ComfyUI directory does not exist");
        return nullptr;
    }
    if (!QDir().mkpath(fullComfy)) {
        if (errorCode != nullptr) *errorCode = QStringLiteral("io_error");
        if (errorMessage != nullptr) *errorMessage = QStringLiteral("unable to prepare environment lock directory");
        return nullptr;
    }

    const QString lockPath = QDir(fullComfy).filePath(QStringLiteral(".chuangjie-lora-environment.lock"));
    auto lease = std::unique_ptr<LoraEnvironmentLease>(new LoraEnvironmentLease(lockPath));
    const int boundedTimeout = std::max(0, std::min(timeoutMs, 120000));
    QElapsedTimer elapsed;
    elapsed.start();

#if defined(_WIN32)
    const std::wstring widePath = lockPath.toStdWString();
    HANDLE handle = CreateFileW(
        widePath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        if (errorCode != nullptr) *errorCode = QStringLiteral("io_error");
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("unable to open LoRA environment lock: %1").arg(lockPath);
        }
        return nullptr;
    }
    lease->handle_ = handle;

    LARGE_INTEGER size{};
    if (GetFileSizeEx(handle, &size) && size.QuadPart == 0) {
        const unsigned char rendezvous = 0;
        DWORD written = 0;
        if (!WriteFile(handle, &rendezvous, 1, &written, nullptr) || written != 1 || !FlushFileBuffers(handle)) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("io_error");
            if (errorMessage != nullptr) {
                *errorMessage = QStringLiteral("unable to initialize LoRA environment lock: %1").arg(lockPath);
            }
            return nullptr;
        }
    }

    while (true) {
        if (cancelled && cancelled()) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("cancelled");
            if (errorMessage != nullptr) *errorMessage = QStringLiteral("waiting for the LoRA environment lock was cancelled");
            return nullptr;
        }
        OVERLAPPED overlapped{};
        overlapped.Offset = 0;
        overlapped.OffsetHigh = 0;
        if (LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped)) {
            lease->locked_ = true;
            lease->handle_ = handle;
            return lease;
        }
        const DWORD lockError = GetLastError();
        if (lockError != ERROR_LOCK_VIOLATION && lockError != ERROR_IO_PENDING) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("io_error");
            if (errorMessage != nullptr) {
                *errorMessage = QStringLiteral("unable to lock LoRA environment: %1").arg(lockPath);
            }
            return nullptr;
        }
        const qint64 remaining = static_cast<qint64>(boundedTimeout) - elapsed.elapsed();
        if (remaining <= 0) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("environment_busy");
            if (errorMessage != nullptr) {
                *errorMessage = QStringLiteral("LoRA environment transaction is still active; ComfyUI was not started");
            }
            return nullptr;
        }
        QThread::msleep(static_cast<unsigned long>(std::min<qint64>(50, remaining)));
    }
#else
    const QByteArray bytes = QFile::encodeName(lockPath);
    const int descriptor = ::open(bytes.constData(), O_RDWR | O_CREAT, 0600);
    if (descriptor < 0) {
        if (errorCode != nullptr) *errorCode = QStringLiteral("io_error");
        if (errorMessage != nullptr) *errorMessage = QStringLiteral("unable to open LoRA environment lock");
        return nullptr;
    }
    lease->handle_ = reinterpret_cast<void*>(static_cast<std::intptr_t>(descriptor));
    struct stat status {};
    if (::fstat(descriptor, &status) == 0 && status.st_size == 0) {
        const unsigned char rendezvous = 0;
        if (::write(descriptor, &rendezvous, 1) != 1) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("io_error");
            return nullptr;
        }
    }
    while (true) {
        if (cancelled && cancelled()) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("cancelled");
            return nullptr;
        }
        struct flock lock {};
        lock.l_type = F_WRLCK;
        lock.l_whence = SEEK_SET;
        lock.l_start = 0;
        lock.l_len = 1;
        if (::fcntl(descriptor, F_SETLK, &lock) == 0) {
            lease->locked_ = true;
            return lease;
        }
        if (errno != EACCES && errno != EAGAIN) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("io_error");
            return nullptr;
        }
        const qint64 remaining = static_cast<qint64>(boundedTimeout) - elapsed.elapsed();
        if (remaining <= 0) {
            if (errorCode != nullptr) *errorCode = QStringLiteral("environment_busy");
            if (errorMessage != nullptr) *errorMessage = QStringLiteral("LoRA environment transaction is still active");
            return nullptr;
        }
        QThread::msleep(static_cast<unsigned long>(std::min<qint64>(50, remaining)));
    }
#endif
}

} // namespace cj::launch_control
