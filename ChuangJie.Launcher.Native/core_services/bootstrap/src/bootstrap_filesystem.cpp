#include "bootstrap_filesystem.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace cj::bootstrap::detail {
namespace {

#if defined(Q_OS_WIN)
DWORD attributes(const QString& path)
{
    return GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
}
#endif

} // namespace

bool pathExistsNoFollow(const QString& path)
{
#if defined(Q_OS_WIN)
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
#if defined(Q_OS_WIN)
    const DWORD value = attributes(path);
    return value != INVALID_FILE_ATTRIBUTES
        && (value & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return QFileInfo(path).isSymLink();
#endif
}

bool removeTreeNoFollow(const QString& path)
{
#if defined(Q_OS_WIN)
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
        const QFileInfoList children = QDir(path).entryInfoList(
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

bool ensureManagedDirectory(const QString& path)
{
    const QString parent = QFileInfo(path).absolutePath();
    if (parent != path && !ensureManagedDirectory(parent)) {
        return false;
    }
    if (pathExistsNoFollow(path)) {
        return !isReparsePoint(path) && QFileInfo(path).isDir();
    }
    return QDir().mkdir(path);
}

QString sha256File(const QString& path, bool* ok)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (ok) *ok = false;
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        if (ok) *ok = false;
        return {};
    }
    if (ok) *ok = true;
    return QString::fromLatin1(hash.result().toHex().toUpper());
}

} // namespace cj::bootstrap::detail
