#pragma once

// Shared by the BaichuanFeatures*.cpp files: the XML helpers and the
// per-area helpers one area's features borrow from another. Not public API.

#include "BaichuanFeatures.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace rl::bcfeatures {
namespace detail {

// A minimal element tree; Baichuan replies are small.
struct Node {
    QString name;
    QString text;
    QList<Node> children;

    const Node *child(QStringView n) const
    {
        for (const Node &c : children)
            if (c.name.compare(n, Qt::CaseInsensitive) == 0)
                return &c;
        return nullptr;
    }
    QString str(QStringView n, const QString &def = {}) const
    {
        const Node *c = child(n);
        return c ? c->text.trimmed() : def;
    }
    qint64 num(QStringView n, qint64 def = 0) const
    {
        bool ok = false;
        const qint64 v = str(n).toLongLong(&ok);
        return ok ? v : def;
    }
};

bool parseTree(const QByteArray &xml, QStringView root, Node *out);
QString esc(const QString &s);
QByteArray wrap(const QByteArray &element);
QByteArray el(const char *name, qint64 v);
QByteArray el(const char *name, const QString &v);

// Helpers one area borrows from another.
QString firstLeaf(const QByteArray &xml, QLatin1String tag);
bool hostHas(const QHash<QString, int> *a, const char *key);
int hostVal(const QHash<QString, int> *a, const char *key);
int leafInt(const QByteArray &xml, QLatin1String tag);
bool supportEmailTask(const QHash<QString, int> *a);
bool supportRf(const QHash<QString, int> *a);
bool supportMd(const QHash<QString, int> *a);
bool isIpc(const QHash<QString, int> *a);
bool linkageIpcSupported(const QHash<QString, int> *a);
bool isFisheyeIpc(const QHash<QString, int> *a);
// Alerts: <handleType> name lists <-> bits.
int handleTypeBits(const QString &s);
QString handleTypeString(int bits);
QVariantMap parseRfAlarmHandle(const QByteArray &xml, const QString &key, int bit);
QByteArray buildRfAlarmHandle(const QVariantMap &v, const QString &key, int bit);
// A cmd-199 leaf by name, case-insensitive ("host." prefix for the host's);
// 0 when not listed.
int leaf(const QHash<QString, int> *a, const QString &key, bool *listed = nullptr);
// The device-type/storage gate on the record abilities.
bool recordBlockGate(const QHash<QString, int> *a);
// The <XxxEnable><enable/><mainSwitch/> main switches (Alerts).
QVariantMap parseMainSwitch(const QByteArray &xml, QStringView root);
QByteArray buildMainSwitch(const char *root, const QVariantMap &v);
// Name -> alarm-in bit (0 = unknown), bitmap -> names.
quint64 jsonTypeBit(const QString &type);
QVector<quint64> typedScheduleCells(const Node *list, quint64 *mask = nullptr);
QVariantList legacyTimeTable(const QVector<quint64> &cells);
// 168 '0'/'1' cells as alternating <timeBlock> runs.
QByteArray mdTimeBlocks(const QString &cells);
QVector<quint64> cellsFromTimeTable(const QVariantList &timeTable);
QByteArray typeScheduleListXml(const QVariantList &timeTable);
QVariantList timeTableFromXml(const Node *list);
// BaichuanFeaturesPreRecord.cpp: one <planTime>, and the writers' <planTime>
// list.
QVariantMap planTimeEntry(const Node &c);
QByteArray planTimesXml(const QVariantList &plans);
QStringList jsonTypeNames(quint64 mask);
inline const char *const kWeekDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
inline constexpr int kWriterSlotCap = 16;
inline const char *const kScenes[] = {"defaultScene", "detectedScene"};
// The AI type bit order (vehicle 2, face 4, dog_cat 8, package 0x10,
// nonmotorveh 0x20, movementDetect 0x40).
inline const char *const kSmartAiTypes[] = {"people", "vehicle", "face", "dog_cat", "package", "nonmotorveh",
                                            "movementDetect"};
// BaichuanFeaturesSmartAi.cpp: <point><x/><y/> lists, "%e" float leaves and
// the "," joined aiType list ("none" when empty).
QVariantList parsePoints(const Node *list);
QByteArray floatEl(const char *name, double d);
QString aiTypeString(const QVariantList &types);
QString alarmBitsToWire(quint64 bits);
quint64 wireToAlarmBits(const QString &text);
} // namespace detail
using namespace detail;

// Feature functions defined in one area file and used by another (the
// registry, readBackMatches), not part of BaichuanFeatures.h.
QByteArray buildNothing(int, const QVariantMap &);
QVariantMap ddnsRange(const QHash<QString, int> *);
} // namespace rl::bcfeatures
