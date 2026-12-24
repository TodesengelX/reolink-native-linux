// Access users: read only here, for the playback permission of a device whose
// login <authMode> is authCode (BaichuanFeatures.h kAuthModeKey; editing
// access users is a sharing feature and stays out).
// userLevel 'admin' -> 'auth-admin', else 'auth-normal'. Any role but
// 'auth-normal' -> true; else that accessUser's ability & 2, true when the
// user isn't listed.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
using namespace detail;

// The list's maxAccessUserNum, availableAbility and up to 20 <user> items.
QVariantMap parseAccessUserCfg(const QByteArray &xml)
{
    Node body;
    if (!parseTree(xml, u"body", &body))
        return {};
    const Node *list = &body;
    if (!list->child(u"user") && !list->child(u"maxAccessUserNum"))
        for (const Node &c : body.children)
            if (c.child(u"user") || c.child(u"maxAccessUserNum")) {
                list = &c;
                break;
            }
    if (!list->child(u"user") && !list->child(u"maxAccessUserNum"))
        return {};
    QVariantList users;
    for (const Node &u : list->children) {
        if (u.name.compare(u"user", Qt::CaseInsensitive) != 0)
            continue;
        if (users.size() >= 20)
            break;
        users << QVariantMap{{QStringLiteral("userId"), u.str(u"userId").left(32)},
                             {QStringLiteral("userLevel"), u.num(u"userLevel") == 1 ? QStringLiteral("admin")
                                                                                     : QStringLiteral("normal")},
                             {QStringLiteral("ability"), quint32(u.num(u"ability"))},
                             // "%llu" written as a JSON string.
                             {QStringLiteral("channelAbility"),
                              QString::number(u.str(u"channelAbility").toULongLong())}};
    }
    return {{QStringLiteral("maxAccessUserNum"), list->num(u"maxAccessUserNum")},
            {QStringLiteral("accessUser"), users}};
}

bool accessUserPlaybackAllowed(const QVariantMap &cfg, const QString &userName)
{
    for (const QVariant &v : cfg.value(QStringLiteral("accessUser")).toList()) {
        const QVariantMap u = v.toMap();
        if (userName.isEmpty() || u.value(QStringLiteral("userId")).toString() != userName)
            continue;
        if (u.value(QStringLiteral("userLevel")).toString() == QLatin1String("admin"))
            return true; // 'auth-admin'
        return (u.value(QStringLiteral("ability")).toUInt() & 2u) != 0;
    }
    return true; // not listed: 'auth-normal' without a user -> !f -> true
}

QString accessUserChannelAbility(const QVariantMap &cfg, const QString &userName)
{
    for (const QVariant &v : cfg.value(QStringLiteral("accessUser")).toList()) {
        const QVariantMap u = v.toMap();
        if (!userName.isEmpty() && u.value(QStringLiteral("userId")).toString() == userName)
            return u.value(QStringLiteral("channelAbility")).toString();
    }
    return {};
}

// A channel stays when p[S - channel - 1] === '1'. parseInt makes a double,
// so above 2^53 the value is rounded as in JS; a longer p shifts the index
// exactly as in JS.
bool channelAbilityAllows(const QString &channelAbility, int slotCount, int channel)
{
    bool ok = false;
    const quint64 raw = channelAbility.trimmed().toULongLong(&ok);
    if (!ok)
        return false; // parseInt -> NaN: "NaN".padStart -> no '1' anywhere
    const double d = double(raw);
    QString bits;
    if (d >= 18446744073709551616.0)
        bits = QStringLiteral("1") + QString(64, QLatin1Char('0'));
    else
        bits = QString::number(quint64(d), 2);
    if (bits.size() < slotCount)
        bits = QString(slotCount - bits.size(), QLatin1Char('0')) + bits;
    const int i = slotCount - channel - 1;
    return i >= 0 && i < bits.size() && bits.at(i) == QLatin1Char('1');
}

// Fetched only when the login said authCode.
bool accessUserCfgSupported(const QHash<QString, int> *a)
{
    return a && a->value(kAuthModeKey) == 2;
}

} // namespace rl::bcfeatures
