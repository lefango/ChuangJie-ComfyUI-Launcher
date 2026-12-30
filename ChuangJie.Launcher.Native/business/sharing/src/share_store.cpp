#include "cj/business/sharing/share_store.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <limits>
#include <optional>

#if defined(Q_OS_WIN)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#    include <bcrypt.h>
#    include <wincrypt.h>
#endif

namespace cj::sharing {
namespace {

constexpr int kPasswordIterations = 600'000;
constexpr int kPasswordHashBytes = 32;
constexpr int kPasswordSaltBytes = 16;
constexpr int kTokenBytes = 24;
constexpr char kDpapiPrefix[] = "dpapi:v1:";

#if defined(Q_OS_WIN)
bool hasDpapiPrefix(const QString& value)
{
    return value.startsWith(QLatin1String(kDpapiPrefix));
}
#endif

QString valueCaseInsensitive(const QJsonObject& object, const QString& name, bool* duplicate = nullptr)
{
    QString found;
    bool present = false;
    bool duplicated = false;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            if (present) {
                duplicated = true;
            } else {
                present = true;
                found = it.key();
            }
        }
    }
    if (duplicate != nullptr) {
        *duplicate = duplicated;
    }
    return found;
}

QJsonValue field(const QJsonObject& object, const QString& name)
{
    const QString key = valueCaseInsensitive(object, name);
    return key.isEmpty() ? QJsonValue(QJsonValue::Undefined) : object.value(key);
}

QByteArray randomBytes(int count)
{
    QByteArray bytes(count, Qt::Uninitialized);
    for (int index = 0; index < count; ++index) {
        bytes[index] = static_cast<char>(QRandomGenerator::system()->bounded(256));
    }
    return bytes;
}

QString randomHex(int bytes)
{
    return QString::fromLatin1(randomBytes(bytes).toHex());
}

QByteArray decodeBase64Strict(const QString& value, bool* ok)
{
    const QByteArray encoded = value.toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (decoded.decodingStatus != QByteArray::Base64DecodingStatus::Ok) {
        *ok = false;
        return {};
    }
    *ok = true;
    return decoded.decoded;
}

QByteArray pbkdf2Fallback(const QByteArray& password, const QByteArray& salt, int iterations, int outputBytes)
{
    QByteArray key = password;
    if (key.size() > 64) {
        key = QCryptographicHash::hash(key, QCryptographicHash::Sha256);
    }
    key.resize(64);
    QByteArray ipad(64, 0x36);
    QByteArray opad(64, 0x5c);
    for (int index = 0; index < 64; ++index) {
        ipad[index] = static_cast<char>(static_cast<unsigned char>(ipad.at(index))
            ^ static_cast<unsigned char>(key.at(index)));
        opad[index] = static_cast<char>(static_cast<unsigned char>(opad.at(index))
            ^ static_cast<unsigned char>(key.at(index)));
    }
    QByteArray result;
    result.reserve(outputBytes);
    quint32 block = 1;
    while (result.size() < outputBytes) {
        QByteArray message = salt;
        message.append(static_cast<char>((block >> 24) & 0xff));
        message.append(static_cast<char>((block >> 16) & 0xff));
        message.append(static_cast<char>((block >> 8) & 0xff));
        message.append(static_cast<char>(block & 0xff));
        QByteArray u = QCryptographicHash::hash(ipad + message, QCryptographicHash::Sha256);
        QByteArray outer(64 + 32, Qt::Uninitialized);
        outer.replace(0, 64, opad);
        outer.replace(64, 32, u);
        u = QCryptographicHash::hash(outer, QCryptographicHash::Sha256);
        QByteArray t = u;
        for (int iteration = 1; iteration < iterations; ++iteration) {
            QByteArray inner(64 + 32, Qt::Uninitialized);
            inner.replace(0, 64, ipad);
            inner.replace(64, 32, u);
            u = QCryptographicHash::hash(inner, QCryptographicHash::Sha256);
            outer.replace(64, 32, u);
            u = QCryptographicHash::hash(outer, QCryptographicHash::Sha256);
            for (int index = 0; index < t.size(); ++index) {
                t[index] = static_cast<char>(static_cast<unsigned char>(t.at(index))
                    ^ static_cast<unsigned char>(u.at(index)));
            }
        }
        result.append(t);
        ++block;
    }
    result.truncate(outputBytes);
    return result;
}

bool constantTimeEquals(const QByteArray& left, const QByteArray& right)
{
    if (left.size() != right.size()) {
        return false;
    }
    unsigned char difference = 0;
    for (int index = 0; index < left.size(); ++index) {
        difference |= static_cast<unsigned char>(left.at(index) ^ right.at(index));
    }
    return difference == 0;
}

ShareError parseSelection(const QJsonValue& value, ShareSelection* selection)
{
    if (!value.isObject()) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享选择无效。"));
    }
    const QJsonObject object = value.toObject();
    const QJsonValue all = field(object, QStringLiteral("all"));
    if (!all.isBool()) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享选择无效。"));
    }
    const QJsonValue categories = field(object, QStringLiteral("categories"));
    const QJsonValue materials = field(object, QStringLiteral("materials"));
    if (!categories.isObject() || !materials.isObject()) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享选择无效。"));
    }
    ShareSelection result;
    result.all = all.toBool();
    const auto readMap = [](const QJsonObject& source, QMap<QString, bool>* target) -> bool {
        for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
            if (!it.value().isBool()) {
                return false;
            }
            target->insert(it.key(), it.value().toBool());
        }
        return true;
    };
    if (!readMap(categories.toObject(), &result.categories) || !readMap(materials.toObject(), &result.materials)) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享选择无效。"));
    }
    *selection = result;
    return {};
}

QJsonObject mapToJson(const QMap<QString, bool>& values)
{
    QJsonObject result;
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        result.insert(it.key(), it.value());
    }
    return result;
}

QString optionalString(const QJsonValue& value)
{
    return value.isString() ? value.toString() : QString();
}

} // namespace

QString isoTime(const QDateTime& value)
{
    return value.toUTC().toString(Qt::ISODateWithMs);
}

QDateTime parseIsoTime(const QString& value)
{
    QDateTime parsed = QDateTime::fromString(value, Qt::ISODateWithMs);
    if (!parsed.isValid()) {
        parsed = QDateTime::fromString(value, Qt::ISODate);
    }
    if (parsed.isValid()) {
        parsed = parsed.toUTC();
    }
    return parsed;
}

QJsonObject ShareSelection::toJson() const
{
    return QJsonObject{
        {QStringLiteral("all"), all},
        {QStringLiteral("categories"), mapToJson(categories)},
        {QStringLiteral("materials"), mapToJson(materials)},
    };
}

ShareError ShareSelection::apply(const ShareLibrary& library, ShareSelectionSnapshot* snapshot) const
{
    if (snapshot == nullptr) {
        return ShareError::failure(QStringLiteral("invalid_request"), QStringLiteral("缺少分享快照目标。"));
    }
    QHash<QString, ShareCategory> byId;
    for (const ShareCategory& category : library.categories) {
        if (byId.contains(category.id)) {
            return ShareError::failure(QStringLiteral("invalid_library"), QStringLiteral("素材分类标识重复。"));
        }
        byId.insert(category.id, category);
    }

    QHash<QString, bool> categoryCache;
    const auto includesCategory = [&](QString id, bool* included) -> ShareError {
        QStringList chain;
        QSet<QString> visiting;
        while (!id.isEmpty()) {
            const auto cached = categoryCache.constFind(id);
            if (cached != categoryCache.cend()) {
                *included = *cached;
                break;
            }
            if (visiting.contains(id)) {
                return ShareError::failure(QStringLiteral("invalid_library"), QStringLiteral("素材分类层级存在循环。"));
            }
            visiting.insert(id);
            const auto category = byId.constFind(id);
            if (category == byId.cend()) {
                return ShareError::failure(QStringLiteral("invalid_library"), QStringLiteral("素材分类层级无效。"));
            }
            const auto explicitSelection = categories.constFind(id);
            if (explicitSelection != categories.cend()) {
                *included = *explicitSelection;
                break;
            }
            chain.prepend(id);
            id = category->parent;
        }
        if (id.isEmpty()) {
            *included = all;
        }
        for (const QString& ancestor : chain) {
            categoryCache.insert(ancestor, *included);
        }
        return {};
    };

    ShareSelectionSnapshot result;
    result.revision = library.revision;
    for (const ShareMaterial& material : library.materials) {
        bool included = false;
        const auto explicitMaterial = materials.constFind(material.id);
        if (explicitMaterial != materials.cend()) {
            included = *explicitMaterial;
        } else if (ShareError error = includesCategory(material.categoryId, &included); !error.ok()) {
            return error;
        }
        if (included) {
            result.materials.append(material);
        }
    }

    QSet<QString> visible;
    const auto includeAncestors = [&](QString id) -> ShareError {
        while (!id.isEmpty() && !visible.contains(id)) {
            const auto category = byId.constFind(id);
            if (category == byId.cend()) {
                return ShareError::failure(QStringLiteral("invalid_library"), QStringLiteral("素材分类层级无效。"));
            }
            visible.insert(id);
            id = category->parent;
        }
        return {};
    };
    for (const ShareCategory& category : library.categories) {
        bool included = false;
        if (ShareError error = includesCategory(category.id, &included); !error.ok()) {
            return error;
        }
        if (included) {
            if (ShareError error = includeAncestors(category.id); !error.ok()) {
                return error;
            }
        }
    }
    for (const ShareMaterial& material : result.materials) {
        if (ShareError error = includeAncestors(material.categoryId); !error.ok()) {
            return error;
        }
    }
    for (const ShareCategory& category : library.categories) {
        if (visible.contains(category.id)) {
            result.categories.append(category);
        }
    }
    *snapshot = std::move(result);
    return {};
}

ShareError ShareSelection::fromJson(const QJsonObject& object, ShareSelection* selection)
{
    return parseSelection(object, selection);
}

ShareError ShareSelection::validateForRequest() const
{
    for (auto it = categories.constBegin(); it != categories.constEnd(); ++it) {
        if (it.key().isEmpty() || it.key().size() > 160) {
            return ShareError::failure(QStringLiteral("invalid_selection"), QStringLiteral("分享选择无效。"));
        }
    }
    for (auto it = materials.constBegin(); it != materials.constEnd(); ++it) {
        if (it.key().isEmpty() || it.key().size() > 160) {
            return ShareError::failure(QStringLiteral("invalid_selection"), QStringLiteral("分享选择无效。"));
        }
    }
    return {};
}

QJsonObject MaterialShare::toJson() const
{
    return QJsonObject{
        {QStringLiteral("token"), token},
        {QStringLiteral("selection"), selection.toJson()},
        {QStringLiteral("expiresAt"), isoTime(expiresAt)},
        {QStringLiteral("note"), note},
        {QStringLiteral("salt"), salt.has_value() ? QJsonValue(*salt) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("passwordHash"), passwordHash.has_value() ? QJsonValue(*passwordHash)
                                                                   : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("cancelled"), cancelled},
    };
}

bool MaterialShare::verifyPassword(const QString& password) const
{
    return salt.has_value() && passwordHash.has_value()
        && ShareStore::verifyPassword(password, *salt, *passwordHash);
}

ShareSecretProtector ShareSecretProtector::identity()
{
    return ShareSecretProtector{
        [](const QString& plain, QString* protectedValue) {
            *protectedValue = plain;
            return ShareError::success();
        },
        [](const QString& protectedValue, QString* plain) {
            *plain = protectedValue;
            return ShareError::success();
        },
    };
}

ShareSecretProtector ShareSecretProtector::windowsDpapi(const QByteArray& entropy, const QString& description)
{
#if defined(Q_OS_WIN)
    return ShareSecretProtector{
        [entropy, description](const QString& plain, QString* protectedValue) {
            if (protectedValue == nullptr || plain.size() > 256) {
                return ShareError::failure(QStringLiteral("protect_failed"),
                    QStringLiteral("分享密码无法使用 Windows DPAPI 保护。"));
            }
            const QByteArray input = plain.toUtf8();
            DATA_BLOB inputBlob{
                static_cast<DWORD>(input.size()),
                reinterpret_cast<BYTE*>(const_cast<char*>(input.constData())),
            };
            DATA_BLOB entropyBlob{
                static_cast<DWORD>(entropy.size()),
                reinterpret_cast<BYTE*>(const_cast<char*>(entropy.constData())),
            };
            DATA_BLOB outputBlob{};
            const std::wstring descriptionText = description.toStdWString();
            if (!CryptProtectData(&inputBlob,
                    descriptionText.empty() ? nullptr : descriptionText.c_str(),
                    entropy.isEmpty() ? nullptr : &entropyBlob, nullptr, nullptr,
                    CRYPTPROTECT_UI_FORBIDDEN, &outputBlob)) {
                return ShareError::failure(QStringLiteral("protect_failed"),
                    QStringLiteral("Windows DPAPI 加密分享密码失败。"));
            }
            const QByteArray encrypted(reinterpret_cast<const char*>(outputBlob.pbData),
                static_cast<qsizetype>(outputBlob.cbData));
            if (outputBlob.pbData != nullptr) {
                SecureZeroMemory(outputBlob.pbData, outputBlob.cbData);
            }
            LocalFree(outputBlob.pbData);
            *protectedValue = QLatin1String(kDpapiPrefix)
                + QString::fromLatin1(encrypted.toBase64());
            return ShareError::success();
        },
        [entropy](const QString& protectedValue, QString* plain) {
            if (plain == nullptr || !hasDpapiPrefix(protectedValue)) {
                return ShareError::failure(QStringLiteral("unprotect_failed"),
                    QStringLiteral("分享密码不是受支持的 Windows DPAPI 格式。"));
            }
            const QByteArray encoded = protectedValue.mid(
                static_cast<qsizetype>(sizeof(kDpapiPrefix) - 1)).toLatin1();
            const auto decoded = QByteArray::fromBase64Encoding(encoded,
                QByteArray::AbortOnBase64DecodingErrors);
            if (decoded.decodingStatus != QByteArray::Base64DecodingStatus::Ok || decoded.decoded.isEmpty()) {
                return ShareError::failure(QStringLiteral("unprotect_failed"),
                    QStringLiteral("Windows DPAPI 分享密码编码无效。"));
            }
            DATA_BLOB inputBlob{
                static_cast<DWORD>(decoded.decoded.size()),
                reinterpret_cast<BYTE*>(const_cast<char*>(decoded.decoded.constData())),
            };
            DATA_BLOB entropyBlob{
                static_cast<DWORD>(entropy.size()),
                reinterpret_cast<BYTE*>(const_cast<char*>(entropy.constData())),
            };
            DATA_BLOB outputBlob{};
            if (!CryptUnprotectData(&inputBlob, nullptr,
                    entropy.isEmpty() ? nullptr : &entropyBlob, nullptr, nullptr,
                    CRYPTPROTECT_UI_FORBIDDEN, &outputBlob)) {
                return ShareError::failure(QStringLiteral("unprotect_failed"),
                    QStringLiteral("Windows DPAPI 解密分享密码失败。"));
            }
            const QByteArray decrypted(reinterpret_cast<const char*>(outputBlob.pbData),
                static_cast<qsizetype>(outputBlob.cbData));
            if (outputBlob.pbData != nullptr) {
                SecureZeroMemory(outputBlob.pbData, outputBlob.cbData);
            }
            LocalFree(outputBlob.pbData);
            *plain = QString::fromUtf8(decrypted);
            return ShareError::success();
        },
    };
#else
    Q_UNUSED(entropy);
    Q_UNUSED(description);
    return ShareSecretProtector{
        [](const QString&, QString*) {
            return ShareError::failure(QStringLiteral("protect_unavailable"),
                QStringLiteral("Windows DPAPI 仅可在 Windows 上使用。"));
        },
        [](const QString&, QString*) {
            return ShareError::failure(QStringLiteral("unprotect_unavailable"),
                QStringLiteral("Windows DPAPI 仅可在 Windows 上使用。"));
        },
    };
#endif
}

ShareSecretProtector ShareSecretProtector::defaultProtector()
{
    return windowsDpapi();
}

ShareSecretProtector ShareSecretProtector::compatibleWithLegacy(const QString& executablePath,
    const QString& keyDirectory)
{
    const ShareSecretProtector dpapi = defaultProtector();
    auto run = [executablePath, keyDirectory](const QString& operation, const QString& input,
                   QString* output) -> ShareError {
        const auto failed = [&] {
            return ShareError::failure(operation + QStringLiteral("_failed"),
                QStringLiteral("无法使用原分享密钥环处理保存的密码。"));
        };
        const QFileInfo helper(executablePath);
        if (output == nullptr || !helper.isAbsolute() || !helper.isFile()
            || input.isEmpty() || input.size() > 64 * 1024)
            return failed();
        QProcess process;
        process.setStandardErrorFile(QProcess::nullDevice());
#if defined(Q_OS_WIN)
        process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
            arguments->flags |= CREATE_NO_WINDOW;
        });
#endif
        process.start(executablePath, {operation, keyDirectory});
        if (!process.waitForStarted(3000))
            return failed();
        QByteArray encoded = input.toUtf8();
        const bool sent = process.write(encoded) == encoded.size();
        encoded.fill('\0');
        process.closeWriteChannel();
        if (!sent || !process.waitForFinished(5000)) {
            process.kill();
            process.waitForFinished(1000);
            return failed();
        }
        QByteArray result = process.readAllStandardOutput();
        const bool success = process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0
            && !result.isEmpty() && result.size() <= 64 * 1024;
        if (success)
            *output = QString::fromUtf8(result);
        result.fill('\0');
        return success ? ShareError::success() : failed();
    };
    return {
        [dpapi, run, executablePath](const QString& plain, QString* output) {
            if (!QFileInfo(executablePath).isFile())
                return dpapi.protect(plain, output);
            return run(QStringLiteral("protect"), plain, output);
        },
        [dpapi, run](const QString& value, QString* output) {
            if (hasDpapiPrefix(value))
                return dpapi.unprotect(value, output);
            return run(QStringLiteral("unprotect"), value, output);
        },
    };
}

ShareStore::ShareStore(QString directory, ShareSecretProtector protector, Clock clock)
    : directory_(QDir::cleanPath(QFileInfo(directory).absoluteFilePath()))
    , path_(QDir(directory_).filePath(QStringLiteral("shares.json")))
    , protector_(std::move(protector))
    , clock_(std::move(clock))
{
    if (!protector_.protect) {
        protector_.protect = ShareSecretProtector::defaultProtector().protect;
    }
    if (!protector_.unprotect) {
        protector_.unprotect = ShareSecretProtector::defaultProtector().unprotect;
    }
    if (!clock_) {
        clock_ = [] { return QDateTime::currentDateTimeUtc(); };
    }
}

QDateTime ShareStore::now() const
{
    const QDateTime value = clock_();
    return value.isValid() ? value.toUTC() : QDateTime::currentDateTimeUtc();
}

QByteArray ShareStore::derivePassword(const QString& password, const QByteArray& salt, int iterations)
{
    const QByteArray utf8 = password.toUtf8();
#if defined(Q_OS_WIN)
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) == 0) {
        QByteArray output(kPasswordHashBytes, Qt::Uninitialized);
        const NTSTATUS status = BCryptDeriveKeyPBKDF2(
            algorithm,
            reinterpret_cast<PUCHAR>(const_cast<char*>(utf8.constData())),
            static_cast<ULONG>(utf8.size()),
            reinterpret_cast<PUCHAR>(const_cast<char*>(salt.constData())),
            static_cast<ULONG>(salt.size()),
            static_cast<ULONGLONG>(iterations),
            reinterpret_cast<PUCHAR>(output.data()),
            static_cast<ULONG>(output.size()),
            0);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        if (status == 0) {
            return output;
        }
    }
#endif
    return pbkdf2Fallback(utf8, salt, iterations, kPasswordHashBytes);
}

bool ShareStore::verifyPassword(const QString& password, const QString& saltBase64, const QString& hashBase64)
{
    if (password.size() > 256) {
        return false;
    }
    bool saltOk = false;
    bool hashOk = false;
    const QByteArray salt = decodeBase64Strict(saltBase64, &saltOk);
    const QByteArray hash = decodeBase64Strict(hashBase64, &hashOk);
    if (!saltOk || !hashOk || hash.size() != kPasswordHashBytes) {
        return false;
    }
    return constantTimeEquals(derivePassword(password, salt), hash);
}

bool ShareStore::isValidToken(const QString& token)
{
    if (token.size() != kTokenBytes * 2) {
        return false;
    }
    for (const QChar character : token) {
        const ushort value = character.unicode();
        const bool hex = (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f')
            || (value >= 'A' && value <= 'F');
        if (!hex) {
            return false;
        }
    }
    return true;
}

ShareError ShareStore::loadState(State* state, bool* changed)
{
    *changed = false;
    if (!QFileInfo::exists(path_)) {
        *state = State{};
        return {};
    }
    QFile file(path_);
    if (!file.open(QIODevice::ReadOnly)) {
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("无法读取分享记录。"));
    }
    QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("无法读取分享记录。"));
    }
    if (bytes.startsWith(QByteArray::fromHex("efbbbf"))) {
        bytes = bytes.sliced(3);
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
    }
    const QJsonObject root = document.object();
    const QJsonValue versionValue = field(root, QStringLiteral("version"));
    if (!versionValue.isDouble() || versionValue.toInt(-1) != 1) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录版本不受支持。"));
    }
    const QJsonValue sharesValue = field(root, QStringLiteral("shares"));
    const QJsonValue defaultsValue = field(root, QStringLiteral("defaults"));
    if (!sharesValue.isArray() || !defaultsValue.isObject()) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
    }
    State loaded;
    loaded.version = 1;
    for (const QJsonValue& item : sharesValue.toArray()) {
        if (!item.isObject()) {
            return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
        }
        const QJsonObject object = item.toObject();
        MaterialShare share;
        share.token = optionalString(field(object, QStringLiteral("token")));
        if (!isValidToken(share.token)) {
            return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
        }
        ShareError selectionError = parseSelection(field(object, QStringLiteral("selection")), &share.selection);
        if (!selectionError.ok()) {
            return selectionError;
        }
        share.expiresAt = parseIsoTime(optionalString(field(object, QStringLiteral("expiresAt"))));
        if (!share.expiresAt.isValid()) {
            return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
        }
        share.note = optionalString(field(object, QStringLiteral("note")));
        const QJsonValue saltValue = field(object, QStringLiteral("salt"));
        const QJsonValue hashValue = field(object, QStringLiteral("passwordHash"));
        if (!saltValue.isUndefined() && !saltValue.isNull() && !saltValue.isString()) {
            return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
        }
        if (!hashValue.isUndefined() && !hashValue.isNull() && !hashValue.isString()) {
            return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
        }
        if (saltValue.isString()) {
            share.salt = saltValue.toString();
        }
        if (hashValue.isString()) {
            share.passwordHash = hashValue.toString();
        }
        if (share.salt.has_value() != share.passwordHash.has_value()) {
            return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
        }
        const QJsonValue cancelledValue = field(object, QStringLiteral("cancelled"));
        if (!cancelledValue.isUndefined() && !cancelledValue.isBool()) {
            return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
        }
        share.cancelled = cancelledValue.toBool(false);
        loaded.shares.append(std::move(share));
    }
    const QJsonObject defaultsObject = defaultsValue.toObject();
    ShareError defaultsSelectionError = parseSelection(field(defaultsObject, QStringLiteral("selection")),
        &loaded.defaults.selection);
    if (!defaultsSelectionError.ok()) {
        return defaultsSelectionError;
    }
    const QJsonValue durationValue = field(defaultsObject, QStringLiteral("duration"));
    if (durationValue.isDouble()) {
        loaded.defaults.duration = durationValue.toInt(1);
    }
    loaded.defaults.unit = optionalString(field(defaultsObject, QStringLiteral("unit")));
    if (loaded.defaults.unit.isEmpty()) {
        loaded.defaults.unit = QStringLiteral("hours");
    }
    loaded.defaults.note = optionalString(field(defaultsObject, QStringLiteral("note")));
    const QJsonValue protectedValue = field(defaultsObject, QStringLiteral("protectedPassword"));
    if (protectedValue.isString()) {
        loaded.defaults.protectedPassword = protectedValue.toString();
    } else if (!protectedValue.isUndefined() && !protectedValue.isNull()) {
        return ShareError::failure(QStringLiteral("invalid_store"), QStringLiteral("分享记录损坏。"));
    }

    const QDateTime current = now();
    const qsizetype before = loaded.shares.size();
    loaded.shares.erase(std::remove_if(loaded.shares.begin(), loaded.shares.end(),
                            [&](const MaterialShare& share) { return share.expiresAt <= current; }),
        loaded.shares.end());
    if (loaded.shares.size() != before) {
        *changed = true;
    }
    *state = std::move(loaded);
    return {};
}

ShareError ShareStore::saveState(const State& state) const
{
    if (!QDir().mkpath(directory_)) {
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("无法创建分享记录目录。"));
    }
    QJsonArray shares;
    for (const MaterialShare& share : state.shares) {
        shares.append(share.toJson());
    }
    QJsonObject defaults{
        {QStringLiteral("selection"), state.defaults.selection.toJson()},
        {QStringLiteral("duration"), state.defaults.duration},
        {QStringLiteral("unit"), state.defaults.unit},
        {QStringLiteral("note"), state.defaults.note},
        {QStringLiteral("protectedPassword"),
            state.defaults.protectedPassword.has_value() ? QJsonValue(*state.defaults.protectedPassword)
                                                         : QJsonValue(QJsonValue::Null)},
    };
    const QJsonObject root{
        {QStringLiteral("version"), state.version},
        {QStringLiteral("shares"), shares},
        {QStringLiteral("defaults"), defaults},
    };
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QSaveFile file(path_);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("无法写入分享记录。"));
    }
    if (file.write(bytes) != bytes.size() || !file.flush()) {
        file.cancelWriting();
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("无法写入分享记录。"));
    }
    if (!file.commit()) {
        return ShareError::failure(QStringLiteral("io_error"), QStringLiteral("无法提交分享记录。"));
    }
    return {};
}

ShareError ShareStore::list(QVector<MaterialShare>* shares, ShareDefaults* defaults)
{
    QMutexLocker locker(&mutex_);
    State state;
    bool changed = false;
    if (ShareError error = loadState(&state, &changed); !error.ok()) {
        return error;
    }
    if (changed) {
        if (ShareError error = saveState(state); !error.ok()) {
            return error;
        }
    }
    if (shares != nullptr) {
        *shares = state.shares;
    }
    if (defaults != nullptr) {
        *defaults = state.defaults;
    }
    return {};
}

ShareError ShareStore::find(const QString& token, std::optional<MaterialShare>* share, bool includeCancelled)
{
    QMutexLocker locker(&mutex_);
    State state;
    bool changed = false;
    if (ShareError error = loadState(&state, &changed); !error.ok()) {
        return error;
    }
    if (changed) {
        if (ShareError error = saveState(state); !error.ok()) {
            return error;
        }
    }
    std::optional<MaterialShare> found;
    for (const MaterialShare& candidate : state.shares) {
        if (candidate.token == token && (includeCancelled || !candidate.cancelled)) {
            found = candidate;
            break;
        }
    }
    if (share != nullptr) {
        *share = found;
    }
    return {};
}

ShareError ShareStore::create(const ShareSelection& selection, int duration, const QString& unit, const QString& note,
    const QString& password, bool reusePassword, MaterialShare* created)
{
    if (duration <= 0 || (unit != QStringLiteral("minutes") && unit != QStringLiteral("hours"))
        || note.size() > 4000 || password.size() > 256) {
        return ShareError::failure(QStringLiteral("invalid_request"),
            QStringLiteral("请检查分享时长、密码和备注。"));
    }
    const qint64 lifetimeSeconds = static_cast<qint64>(duration)
        * (unit == QStringLiteral("hours") ? 3600LL : 60LL);
    QMutexLocker locker(&mutex_);
    State state;
    bool changed = false;
    if (ShareError error = loadState(&state, &changed); !error.ok()) {
        return error;
    }
    if (changed) {
        if (ShareError error = saveState(state); !error.ok()) {
            return error;
        }
    }
    const QDateTime current = now();
    if (lifetimeSeconds > static_cast<qint64>(std::numeric_limits<int>::max()) * 3600LL) {
        return ShareError::failure(QStringLiteral("invalid_request"), QStringLiteral("分享时长过长。"));
    }
    QDateTime expires = current.addSecs(lifetimeSeconds);
    if (!expires.isValid() || expires <= current) {
        return ShareError::failure(QStringLiteral("invalid_request"), QStringLiteral("分享时长过长。"));
    }

    QString secret;
    QString protectedForDefaults;
    if (reusePassword) {
        if (!state.defaults.protectedPassword.has_value()) {
            return ShareError::failure(QStringLiteral("invalid_request"),
                QStringLiteral("上次分享没有可沿用的密码。"));
        }
        ShareError unprotectError = protector_.unprotect(*state.defaults.protectedPassword, &secret);
        if (!unprotectError.ok()) {
            return unprotectError;
        }
        protectedForDefaults = *state.defaults.protectedPassword;
    } else {
        secret = password;
    }

    MaterialShare share;
    share.token = randomHex(kTokenBytes);
    share.selection = selection;
    share.expiresAt = expires;
    share.note = note;
    if (!secret.isEmpty()) {
        const QByteArray salt = randomBytes(kPasswordSaltBytes);
        const QByteArray hash = derivePassword(secret, salt, kPasswordIterations);
        share.salt = QString::fromLatin1(salt.toBase64());
        share.passwordHash = QString::fromLatin1(hash.toBase64());
        if (!reusePassword) {
            ShareError protectError = protector_.protect(secret, &protectedForDefaults);
            if (!protectError.ok()) {
                return protectError;
            }
            if (protectedForDefaults.isEmpty()) {
                return ShareError::failure(QStringLiteral("protect_failed"),
                    QStringLiteral("无法保护上次分享密码。"));
            }
        }
    }
    state.shares.append(share);
    state.defaults = ShareDefaults{selection, duration, unit, note,
        share.hasPassword() ? std::optional<QString>(protectedForDefaults) : std::nullopt};
    if (ShareError error = saveState(state); !error.ok()) {
        return error;
    }
    if (created != nullptr) {
        *created = share;
    }
    return {};
}

ShareError ShareStore::change(const QString& token, const QString& action,
    const std::optional<ShareSelection>& selection)
{
    QMutexLocker locker(&mutex_);
    State state;
    bool changed = false;
    if (ShareError error = loadState(&state, &changed); !error.ok()) {
        return error;
    }
    if (changed) {
        if (ShareError error = saveState(state); !error.ok()) {
            return error;
        }
    }
    qsizetype index = -1;
    for (qsizetype candidate = 0; candidate < state.shares.size(); ++candidate) {
        if (state.shares.at(candidate).token == token) {
            index = candidate;
            break;
        }
    }
    if (index < 0) {
        return ShareError::failure(QStringLiteral("not_found"), QStringLiteral("分享已过期或已删除。"));
    }
    MaterialShare share = state.shares.at(index);
    if (action == QStringLiteral("cancel")) {
        share.cancelled = true;
        state.shares[index] = share;
    } else if (action == QStringLiteral("delete")) {
        state.shares.removeAt(index);
    } else if (action == QStringLiteral("restore")) {
        share.cancelled = false;
        state.shares[index] = share;
    } else if (action == QStringLiteral("edit")) {
        if (share.cancelled || !selection.has_value()) {
            return ShareError::failure(QStringLiteral("invalid_request"),
                QStringLiteral("该分享无法执行此操作。"));
        }
        share.selection = *selection;
        state.shares[index] = share;
        if (index == state.shares.size() - 1) {
            state.defaults.selection = *selection;
        }
    } else {
        return ShareError::failure(QStringLiteral("invalid_request"), QStringLiteral("该分享无法执行此操作。"));
    }
    return saveState(state);
}

} // namespace cj::sharing
