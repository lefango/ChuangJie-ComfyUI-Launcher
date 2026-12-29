#pragma once

#include <QProcess>
#include <QString>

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

namespace cj::process {

class JobLaunchContext final {
public:
    JobLaunchContext()
    {
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_ == nullptr) {
            error_ = QStringLiteral("unable to create process job object");
            return;
        }

        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            error_ = QStringLiteral("unable to configure process job object");
            return;
        }

        SIZE_T attributeListSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeListSize);
        attributeListStorage_.resize(attributeListSize);
        attributeList_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeListStorage_.data());
        if (!InitializeProcThreadAttributeList(attributeList_, 1, 0, &attributeListSize)) {
            error_ = QStringLiteral("unable to initialize process startup attributes");
            return;
        }
        attributeListInitialized_ = true;

        if (!UpdateProcThreadAttribute(
                attributeList_, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job_, sizeof(job_), nullptr, nullptr)) {
            error_ = QStringLiteral("unable to associate process with its job object");
            return;
        }
    }

    ~JobLaunchContext()
    {
        if (attributeListInitialized_) DeleteProcThreadAttributeList(attributeList_);
        if (job_ != nullptr) CloseHandle(job_);
    }

    JobLaunchContext(const JobLaunchContext&) = delete;
    JobLaunchContext& operator=(const JobLaunchContext&) = delete;

    bool valid() const { return error_.isEmpty(); }
    const QString& error() const { return error_; }
    HANDLE job() const { return job_; }
    void closeJob()
    {
        if (job_ != nullptr) {
            CloseHandle(job_);
            job_ = nullptr;
        }
    }

    void modify(QProcess::CreateProcessArguments* arguments)
    {
        startupInfo_.StartupInfo = *arguments->startupInfo;
        startupInfo_.StartupInfo.cb = sizeof(startupInfo_);
        startupInfo_.lpAttributeList = attributeList_;
        arguments->startupInfo = &startupInfo_.StartupInfo;
        arguments->flags |= EXTENDED_STARTUPINFO_PRESENT;
    }

private:
    HANDLE job_ = nullptr;
    STARTUPINFOEXW startupInfo_{};
    std::vector<std::byte> attributeListStorage_;
    LPPROC_THREAD_ATTRIBUTE_LIST attributeList_ = nullptr;
    bool attributeListInitialized_ = false;
    QString error_;
};

} // namespace cj::process
#endif
