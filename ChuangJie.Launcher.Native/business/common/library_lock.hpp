#pragma once

#include <QDir>
#ifdef Q_OS_WIN
#include <QDeadlineTimer>
#include <QThread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <QLockFile>
#endif

namespace cj::media {

#ifdef Q_OS_WIN
class LibraryLock final {
public:
    explicit LibraryLock(const QString& path) : path_(QDir::toNativeSeparators(path)) {}
    LibraryLock(const LibraryLock&) = delete;
    LibraryLock& operator=(const LibraryLock&) = delete;

    ~LibraryLock()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }

    bool tryLock(int timeout)
    {
        // Match the WPF host's FileStream(OpenOrCreate, ReadWrite, FileShare.None).
        const QDeadlineTimer deadline(timeout);
        do {
            handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(path_.utf16()),
                GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE) {
                BY_HANDLE_FILE_INFORMATION info{};
                return GetFileInformationByHandle(handle_, &info)
                    && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
            }
            if (GetLastError() != ERROR_SHARING_VIOLATION)
                return false;
            QThread::msleep(25);
        } while (!deadline.hasExpired());
        return false;
    }

private:
    QString path_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};
#else
using LibraryLock = QLockFile;
#endif

} // namespace cj::media
