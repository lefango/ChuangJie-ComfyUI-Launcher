#pragma once

#include <QString>

#include <functional>
#include <memory>

namespace cj::launch_control {

class LoraEnvironmentLease final {
public:
    ~LoraEnvironmentLease();

    LoraEnvironmentLease(const LoraEnvironmentLease&) = delete;
    LoraEnvironmentLease& operator=(const LoraEnvironmentLease&) = delete;
    LoraEnvironmentLease(LoraEnvironmentLease&& other) noexcept;
    LoraEnvironmentLease& operator=(LoraEnvironmentLease&& other) noexcept;

    static std::unique_ptr<LoraEnvironmentLease> acquire(
        const QString& comfyPath,
        int timeoutMs,
        const std::function<bool()>& cancelled,
        QString* errorCode,
        QString* errorMessage);

    [[nodiscard]] const QString& lockPath() const { return lockPath_; }

private:
    explicit LoraEnvironmentLease(QString lockPath);
    void release();

    QString lockPath_;
    void* handle_ = nullptr;
    bool locked_ = false;
};

} // namespace cj::launch_control
