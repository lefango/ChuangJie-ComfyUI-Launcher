#include "filesystem_support.hpp"

#include <QDir>
#include <QFileInfo>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace cj::repositories::detail {
namespace {

#if defined(_WIN32)
DWORD attributes(const QString& path)
{
    return GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
}
#endif

} // namespace

bool pathExistsNoFollow(const QString& path)
{
#if defined(_WIN32)
    if (attributes(path) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }
    const DWORD error = GetLastError();
    return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
#else
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
#endif
}

bool isReparsePoint(const QString& path)
{
#if defined(_WIN32)
    const DWORD value = attributes(path);
    return value != INVALID_FILE_ATTRIBUTES && (value & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return QFileInfo(path).isSymLink();
#endif
}

bool removeTreeNoFollow(const QString& path)
{
#if defined(_WIN32)
    const DWORD value = attributes(path);
    if (value == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    if ((value & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        if ((value & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            return RemoveDirectoryW(reinterpret_cast<LPCWSTR>(path.utf16())) != 0;
        }
        if (DeleteFileW(reinterpret_cast<LPCWSTR>(path.utf16())) != 0) {
            return true;
        }
        SetFileAttributesW(
            reinterpret_cast<LPCWSTR>(path.utf16()), value & ~FILE_ATTRIBUTE_READONLY);
        return DeleteFileW(reinterpret_cast<LPCWSTR>(path.utf16())) != 0;
    }
    if ((value & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        const QDir directory(path);
        const QFileInfoList children = directory.entryInfoList(
            QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
        for (const QFileInfo& child : children) {
            if (!removeTreeNoFollow(child.absoluteFilePath())) {
                return false;
            }
        }
        return RemoveDirectoryW(reinterpret_cast<LPCWSTR>(path.utf16())) != 0;
    }
    if (DeleteFileW(reinterpret_cast<LPCWSTR>(path.utf16())) != 0) {
        return true;
    }
    SetFileAttributesW(
        reinterpret_cast<LPCWSTR>(path.utf16()), value & ~FILE_ATTRIBUTE_READONLY);
    return DeleteFileW(reinterpret_cast<LPCWSTR>(path.utf16())) != 0;
#else
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        return true;
    }
    if (info.isSymLink() || !info.isDir()) {
        return QFile::remove(path);
    }
    for (const QFileInfo& child : QDir(path).entryInfoList(
             QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
        if (!removeTreeNoFollow(child.absoluteFilePath())) {
            return false;
        }
    }
    return QDir().rmdir(path);
#endif
}

} // namespace cj::repositories::detail
