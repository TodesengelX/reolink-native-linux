#include "CredentialStore.h"

#include "Log.h"

// glib's GDBus headers have struct members named "signals"; Qt's signals
// macro (== public) breaks them. This file uses no Qt signals — drop the macro.
#undef signals
#include <libsecret/secret.h>

#include <QFile>
#include <QMutex>

namespace rl {

namespace {
bool secretsOwned(GDBusConnection *bus)
{
    GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                              "org.freedesktop.DBus", "NameHasOwner",
                                              g_variant_new("(s)", "org.freedesktop.secrets"),
                                              G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 2000,
                                              nullptr, nullptr);
    if (!r)
        return false;
    gboolean owned = FALSE;
    g_variant_get(r, "(b)", &owned);
    g_variant_unref(r);
    return owned;
}

// The process holding org.freedesktop.secrets, for the log.
QString secretsOwnerName(GDBusConnection *bus)
{
    GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                              "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                                              g_variant_new("(s)", "org.freedesktop.secrets"),
                                              G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 2000,
                                              nullptr, nullptr);
    if (!r)
        return QStringLiteral("unknown");
    guint32 pid = 0;
    g_variant_get(r, "(u)", &pid);
    g_variant_unref(r);
    QFile comm(QStringLiteral("/proc/%1/comm").arg(pid));
    const QString name = comm.open(QIODevice::ReadOnly) ? QString::fromUtf8(comm.readAll()).trimmed() : QString();
    return QStringLiteral("%1 (pid %2)").arg(name.isEmpty() ? QStringLiteral("?") : name).arg(pid);
}
} // namespace

// Use the desktop's own keyring. Only gnome-keyring installs a D-Bus
// activation file for org.freedesktop.secrets; KDE's KWallet Secret Service
// (ksecretd) claims the name only once something starts it, through
// org.kde.secretservicecompat. Without this, an app that asks before Plasma
// has started ksecretd (this one, autostarted at login) makes D-Bus start
// gnome-keyring instead, when both are installed, and the passwords saved in
// KWallet "disappear" for that session. So on KDE, when nobody holds the
// name yet, start KWallet's service and give it a moment to claim it.
// Anywhere else libsecret's own activation already picks the default.
static void ensureDesktopKeyring()
{
    static QMutex mutex;
    static bool logged = false;
    QMutexLocker lock(&mutex);
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus)
        return;
    if (!secretsOwned(bus)) {
        const QByteArray desktop = qgetenv("XDG_CURRENT_DESKTOP");
        if (desktop.contains("KDE")) {
            GError *error = nullptr;
            GVariant *r = g_dbus_connection_call_sync(
                bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                "StartServiceByName", g_variant_new("(su)", "org.kde.secretservicecompat", 0u),
                G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, &error);
            if (r) {
                g_variant_unref(r);
                for (int i = 0; i < 30 && !secretsOwned(bus); ++i)
                    g_usleep(100 * 1000);
            } else if (error) {
                qCInfo(lcCore) << "KWallet Secret Service not started:" << error->message;
                g_error_free(error);
            }
        }
    }
    if (!logged && secretsOwned(bus)) {
        logged = true;
        qCInfo(lcCore).noquote() << "Keyring: Secret Service provided by" << secretsOwnerName(bus);
    }
    g_object_unref(bus);
}

// Whether the keyring has collections and all of them are unlocked. A wallet
// that isn't open yet can answer "no such item" for what it does hold.
static bool keyringOpen()
{
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus)
        return false;
    const auto property = [bus](const char *path, const char *iface, const char *name) -> GVariant * {
        GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.secrets", path,
                                                  "org.freedesktop.DBus.Properties", "Get",
                                                  g_variant_new("(ss)", iface, name), G_VARIANT_TYPE("(v)"),
                                                  G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, nullptr, nullptr);
        if (!r)
            return nullptr;
        GVariant *v = nullptr;
        g_variant_get(r, "(v)", &v);
        g_variant_unref(r);
        return v;
    };
    bool open = false;
    if (GVariant *all = property("/org/freedesktop/secrets", "org.freedesktop.Secret.Service", "Collections")) {
        if (g_variant_is_of_type(all, G_VARIANT_TYPE("ao"))) {
            gsize n = 0;
            const gchar **paths = g_variant_get_objv(all, &n);
            for (gsize i = 0; i < n; ++i) {
                // The daemon's own scratch space, always unlocked.
                if (g_str_has_suffix(paths[i], "/session"))
                    continue;
                GVariant *locked = property(paths[i], "org.freedesktop.Secret.Collection", "Locked");
                open = locked && g_variant_is_of_type(locked, G_VARIANT_TYPE_BOOLEAN)
                    && !g_variant_get_boolean(locked);
                if (locked)
                    g_variant_unref(locked);
                if (!open)
                    break;
            }
            g_free(paths);
        }
        g_variant_unref(all);
    }
    g_object_unref(bus);
    return open;
}

static const SecretSchema *schema()
{
    static const SecretSchema s = {
        "io.github.reolink_linux.device", SECRET_SCHEMA_NONE,
        {
            // String, not integer: SQLite rowids are 64-bit and would collide
            // (or go negative) if truncated to the libsecret INTEGER attribute.
            {"host_id", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        // Reserved fields required by the C struct definition.
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    };
    return &s;
}

bool CredentialStore::store(qint64 hostId, const QString &password, QString *errorOut)
{
    ensureDesktopKeyring();
    GError *error = nullptr;
    const bool ok = secret_password_store_sync(
        schema(), SECRET_COLLECTION_DEFAULT, "Reolink device password",
        password.toUtf8().constData(), nullptr, &error,
        "host_id", QString::number(hostId).toUtf8().constData(), nullptr);
    if (!ok) {
        const QString reason = error ? QString::fromUtf8(error->message)
                                     : QStringLiteral("the keyring refused the password");
        m_lastError = reason;
        if (errorOut)
            *errorOut = reason;
        qCWarning(lcCore) << "Keyring store failed:" << reason;
        if (error)
            g_error_free(error);
    }
    return ok;
}

QString CredentialStore::lookup(qint64 hostId, bool *ok, bool *unavailable, QString *errorOut,
                                bool *open)
{
    if (unavailable)
        *unavailable = false;
    ensureDesktopKeyring();
    if (open)
        *open = keyringOpen(); // before the search: it may open in between
    GError *error = nullptr;
    gchar *secret = secret_password_lookup_sync(schema(), nullptr, &error,
                                                "host_id", QString::number(hostId).toUtf8().constData(), nullptr);
    if (error) {
        m_lastError = QString::fromUtf8(error->message);
        qCWarning(lcCore) << "Keyring lookup failed:" << m_lastError;
        if (errorOut)
            *errorOut = m_lastError;
        if (unavailable)
            *unavailable = true;
        g_error_free(error);
        if (ok)
            *ok = false;
        return {};
    }
    if (!secret) {
        if (ok)
            *ok = false;
        return {};
    }
    const QString password = QString::fromUtf8(secret);
    secret_password_free(secret);
    if (ok)
        *ok = true;
    return password;
}

bool CredentialStore::remove(qint64 hostId)
{
    ensureDesktopKeyring();
    GError *error = nullptr;
    const bool ok = secret_password_clear_sync(schema(), nullptr, &error,
                                               "host_id", QString::number(hostId).toUtf8().constData(), nullptr);
    if (error) {
        m_lastError = QString::fromUtf8(error->message);
        g_error_free(error);
    }
    return ok;
}

} // namespace rl
