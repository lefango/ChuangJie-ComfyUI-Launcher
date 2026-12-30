#pragma once

#include <QString>

namespace cj::packages::detail {

inline QString extractToolArchiveScript()
{
    return QStringLiteral(R"PY(
import os, re, shutil, stat, sys, zipfile
archive, root = sys.argv[1:3]
paths = set()
total = 0
with zipfile.ZipFile(archive) as package:
    entries = package.infolist()
    if len(entries) > 100000:
        raise ValueError('too many files in tool archive')
    for entry in entries:
        name = entry.orig_filename.replace('\\', '/')
        kind = stat.S_IFMT(entry.external_attr >> 16)
        if kind not in (0, stat.S_IFREG, stat.S_IFDIR) or entry.external_attr & 0x400:
            raise ValueError('link or special file in tool archive')
        parts = name.removesuffix('/').split('/')
        for part in parts:
            if (not part or part in ('.', '..') or part.endswith((' ', '.'))
                    or any(ord(c) < 32 or c in ':<>"|?*' for c in part)
                    or re.fullmatch(r'(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\..*)?', part, re.I)):
                raise ValueError('invalid path in tool archive')
        key = '/'.join(parts).casefold()
        if key in paths:
            raise ValueError('duplicate path in tool archive')
        paths.add(key)
        total += entry.file_size
        if total > 8 * 1024**3:
            raise ValueError('uncompressed tool archive exceeds size limit')
    for entry in entries:
        name = entry.orig_filename.replace('\\', '/')
        destination = os.path.join(root, *name.removesuffix('/').split('/'))
        if name.endswith('/'):
            os.makedirs(destination, exist_ok=True)
        else:
            os.makedirs(os.path.dirname(destination), exist_ok=True)
            with package.open(entry) as source, open(destination, 'xb') as target:
                shutil.copyfileobj(source, target, 1024 * 1024)
)PY");
}

} // namespace cj::packages::detail
