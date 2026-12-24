// Shown when range.supportEncryptRecord, and on a Home Hub even without it.
// Device level.
// Request: <body><RecEncCfg
// version="1.1"><enable/><mode/><key/><prompt/></RecEncCfg> {mode +0, enable
// +4, key[64] +8, prompt[256]}; zeroes the struct first, so a call without
// key / prompt sends the hash of "" and an empty prompt.
// Set / reset code: {mode 3, enable true, key, prompt}; enable with the
// stored code: {mode 2, enable true}; disable: {mode 2, enable false}.
// pwdValid = a code is already stored.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

#include <QCryptographicHash>

namespace rl::bcfeatures {
namespace detail {
int abilityValue(const QHash<QString, int> *a, QLatin1String key);
}
using namespace detail;

namespace {
constexpr int kModeSetPassword = 1;
constexpr int kModeEnable = 2;
// The struct's buffers less the terminator (key[64], prompt[256]); the inputs stop at 63 characters.
constexpr int kKeyMax = 63;
constexpr int kPromptMax = 255;

QByteArray clipped(const QString &s, int max)
{
    QByteArray b = s.toUtf8();
    if (b.size() > max) {
        b.truncate(max);
        // Don't leave half a UTF-8 sequence behind.
        while (!b.isEmpty() && (quint8(b.back()) & 0xC0) == 0x80)
            b.chop(1);
        if (!b.isEmpty() && (quint8(b.back()) & 0x80))
            b.chop(1);
    }
    return b;
}
} // namespace

QString recEncKeyHash(const QString &code)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(clipped(code, kKeyMax), QCryptographicHash::Sha256).toBase64());
}

QVariantMap parseRecEncCfg(const QByteArray &xml)
{
    Node n;
    if (!parseTree(xml, u"RecEncCfg", &n))
        return {};
    return {{QStringLiteral("enable"), n.num(u"enable") != 0},
            {QStringLiteral("pwdValid"), n.num(u"pwdValid") != 0}};
}

QByteArray buildRecEncCfg(int, const QVariantMap &v)
{
    QByteArray b = "<RecEncCfg version=\"1.1\">";
    b += el("enable", qint64(v.value(QStringLiteral("enable")).toBool() ? 1 : 0));
    b += el("mode", qint64(v.value(QStringLiteral("mode"), kModeEnable).toInt() & (kModeSetPassword | kModeEnable)));
    b += el("key", recEncKeyHash(v.value(QStringLiteral("key")).toString()));
    b += el("prompt", QString::fromUtf8(clipped(v.value(QStringLiteral("prompt")).toString(), kPromptMax)));
    b += "</RecEncCfg>";
    return wrap(b);
}

bool recEncSupported(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    return (abilityValue(a, QLatin1String("encryptRecord")) & 1) != 0 || type == 13;
}

QVariantMap recEncRange(const QHash<QString, int> *a)
{
    const int type = a ? a->value(kDeviceTypeKey) : 0;
    return {{QStringLiteral("supportEncryptRecord"), (abilityValue(a, QLatin1String("encryptRecord")) & 1) != 0},
            {QStringLiteral("nvr"), type == 3 || type == 5},
            {QStringLiteral("homeHub"), type == 13},
            {QStringLiteral("keyMax"), kKeyMax}};
}

// The reply never carries the code: compare the switch, and after a code
// write that the device now holds one.
bool recEncReadBackMatches(const QVariantMap &wanted, const QVariantMap &after)
{
    if (wanted.value(QStringLiteral("enable")).toBool() != after.value(QStringLiteral("enable")).toBool())
        return false;
    if ((wanted.value(QStringLiteral("mode")).toInt() & kModeSetPassword)
        && !after.value(QStringLiteral("pwdValid")).toBool())
        return false;
    return true;
}
} // namespace rl::bcfeatures
