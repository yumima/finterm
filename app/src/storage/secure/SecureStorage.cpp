#include "storage/secure/SecureStorage.h"

#include "core/config/AppIdentity.h"
#include "core/config/ProfileManager.h"
#include "core/logging/Logger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QSet>
#include <QSettings>

#include <optional>

// ── Platform-specific credential storage ──────────────────────────────────────
//
// Windows : Windows Credential Manager (DPAPI-backed, encrypted at rest)
// macOS   : Security.framework SecItem API (SecItemAdd/Update/CopyMatching)
// Linux   : libsecret / Secret Service when available (GNOME Keyring, KWallet
//           via the Secret Service compatibility layer), falling back to
//           XOR-obfuscated QSettings when libsecret is absent.
//           The XOR fallback is NOT cryptographically secure — it only stops
//           casual inspection. Build with libsecret-1-dev for production.

#ifdef Q_OS_WIN
// ORDER MATTERS — <windows.h> first: wincred.h/wincrypt.h use its types and
// macros (DECLSPEC_IMPORT, BOOL). Alphabetical order broke the Windows build.
// clang-format off
#    include <windows.h>
#    include <wincred.h>
#    include <wincrypt.h>
// clang-format on
#    pragma comment(lib, "Advapi32.lib")
#endif

#ifdef Q_OS_MAC
#    include <CoreFoundation/CoreFoundation.h>
#    include <Security/Security.h>
#endif

#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC)
#    include <QCryptographicHash>
#    include <QSettings>
#    include <QSysInfo>
#    ifdef FINTERM_HAVE_LIBSECRET
// glib's gio/gdbusintrospection.h declares a struct field named `signals`,
// which collides with Qt's `signals` macro (#define signals public) brought
// in via the precompiled header. Push/pop the macro around the libsecret
// include so the gio header parses cleanly. Required on GCC 13+/15+ where
// the parser is stricter.
#        pragma push_macro("signals")
#        undef signals
#        include <libsecret/secret.h>
#        pragma pop_macro("signals")
#    endif
#endif

static constexpr auto TAG = "SecureStorage";

// Where secrets are filed. The current identity, and the one older builds used
// — read only by SecureStorage::migrate_identity(), which moves them over.
struct KeyringIdentity {
    const char* service;       // keychain service / Secret Service schema / obfuscation seed
    const char* attr;          // Secret Service attribute holding the key name
    const wchar_t* win_prefix; // Credential Manager target prefix
    const char* settings_org;  // QSettings organization of the obfuscated fallback
};
static const KeyringIdentity kCurrentId{finterm::AppIdentity::kBundleId, "finterm-key", L"finterm/",
                                        finterm::AppIdentity::kOrg};
static const KeyringIdentity kLegacyId{finterm::AppIdentity::kBundleIdLegacy, "fincept-key", L"FinceptTerminal/",
                                       finterm::AppIdentity::kOrgLegacy};

namespace finterm {

QString SecureStorage::backend_name() {
#if defined(Q_OS_WIN)
    return QStringLiteral("Windows Credential Manager");
#elif defined(Q_OS_MAC)
    return QStringLiteral("macOS Keychain");
#elif defined(FINTERM_HAVE_LIBSECRET)
    return QStringLiteral("libsecret (Secret Service)");
#else
    return QStringLiteral("obfuscated file (NOT SECURE)");
#endif
}

SecureStorage& SecureStorage::instance() {
    static SecureStorage s;

#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC) && !defined(FINTERM_HAVE_LIBSECRET)
    // Warn once at startup when running on Linux without libsecret. Operators
    // should install libsecret-1-dev and rebuild for production deployments.
    static bool warned_once = false;
    if (!warned_once) {
        warned_once = true;
        LOG_WARN(TAG, "Linux credential storage is using XOR-obfuscated QSettings — "
                      "NOT cryptographically secure. Install libsecret-1-dev and rebuild "
                      "to enable the Secret Service (GNOME Keyring / KWallet) backend.");
    }
#endif

    return s;
}

// ─────────────────────────────────────────────────────────────────────────────
// Linux helpers
// ─────────────────────────────────────────────────────────────────────────────
#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC)

#    ifdef FINTERM_HAVE_LIBSECRET

// Schema describing the structure of secrets we store. The single attribute
// (KeyringIdentity::attr) holds the per-secret name (e.g. FRED_API_KEY) so we
// can look it up later without scanning the whole keyring.
//
// libsecret's SecretSchema has eight private trailing `reserved` /
// `reserved1`..`reserved7` slots that the documentation explicitly says
// to leave default-zeroed. Designated initializers express this clearly
// but gcc and clang still warn about the unnamed trailing fields
// (gcc: -Wmissing-field-initializers, gcc bug 39589 family; clang 19+:
// -Wmissing-designated-field-initializers; older clang: the gcc name).
// Suppress just here — it's not a bug we can fix on the libsecret side.
#        if defined(__clang__)
#            pragma clang diagnostic push
#            pragma clang diagnostic ignored "-Wmissing-field-initializers"
#            if __has_warning("-Wmissing-designated-field-initializers")
#                pragma clang diagnostic ignored "-Wmissing-designated-field-initializers"
#            endif
#        elif defined(__GNUC__)
#            pragma GCC diagnostic push
#            pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#        endif
static SecretSchema make_schema(const KeyringIdentity& id) {
    return SecretSchema{
        .name = id.service,
        .flags = SECRET_SCHEMA_NONE,
        .attributes =
            {
                {id.attr, SECRET_SCHEMA_ATTRIBUTE_STRING},
                {nullptr, SecretSchemaAttributeType(0)},
            },
    };
}
#        if defined(__clang__)
#            pragma clang diagnostic pop
#        elif defined(__GNUC__)
#            pragma GCC diagnostic pop
#        endif

static const SecretSchema* schema_for(const KeyringIdentity& id) {
    static const SecretSchema current = make_schema(kCurrentId);
    static const SecretSchema legacy = make_schema(kLegacyId);
    return &id == &kLegacyId ? &legacy : &current;
}

static bool default_collection_locked() {
    GError* err = nullptr;
    SecretService* service = secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, &err);
    if (err) {
        g_error_free(err);
        return true; // no reachable Secret Service is not "absent" either
    }
    SecretCollection* coll =
        secret_collection_for_alias_sync(service, SECRET_COLLECTION_DEFAULT, SECRET_COLLECTION_NONE, nullptr, &err);
    bool locked = false;
    if (err) {
        g_error_free(err);
        locked = true;
    } else if (coll) {
        locked = secret_collection_get_locked(coll);
        g_object_unref(coll);
    }
    g_object_unref(service);
    return locked;
}

#    else // XOR fallback helpers

// Derive a machine-unique obfuscation key from stable system identifiers.
// Not a secret — just prevents the file being readable at a glance.
static QByteArray machine_key(const KeyringIdentity& id) {
    const QString seed = QSysInfo::machineUniqueId() + QSysInfo::productType() + QLatin1String(id.service);
    return QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256);
}

static QByteArray xor_obfuscate(const QByteArray& data, const KeyringIdentity& id) {
    const QByteArray key = machine_key(id);
    QByteArray out;
    out.resize(data.size());
    for (int i = 0; i < data.size(); ++i)
        out[i] =
            static_cast<char>(static_cast<unsigned char>(data[i]) ^ static_cast<unsigned char>(key[i % key.size()]));
    return out;
}

#    endif // FINTERM_HAVE_LIBSECRET
#endif     // Linux helpers

// Every secret is namespaced by the active profile so a non-default `--profile`
// can neither read nor clear another profile's credentials. ProfileManager returns
// "" for the default profile — its keys stay un-prefixed, so existing credentials
// need no migration — and "profiles/<name>/" for custom profiles. This is applied
// here, centrally, rather than at the 80+ call sites.
static QString scoped_key(const QString& key) {
    return ProfileManager::instance().secure_key_prefix() + key;
}

// ─────────────────────────────────────────────────────────────────────────────
// store
// ─────────────────────────────────────────────────────────────────────────────

static Result<void> backend_store(const QString& key, const QString& value, const KeyringIdentity& id = kCurrentId) {
#ifdef Q_OS_WIN
    // Windows Credential Manager — DPAPI-encrypted, user-scoped
    std::wstring target = id.win_prefix + key.toStdWString();
    QByteArray data = value.toUtf8();

    CREDENTIALW cred = {};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(target.c_str());
    cred.CredentialBlobSize = static_cast<DWORD>(data.size());
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(data.data());
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;

    if (!CredWriteW(&cred, 0)) {
        LOG_ERROR(TAG, "CredWriteW failed for key: " + key);
        return Result<void>::err("Failed to store credential");
    }
    return Result<void>::ok();

#elif defined(Q_OS_MAC)
    // macOS Keychain via modern SecItem API. Try SecItemUpdate first; if no
    // existing item, fall through to SecItemAdd. Any other status is logged
    // (it indicates a real Keychain problem we don't want to silently mask
    // by overwriting with Add).
    const QByteArray svc_bytes = QByteArray(id.service);
    const QByteArray acct_bytes = key.toUtf8();
    const QByteArray data_bytes = value.toUtf8();

    CFStringRef service = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(svc_bytes.constData()),
                                                  svc_bytes.size(), kCFStringEncodingUTF8, false);
    CFStringRef account = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(acct_bytes.constData()),
                                                  acct_bytes.size(), kCFStringEncodingUTF8, false);
    CFDataRef secret_data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(data_bytes.constData()),
                                         static_cast<CFIndex>(data_bytes.size()));

    const void* find_keys[] = {kSecClass, kSecAttrService, kSecAttrAccount};
    const void* find_vals[] = {kSecClassGenericPassword, service, account};
    CFDictionaryRef find_query = CFDictionaryCreate(nullptr, find_keys, find_vals, 3, &kCFTypeDictionaryKeyCallBacks,
                                                    &kCFTypeDictionaryValueCallBacks);

    const void* upd_keys[] = {kSecValueData};
    const void* upd_vals[] = {secret_data};
    CFDictionaryRef upd_attrs = CFDictionaryCreate(nullptr, upd_keys, upd_vals, 1, &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);

    OSStatus status = SecItemUpdate(find_query, upd_attrs);
    CFRelease(upd_attrs);

    if (status == errSecItemNotFound) {
        // No existing item — add a new one.
        const void* add_keys[] = {kSecClass, kSecAttrService, kSecAttrAccount, kSecValueData};
        const void* add_vals[] = {kSecClassGenericPassword, service, account, secret_data};
        CFDictionaryRef add_attrs = CFDictionaryCreate(nullptr, add_keys, add_vals, 4, &kCFTypeDictionaryKeyCallBacks,
                                                       &kCFTypeDictionaryValueCallBacks);
        status = SecItemAdd(add_attrs, nullptr);
        CFRelease(add_attrs);
    } else if (status != errSecSuccess) {
        // Update returned an unexpected status — log it. Do NOT fall through
        // to Add: if the item exists but Update is rejected (ACL, locked
        // keychain, etc.) the right answer is to surface the failure, not
        // create a duplicate item.
        LOG_WARN(TAG, QString("SecItemUpdate returned unexpected OSStatus %1 for key %2").arg(status).arg(key));
    }

    CFRelease(find_query);
    CFRelease(secret_data);
    CFRelease(account);
    CFRelease(service);

    if (status != errSecSuccess) {
        LOG_ERROR(TAG, QString("Keychain store failed (OSStatus %1) for key: %2").arg(status).arg(key));
        return Result<void>::err("Failed to store in Keychain");
    }
    return Result<void>::ok();

#else
#    ifdef FINTERM_HAVE_LIBSECRET
    // Linux — Secret Service (GNOME Keyring / KWallet compatibility layer).
    GError* err = nullptr;
    const QByteArray key_bytes = key.toUtf8();
    const QByteArray val_bytes = value.toUtf8();
    const QByteArray label = ("finterm: " + key).toUtf8();

    secret_password_store_sync(schema_for(id), SECRET_COLLECTION_DEFAULT, label.constData(), val_bytes.constData(),
                               nullptr, &err, id.attr, key_bytes.constData(), nullptr);

    if (err) {
        QString msg = QString::fromUtf8(err->message);
        g_error_free(err);
        LOG_ERROR(TAG, "libsecret store failed for key " + key + ": " + msg);
        return Result<void>::err("Failed to store in Secret Service: " + msg.toStdString());
    }
    return Result<void>::ok();

#    else
    // XOR-obfuscated QSettings fallback — NOT cryptographically secure.
    QSettings s(id.settings_org, AppIdentity::kAppSecure);
    const QByteArray obfuscated = xor_obfuscate(value.toUtf8(), id).toBase64();
    s.setValue("secure/" + key, QString::fromLatin1(obfuscated));
    return Result<void>::ok();
#    endif
#endif
}

// ─────────────────────────────────────────────────────────────────────────────
// retrieve
// ─────────────────────────────────────────────────────────────────────────────

static Result<QString> backend_retrieve(const QString& key, const KeyringIdentity& id = kCurrentId) {
#ifdef Q_OS_WIN
    std::wstring target = id.win_prefix + key.toStdWString();
    PCREDENTIALW cred = nullptr;

    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred)) {
        // Only a genuinely absent item is "Not found" (see is_not_found);
        // any other failure must not be mistaken for an unset key.
        if (GetLastError() == ERROR_NOT_FOUND)
            return Result<QString>::err("Not found");
        return Result<QString>::err("Credential Manager read failed");
    }

    QString value = QString::fromUtf8(reinterpret_cast<const char*>(cred->CredentialBlob),
                                      static_cast<int>(cred->CredentialBlobSize));
    CredFree(cred);
    return Result<QString>::ok(value);

#elif defined(Q_OS_MAC)
    const QByteArray svc_bytes = QByteArray(id.service);
    const QByteArray acct_bytes = key.toUtf8();

    CFStringRef service = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(svc_bytes.constData()),
                                                  svc_bytes.size(), kCFStringEncodingUTF8, false);
    CFStringRef account = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(acct_bytes.constData()),
                                                  acct_bytes.size(), kCFStringEncodingUTF8, false);

    const void* keys[] = {kSecClass, kSecAttrService, kSecAttrAccount, kSecReturnData, kSecMatchLimit};
    const void* vals[] = {kSecClassGenericPassword, service, account, kCFBooleanTrue, kSecMatchLimitOne};
    CFDictionaryRef query =
        CFDictionaryCreate(nullptr, keys, vals, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

    CFTypeRef result_ref = nullptr;
    OSStatus status = SecItemCopyMatching(query, &result_ref);
    CFRelease(query);
    CFRelease(account);
    CFRelease(service);

    if (status == errSecItemNotFound)
        return Result<QString>::err("Not found");
    if (status != errSecSuccess || !result_ref) {
        // Locked keychain, denied access, … — a failure, not an absence.
        return Result<QString>::err("Keychain read failed (OSStatus " + std::to_string(status) + ")");
    }

    CFDataRef data = static_cast<CFDataRef>(result_ref);
    QString value = QString::fromUtf8(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                                      static_cast<int>(CFDataGetLength(data)));
    CFRelease(result_ref);
    return Result<QString>::ok(value);

#else
#    ifdef FINTERM_HAVE_LIBSECRET
    GError* err = nullptr;
    const QByteArray key_bytes = key.toUtf8();

    gchar* password =
        secret_password_lookup_sync(schema_for(id), nullptr, &err, id.attr, key_bytes.constData(), nullptr);

    if (err) {
        QString msg = QString::fromUtf8(err->message);
        g_error_free(err);
        return Result<QString>::err("libsecret lookup failed: " + msg.toStdString());
    }
    if (!password) {
        // A lookup against a LOCKED collection whose unlock prompt was
        // dismissed also returns NULL without an error. That is "cannot read
        // right now", not "absent" — callers that treat absent as empty would
        // otherwise save a blank over the real secret.
        if (default_collection_locked())
            return Result<QString>::err("Keyring locked");
        return Result<QString>::err("Not found");
    }

    QString value = QString::fromUtf8(password);
    secret_password_free(password);
    return Result<QString>::ok(value);

#    else
    QSettings s(id.settings_org, AppIdentity::kAppSecure);
    QVariant v = s.value("secure/" + key);
    if (!v.isValid())
        return Result<QString>::err("Not found");

    const QByteArray raw = QByteArray::fromBase64(v.toString().toLatin1());
    if (raw.isEmpty())
        return Result<QString>::err("Not found");
    return Result<QString>::ok(QString::fromUtf8(xor_obfuscate(raw, id)));
#    endif
#endif
}

// ─────────────────────────────────────────────────────────────────────────────
// remove
// ─────────────────────────────────────────────────────────────────────────────

static Result<void> backend_remove(const QString& key, const KeyringIdentity& id = kCurrentId) {
#ifdef Q_OS_WIN
    std::wstring target = id.win_prefix + key.toStdWString();
    if (!CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND) {
        return Result<void>::err("Failed to delete credential");
    }
    return Result<void>::ok();

#elif defined(Q_OS_MAC)
    const QByteArray svc_bytes = QByteArray(id.service);
    const QByteArray acct_bytes = key.toUtf8();

    CFStringRef service = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(svc_bytes.constData()),
                                                  svc_bytes.size(), kCFStringEncodingUTF8, false);
    CFStringRef account = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(acct_bytes.constData()),
                                                  acct_bytes.size(), kCFStringEncodingUTF8, false);

    const void* keys[] = {kSecClass, kSecAttrService, kSecAttrAccount};
    const void* vals[] = {kSecClassGenericPassword, service, account};
    CFDictionaryRef query =
        CFDictionaryCreate(nullptr, keys, vals, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

    const OSStatus del_status = SecItemDelete(query);
    CFRelease(query);
    CFRelease(account);
    CFRelease(service);
    if (del_status != errSecSuccess && del_status != errSecItemNotFound)
        return Result<void>::err("Keychain delete failed (OSStatus " + std::to_string(del_status) + ")");
    return Result<void>::ok();

#else
#    ifdef FINTERM_HAVE_LIBSECRET
    GError* err = nullptr;
    const QByteArray key_bytes = key.toUtf8();

    secret_password_clear_sync(schema_for(id), nullptr, &err, id.attr, key_bytes.constData(), nullptr);

    // An absent item is not an error (clear returns FALSE without setting
    // err); a set err means the Secret Service itself failed, and a caller
    // that then drops its plaintext copy would lose track of the secret.
    if (err) {
        const std::string msg = err->message;
        g_error_free(err);
        return Result<void>::err("libsecret delete failed: " + msg);
    }
    return Result<void>::ok();

#    else
    QSettings s(id.settings_org, AppIdentity::kAppSecure);
    s.remove("secure/" + key);
    return Result<void>::ok();
#    endif
#endif
}

// ─────────────────────────────────────────────────────────────────────────────
// In-memory cache over the backend
// ─────────────────────────────────────────────────────────────────────────────
//
// Every Python subprocess is started with the whole credential catalogue
// injected (PythonRunner::build_python_env: ~145 keys), and that runs on the
// GUI thread. On Linux each uncached lookup is a synchronous Secret Service
// D-Bus round trip, and a miss costs a second one (default_collection_locked).
// Measured at 750-1000 ms per Python launch. During startup or a news fetch,
// launches arrive back to back and hold the event loop for seconds. The UI
// freezes, and pending QNetworkReplies make no progress until their transfer
// timeouts fire (30 of 55 news feeds timed out together at exactly 8 s).
//
// So values are cached by scoped key, and absences too. Errors (locked or
// unreachable keyring) are never cached, so they are retried. On libsecret
// the first lookup lists every item with its secret in one search, which
// makes the catalogue sweep D-Bus-free from then on. One mutex serializes all
// keyring access through this class, so a lookup can't race a store and cache
// a stale value.
//
// The cache only sees writes made through this process. Another process
// editing this profile's keyring entries (secret-tool, a second instance on
// the same profile) shows up after a restart.
namespace {

struct SecretCache {
    QMutex mutex;
    QHash<QString, QString> values; // scoped key -> value
    QSet<QString> absent;           // scoped keys known not to exist
    bool complete = false;          // values holds every item: a miss is "Not found"
    bool preload_tried = false;
};

SecretCache& secret_cache() {
    static SecretCache c;
    return c;
}

const Result<QString> kNotFound = Result<QString>::err("Not found");

#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC) && defined(FINTERM_HAVE_LIBSECRET)
// One Secret Service search returning every finterm item with its secret.
// Leaves the cache incomplete (per-key lookups take over) if the search fails
// or any item's secret could not be read, e.g. a collection that stayed locked.
void preload_all(SecretCache& c) {
    GError* err = nullptr;
    const int flags = SECRET_SEARCH_ALL | SECRET_SEARCH_UNLOCK | SECRET_SEARCH_LOAD_SECRETS;
    GList* items = secret_password_search_sync(schema_for(kCurrentId), static_cast<SecretSearchFlags>(flags), nullptr,
                                               &err, nullptr);
    if (err) {
        LOG_WARN(TAG, QString("libsecret preload failed, using per-key lookups: ") + QString::fromUtf8(err->message));
        g_error_free(err);
        return;
    }
    QHash<QString, QString> loaded;
    bool all_read = true;
    for (GList* l = items; l; l = l->next) {
        auto* retrievable = SECRET_RETRIEVABLE(l->data);
        GHashTable* attrs = secret_retrievable_get_attributes(retrievable);
        const auto* raw = static_cast<const gchar*>(g_hash_table_lookup(attrs, kCurrentId.attr));
        const QString key = raw ? QString::fromUtf8(raw) : QString();
        g_hash_table_unref(attrs);
        if (key.isEmpty())
            continue;
        SecretValue* value = SECRET_IS_ITEM(l->data) ? secret_item_get_secret(SECRET_ITEM(l->data)) : nullptr;
        if (!value) {
            all_read = false;
            continue;
        }
        loaded.insert(key, QString::fromUtf8(secret_value_get_text(value)));
        secret_value_unref(value);
    }
    g_list_free_full(items, g_object_unref);
    // Partial reads still go in: each value is genuine. Only "complete" is withheld.
    for (auto it = loaded.cbegin(); it != loaded.cend(); ++it)
        c.values.insert(it.key(), it.value());
    c.complete = all_read;
}
#else
void preload_all(SecretCache&) {} // Credential Manager / Keychain lookups are local and fast
#endif

// After a failed write the keyring may or may not hold the key, so the cache
// must stop answering for it. Dropping it from `values` alone is not enough:
// with `complete` set, a miss would then be reported as "Not found", and
// callers that read absent as empty would show a blank, and possibly save
// one, over a secret that is still there.
void forget(SecretCache& c, const QString& key) {
    c.values.remove(key);
    c.absent.remove(key);
    c.complete = false;
}

} // namespace

Result<void> SecureStorage::store(const QString& key_in, const QString& value) {
    const QString key = scoped_key(key_in);
    auto& c = secret_cache();
    QMutexLocker lock(&c.mutex);
    auto r = backend_store(key, value);
    if (r.is_ok()) {
        c.values.insert(key, value);
        c.absent.remove(key);
    } else {
        forget(c, key);
    }
    return r;
}

Result<QString> SecureStorage::retrieve(const QString& key_in) {
    const QString key = scoped_key(key_in);
    auto& c = secret_cache();
    QMutexLocker lock(&c.mutex);
    if (!c.preload_tried) {
        c.preload_tried = true;
        preload_all(c);
    }
    if (const auto it = c.values.constFind(key); it != c.values.constEnd())
        return Result<QString>::ok(it.value());
    if (c.complete || c.absent.contains(key))
        return kNotFound;
    auto r = backend_retrieve(key);
    if (r.is_ok())
        c.values.insert(key, r.value());
    else if (is_not_found(r))
        c.absent.insert(key);
    return r;
}

Result<void> SecureStorage::remove(const QString& key_in) {
    const QString key = scoped_key(key_in);
    auto& c = secret_cache();
    QMutexLocker lock(&c.mutex);
    auto r = backend_remove(key);
    if (r.is_ok()) {
        c.values.remove(key);
        c.absent.insert(key);
    } else {
        forget(c, key);
    }
    return r;
}

bool SecureStorage::is_not_found(const Result<QString>& r) {
    // Every backend returns exactly "Not found" for an absent item and a
    // different message for any failure.
    return r.is_err() && r.error() == "Not found";
}

Result<QString> SecureStorage::retrieve_migrating(const QString& key, const QString& legacy_key) {
    auto cur = retrieve(key);
    if (cur.is_err() && !is_not_found(cur))
        return cur; // keyring unavailable: report it, never migrate over it
    auto legacy = retrieve(legacy_key);
    if (legacy.is_err() && !is_not_found(legacy))
        return legacy; // could not read the old id: not done, retry later
    const bool have_legacy = legacy.is_ok() && !legacy.value().isEmpty();
    if (cur.is_ok() && !cur.value().isEmpty()) {
        // Canonical already set: the old id is a stale, invisible duplicate.
        if (have_legacy) {
            auto rm = remove(legacy_key);
            if (rm.is_err())
                return Result<QString>::err(rm.error());
        }
        return cur;
    }
    if (!have_legacy)
        return cur; // nothing anywhere
    auto st = store(key, legacy.value());
    if (st.is_err())
        return Result<QString>::err(st.error()); // keep the legacy copy; retry later
    auto rm = remove(legacy_key);
    if (rm.is_err())
        return Result<QString>::err(rm.error());
    return legacy;
}

void SecureStorage::migrate_legacy_ids() {
    // Once per profile: after it runs nothing writes the legacy ids again,
    // so repeating it would only cost keyring round-trips on every launch.
    QSettings flags(AppIdentity::kOrg, AppIdentity::kApp);
    // v2: adds the contact-email rename (v1 pairs are re-checked — a no-op
    // once moved, one keyring read each).
    const QString flag = QStringLiteral("migration/secure_legacy_ids_v2/") + ProfileManager::instance().active();
    if (flags.value(flag).toBool())
        return;
    static const char* const kLegacy[][2] = {
        {"DATABENTO_API_KEY", "databento.api_key"},
        // The SEC/FINRA/OSM contact, stored under the old product prefix.
        {"FINTERM_CONTACT_EMAIL", "FINCEPT_CONTACT_EMAIL"},
        {"FINANCIAL_DATASETS_API_KEY", "mcp.tools.financial-datasets"},
    };
    bool all_ok = true;
    for (const auto& pair : kLegacy) {
        const auto r = retrieve_migrating(QString::fromLatin1(pair[0]), QString::fromLatin1(pair[1]));
        if (r.is_err() && !is_not_found(r))
            all_ok = false; // keyring unavailable — try again next launch
    }
    if (all_ok)
        flags.setValue(flag, true);
}

namespace {

// Every secret filed under identity `id`, across all profiles (raw,
// scoped names) — with its value where the backend hands it over in the same
// call (Secret Service, Credential Manager), so a large keyring is one round
// trip, not one per key. An error when the backend could not be searched —
// distinct from an empty list, so a locked keyring is retried, not marked done.
struct LegacyEntry {
    QString key;
    std::optional<QString> value; // nullopt: read it with backend_retrieve
};

Result<QList<LegacyEntry>> entries_of(const KeyringIdentity& id) {
    QList<LegacyEntry> out;
#if defined(Q_OS_WIN)
    const std::wstring filter = std::wstring(id.win_prefix) + L"*";
    DWORD count = 0;
    PCREDENTIALW* creds = nullptr;
    if (!CredEnumerateW(filter.c_str(), 0, &count, &creds)) {
        if (GetLastError() == ERROR_NOT_FOUND)
            return Result<QList<LegacyEntry>>::ok(out);
        return Result<QList<LegacyEntry>>::err("Credential Manager enumerate failed");
    }
    const size_t prefix_len = std::wcslen(id.win_prefix);
    for (DWORD i = 0; i < count; ++i) {
        const std::wstring target = creds[i]->TargetName ? creds[i]->TargetName : L"";
        if (target.size() <= prefix_len)
            continue;
        const QString value = QString::fromUtf8(reinterpret_cast<const char*>(creds[i]->CredentialBlob),
                                                static_cast<int>(creds[i]->CredentialBlobSize));
        out.append({QString::fromStdWString(target.substr(prefix_len)), value});
    }
    CredFree(creds);
#elif defined(Q_OS_MAC)
    const QByteArray svc_bytes(id.service);
    CFStringRef service = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(svc_bytes.constData()),
                                                  svc_bytes.size(), kCFStringEncodingUTF8, false);
    const void* keys[] = {kSecClass, kSecAttrService, kSecReturnAttributes, kSecMatchLimit};
    const void* vals[] = {kSecClassGenericPassword, service, kCFBooleanTrue, kSecMatchLimitAll};
    CFDictionaryRef query =
        CFDictionaryCreate(nullptr, keys, vals, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFTypeRef result = nullptr;
    const OSStatus status = SecItemCopyMatching(query, &result);
    CFRelease(query);
    CFRelease(service);
    if (status == errSecItemNotFound)
        return Result<QList<LegacyEntry>>::ok(out);
    if (status != errSecSuccess || !result)
        return Result<QList<LegacyEntry>>::err("Keychain search failed (OSStatus " + std::to_string(status) + ")");
    const auto items = static_cast<CFArrayRef>(result);
    for (CFIndex i = 0; i < CFArrayGetCount(items); ++i) {
        const auto attrs = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(items, i));
        const auto account = static_cast<CFStringRef>(CFDictionaryGetValue(attrs, kSecAttrAccount));
        if (!account)
            continue;
        char buf[1024];
        if (CFStringGetCString(account, buf, sizeof(buf), kCFStringEncodingUTF8))
            out.append({QString::fromUtf8(buf), std::nullopt}); // Keychain reads are local and fast
    }
    CFRelease(result);
#elif defined(FINTERM_HAVE_LIBSECRET)
    GError* err = nullptr;
    const int flags = SECRET_SEARCH_ALL | SECRET_SEARCH_UNLOCK | SECRET_SEARCH_LOAD_SECRETS;
    GList* items =
        secret_password_search_sync(schema_for(id), static_cast<SecretSearchFlags>(flags), nullptr, &err, nullptr);
    if (err) {
        const std::string msg = err->message;
        g_error_free(err);
        return Result<QList<LegacyEntry>>::err("libsecret search failed: " + msg);
    }
    for (GList* l = items; l; l = l->next) {
        GHashTable* attrs = secret_retrievable_get_attributes(SECRET_RETRIEVABLE(l->data));
        const auto* raw = static_cast<const gchar*>(g_hash_table_lookup(attrs, id.attr));
        const QString key = raw ? QString::fromUtf8(raw) : QString();
        g_hash_table_unref(attrs);
        if (key.isEmpty())
            continue;
        SecretValue* value = SECRET_IS_ITEM(l->data) ? secret_item_get_secret(SECRET_ITEM(l->data)) : nullptr;
        if (value) {
            out.append({key, QString::fromUtf8(secret_value_get_text(value))});
            secret_value_unref(value);
        } else {
            out.append({key, std::nullopt}); // not loaded (still locked?) — per-key read decides
        }
    }
    g_list_free_full(items, g_object_unref);
#else
    QSettings s(id.settings_org, AppIdentity::kAppSecure);
    s.beginGroup(QStringLiteral("secure"));
    for (const QString& key : s.allKeys())
        out.append({key, std::nullopt}); // a local file: per-key decode is cheap
#endif
    return Result<QList<LegacyEntry>>::ok(out);
}

// Keys already filed under the current identity, in one search where the
// backend can list (Secret Service); nullopt elsewhere — ask per key.
std::optional<QSet<QString>> current_keys() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC) && defined(FINTERM_HAVE_LIBSECRET)
    GError* err = nullptr;
    GList* items = secret_password_search_sync(schema_for(kCurrentId), SECRET_SEARCH_ALL, nullptr, &err, nullptr);
    if (err) {
        g_error_free(err);
        return std::nullopt;
    }
    QSet<QString> out;
    for (GList* l = items; l; l = l->next) {
        GHashTable* attrs = secret_retrievable_get_attributes(SECRET_RETRIEVABLE(l->data));
        if (const auto* raw = static_cast<const gchar*>(g_hash_table_lookup(attrs, kCurrentId.attr)))
            out.insert(QString::fromUtf8(raw));
        g_hash_table_unref(attrs);
    }
    g_list_free_full(items, g_object_unref);
    return out;
#else
    return std::nullopt;
#endif
}

} // namespace

void SecureStorage::migrate_identity() {
    QSettings flags(AppIdentity::kOrg, AppIdentity::kApp);
    const QString flag = QStringLiteral("migration/secure_identity_v1");
    if (flags.value(flag).toBool())
        return;

    auto& c = secret_cache();
    QMutexLocker lock(&c.mutex);
#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC) && !defined(FINTERM_HAVE_LIBSECRET)
    // The obfuscated-file store an even older build kept under kAppSecureLegacy:
    // fold whatever it has that the legacy store lacks into that store first,
    // so this one pass moves both (the legacy store wins on a clash).
    {
        QSettings older(kLegacyId.settings_org, AppIdentity::kAppSecureLegacy);
        older.setFallbacksEnabled(false);
        const QStringList older_keys = older.allKeys();
        if (!older_keys.isEmpty()) {
            QSettings legacy(kLegacyId.settings_org, AppIdentity::kAppSecure);
            legacy.setFallbacksEnabled(false);
            for (const QString& k : older_keys)
                if (!legacy.contains(k))
                    legacy.setValue(k, older.value(k));
            legacy.sync();
            if (legacy.status() != QSettings::NoError)
                return; // keep both; retry next launch
            const QFileInfo file(older.fileName());
            older.clear();
            older.sync();
            if (file.isFile())
                QFile::remove(file.absoluteFilePath());
        }
    }
#endif
    const auto listed = entries_of(kLegacyId);
    if (listed.is_err()) {
        LOG_WARN(TAG, "credential move deferred: " + QString::fromStdString(listed.error()));
        return; // keyring unavailable — try again next launch
    }
    const std::optional<QSet<QString>> existing = listed.value().isEmpty() ? QSet<QString>{} : current_keys();
    bool all_ok = true;
    int moved = 0;
    for (const LegacyEntry& e : listed.value()) {
        QString value;
        if (e.value) {
            value = *e.value;
        } else {
            const auto old = backend_retrieve(e.key, kLegacyId);
            if (is_not_found(old))
                continue;
            if (old.is_err()) {
                all_ok = false;
                continue;
            }
            value = old.value();
        }
        bool have_current;
        if (existing) {
            have_current = existing->contains(e.key);
        } else {
            const auto cur = backend_retrieve(e.key, kCurrentId);
            if (cur.is_err() && !is_not_found(cur)) {
                all_ok = false; // cannot tell whether it is set: never write over it
                continue;
            }
            have_current = cur.is_ok();
        }
        if (!have_current) {
            if (backend_store(e.key, value, kCurrentId).is_err()) {
                all_ok = false; // keep the old copy; retry next launch
                continue;
            }
            ++moved;
        }
        // Set under the current identity (just now, or already): the old copy
        // is a stale duplicate.
        if (backend_remove(e.key, kLegacyId).is_err())
            all_ok = false;
    }
#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC) && !defined(FINTERM_HAVE_LIBSECRET)
    if (all_ok) {
        QSettings old_store(kLegacyId.settings_org, AppIdentity::kAppSecure);
        if (old_store.allKeys().isEmpty()) {
            const QFileInfo file(old_store.fileName());
            if (file.isFile()) {
                QFile::remove(file.absoluteFilePath());
                QDir().rmdir(file.absolutePath()); // only if now empty
            }
        }
    }
#endif
    // Anything cached so far was read before the move.
    c.values.clear();
    c.absent.clear();
    c.complete = false;
    c.preload_tried = false;
    if (moved > 0)
        LOG_INFO(TAG, QString("moved %1 credential(s) to the current keyring identity").arg(moved));
    if (all_ok)
        flags.setValue(flag, true);
}

Result<int> SecureStorage::remove_all_in_profile(const QString& backup_tag) {
    const auto listed = entries_of(kCurrentId);
    if (listed.is_err())
        return Result<int>::err(listed.error());
    const QString scope = ProfileManager::instance().secure_key_prefix();
    auto& c = secret_cache();
    QMutexLocker lock(&c.mutex);
    int removed = 0;
    std::string failed;
    for (const LegacyEntry& e : listed.value()) {
        // The default profile has no prefix: its keys are those outside profiles/.
        const bool in_scope = scope.isEmpty() ? !e.key.startsWith(QLatin1String("profiles/")) : e.key.startsWith(scope);
        if (!in_scope)
            continue;
        const QString rest = e.key.mid(scope.size());
        if (rest.startsWith(QLatin1String("pre-reset-")))
            continue; // an earlier fresh start's backup
        if (!backup_tag.isEmpty()) {
            const auto value = e.value ? Result<QString>::ok(*e.value) : backend_retrieve(e.key);
            if (value.is_err() || backend_store(scope + backup_tag + QLatin1Char('/') + rest, value.value()).is_err()) {
                failed = "could not back up " + e.key.toStdString() + " (left in place)";
                continue;
            }
        }
        if (backend_remove(e.key).is_ok())
            ++removed;
        else
            failed = "could not remove " + e.key.toStdString();
    }
    // Start the cache over: it answered for keys that are gone now.
    c.values.clear();
    c.absent.clear();
    c.complete = false;
    c.preload_tried = false;
    LOG_INFO(TAG, QString("removed %1 credential(s) of this profile").arg(removed));
    if (!failed.empty())
        return Result<int>::err(failed);
    return Result<int>::ok(removed);
}

Result<int> SecureStorage::remove_everything() {
    int removed = 0;
    std::string failed;
    for (const KeyringIdentity* id : {&kCurrentId, &kLegacyId}) {
        const auto listed = entries_of(*id);
        if (listed.is_err()) {
            failed = listed.error(); // said, and the rest still done (the cache too)
            continue;
        }
        for (const LegacyEntry& e : listed.value()) {
            if (backend_remove(e.key, *id).is_ok())
                ++removed;
            else
                failed = "could not remove " + e.key.toStdString();
        }
    }
    auto& c = secret_cache();
    {
        QMutexLocker lock(&c.mutex);
        c.values.clear();
        c.absent.clear();
        c.complete = false;
        c.preload_tried = false;
    }
    LOG_INFO(TAG, QString("removed every saved key (%1)").arg(removed));
    if (!failed.empty())
        return Result<int>::err(failed);
    return Result<int>::ok(removed);
}

bool SecureStorage::can_enumerate() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC) && defined(FINTERM_HAVE_LIBSECRET)
    return true;
#else
    return false;
#endif
}

Result<QStringList> SecureStorage::list_keys(const QString& prefix) {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MAC) && defined(FINTERM_HAVE_LIBSECRET)
    QMutexLocker lock(&secret_cache().mutex); // serialized with every other keyring call
    QStringList out;
    const QString scope = ProfileManager::instance().secure_key_prefix();
    GError* err = nullptr;
    GList* items = secret_password_search_sync(schema_for(kCurrentId), SECRET_SEARCH_ALL, nullptr, &err, nullptr);
    if (err) {
        const std::string msg = err->message;
        g_error_free(err);
        LOG_WARN(TAG, QString("libsecret search failed: ") + QString::fromStdString(msg));
        return Result<QStringList>::err("libsecret search failed: " + msg);
    }
    for (GList* l = items; l; l = l->next) {
        GHashTable* attrs = secret_retrievable_get_attributes(SECRET_RETRIEVABLE(l->data));
        const auto* raw = static_cast<const gchar*>(g_hash_table_lookup(attrs, kCurrentId.attr));
        if (raw) {
            const QString full = QString::fromUtf8(raw);
            // The default profile has no scope prefix, so its keys must not
            // swallow other profiles' "profiles/<name>/…" entries.
            const bool in_scope =
                scope.isEmpty() ? !full.startsWith(QLatin1String("profiles/")) : full.startsWith(scope);
            if (in_scope) {
                const QString key = full.mid(scope.size());
                // A fresh start's backups are not stored credentials.
                if (key.startsWith(prefix) && !key.startsWith(QLatin1String("pre-reset-")))
                    out.append(key);
            }
        }
        g_hash_table_unref(attrs);
    }
    g_list_free_full(items, g_object_unref);
    out.sort();
    return Result<QStringList>::ok(out);
#else
    Q_UNUSED(prefix);
    return Result<QStringList>::err("this keyring backend cannot list its entries");
#endif
}

} // namespace finterm
