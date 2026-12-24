// Alert Training (ReoNeura "AI False Alarm Prevention"): a Home Hub keeps
// images of the AI alerts it held back ("Sample Events"); the user marks them
// false alarm / real alert so the hub learns.
// The entry is a row of the ReoNeura. Every call is the hub's, 8 s.
// <enable/> <learnEnable/> <sensitivity/> <todayFilterCount/>
// <store><max/><current/><marked/> </store> <types><type/>..</types> (64,
// alarm-in type names) <statuses> <status/>..</statuses> (3)
// <orders><order/>..</orders> (2) <devices>
// <device><chn/><max/><current/><todayFilterCount/></device>..</devices>
// (64). Gives value {enable, learnEnable, sensitivity, todayFilterCount,
// store{max, current, marked}, devices[{chn, max, current,
// todayFilterCount}]} and range {types, statuses, orders}.
// <AiAlarmSampleOverview version="1.1"> with enable / learnEnable /
// sensitivity, each only when given; setEnabled sends {enable} alone.
// <AiAlarmSampleQuery version="1.1"> with <handle/> alone when a handle is
// set (Next, Stop); else <chnbit/> (u64, when non-zero),
// <statuses><status/>..</statuses>, <types><type/>..</types> (when any),
// <start/> / <end/> (when non-empty, "YYYY-MM-DD hh:mm:ss" as the samples
// carry them), <order>forward|reverse</order>. Start's reply: <handle/>
// <count/>. Next's: <handle/> <finished/>
// <samples><sample><id/><status/><type/><time/><chn/><image>
// <path/><roi><x/><y/><w/><h/></roi></image></sample>..</samples>; roi floats
// are fractions of the image.
// <AiAlarmSampleBatch version="1.1"><ids><id/> ..</ids><op/>; op = falseAlarm
// | trueAlarm | delete (100 ids per request). A 404 reply may list
// <failedIds> <id/>..</failedIds>: those failed, the rest of the request
// succeeded. Gives value.failedIds (maybe []) whenever a 404 carried a parsed
// body; every id not listed then passed.
// - Status names: unmarked, falseAlarm, trueAlarm. Types are the alarm-in
//   names the overview lists (people, vehicle, dogCat ...).
// The super admin is needed too.
#include "BaichuanFeatures.h"
#include "BaichuanFeaturesInternal.h"

namespace rl::bcfeatures {
using namespace detail;

namespace {
const Node *findDeep(const Node &n, QStringView name)
{
    if (n.name.compare(name, Qt::CaseInsensitive) == 0)
        return &n;
    for (const Node &c : n.children)
        if (const Node *f = findDeep(c, name))
            return f;
    return nullptr;
}

QStringList leaves(const Node *list, QStringView item)
{
    QStringList out;
    if (!list)
        return out;
    for (const Node &c : list->children)
        if (c.name.compare(item, Qt::CaseInsensitive) == 0 && !c.text.trimmed().isEmpty())
            out << c.text.trimmed();
    return out;
}

double real(const Node *n, QStringView name)
{
    return n ? n->str(name).toDouble() : 0.0;
}
} // namespace

QVariantMap parseAiSampleOverview(const QByteArray &xml)
{
    Node root;
    if (!parseTree(xml, u"body", &root))
        return {};
    const Node *n = findDeep(root, u"AiAlarmSampleOverview");
    if (!n)
        n = &root;
    if (!n->child(u"enable") && !n->child(u"store") && !n->child(u"devices"))
        return {};
    const Node *store = n->child(u"store");
    QVariantList devices;
    if (const Node *ds = n->child(u"devices")) {
        for (const Node &d : ds->children) {
            if (d.name.compare(u"device", Qt::CaseInsensitive) != 0)
                continue;
            devices << QVariantMap{{QStringLiteral("chn"), d.num(u"chn")},
                                   {QStringLiteral("max"), d.num(u"max")},
                                   {QStringLiteral("current"), d.num(u"current")},
                                   {QStringLiteral("todayFilterCount"), d.num(u"todayFilterCount")}};
            if (devices.size() >= 64)
                break;
        }
    }
    // The range lists sit beside the values, or in a <range> when a
    // firmware nests them.
    const Node *range = n->child(u"range") ? n->child(u"range") : n;
    return {{QStringLiteral("enable"), n->num(u"enable") != 0},
            {QStringLiteral("learnEnable"), n->num(u"learnEnable") != 0},
            {QStringLiteral("sensitivity"), n->num(u"sensitivity")},
            {QStringLiteral("todayFilterCount"), n->num(u"todayFilterCount")},
            {QStringLiteral("storeMax"), store ? store->num(u"max") : 0},
            {QStringLiteral("storeCurrent"), store ? store->num(u"current") : 0},
            {QStringLiteral("storeMarked"), store ? store->num(u"marked") : 0},
            {QStringLiteral("devices"), devices},
            {QStringLiteral("types"), leaves(range->child(u"types"), u"type")},
            {QStringLiteral("statuses"), leaves(range->child(u"statuses"), u"status")},
            {QStringLiteral("orders"), leaves(range->child(u"orders"), u"order")}};
}

QByteArray buildAiSampleOverview(int, const QVariantMap &v)
{
    QByteArray x = "<AiAlarmSampleOverview version=\"1.1\">";
    if (v.contains(QStringLiteral("enable")))
        x += el("enable", v.value(QStringLiteral("enable")).toBool() ? 1 : 0);
    if (v.contains(QStringLiteral("learnEnable")))
        x += el("learnEnable", v.value(QStringLiteral("learnEnable")).toBool() ? 1 : 0);
    if (v.contains(QStringLiteral("sensitivity")))
        x += el("sensitivity", v.value(QStringLiteral("sensitivity")).toLongLong());
    return wrap(x + "</AiAlarmSampleOverview>");
}

bool aiAlarmSampleSupported(const QHash<QString, int> *a)
{
    return (hostVal(a, "AiBoost") >> 1) & 1;
}

QByteArray buildAiSampleQuery(const QVariantMap &f)
{
    QByteArray x = "<AiAlarmSampleQuery version=\"1.1\">";
    const qint64 handle = f.value(QStringLiteral("handle")).toLongLong();
    if (handle >= 1)
        return wrap(x + el("handle", handle) + "</AiAlarmSampleQuery>");
    quint64 bits = 0;
    for (const QVariant &c : f.value(QStringLiteral("chnbit")).toList()) {
        const int ch = c.toInt();
        if (ch >= 0 && ch < 64)
            bits |= quint64(1) << ch;
    }
    if (bits)
        x += "<chnbit>" + QByteArray::number(bits) + "</chnbit>";
    const QStringList statuses = f.value(QStringLiteral("statuses")).toStringList();
    if (!statuses.isEmpty()) {
        x += "<statuses>";
        for (const QString &s : statuses.mid(0, 3))
            x += el("status", s);
        x += "</statuses>";
    }
    const QStringList types = f.value(QStringLiteral("types")).toStringList();
    if (!types.isEmpty()) {
        x += "<types>";
        for (const QString &t : types)
            x += el("type", t);
        x += "</types>";
    }
    const QString start = f.value(QStringLiteral("start")).toString();
    if (!start.isEmpty())
        x += el("start", start);
    const QString end = f.value(QStringLiteral("end")).toString();
    if (!end.isEmpty())
        x += el("end", end);
    x += el("order", f.value(QStringLiteral("order")).toString() == QLatin1String("forward")
                         ? QStringLiteral("forward") : QStringLiteral("reverse"));
    return wrap(x + "</AiAlarmSampleQuery>");
}

QVariantMap parseAiSampleQueryReply(const QByteArray &xml)
{
    Node root;
    if (!parseTree(xml, u"body", &root))
        return {};
    const Node *h = findDeep(root, u"handle");
    const Node *count = findDeep(root, u"count");
    const Node *finished = findDeep(root, u"finished");
    QVariantList samples;
    if (const Node *list = findDeep(root, u"samples")) {
        for (const Node &s : list->children) {
            if (s.name.compare(u"sample", Qt::CaseInsensitive) != 0)
                continue;
            const Node *img = s.child(u"image");
            const Node *roi = img ? img->child(u"roi") : nullptr;
            samples << QVariantMap{{QStringLiteral("id"), s.str(u"id")},
                                   {QStringLiteral("status"), s.str(u"status")},
                                   {QStringLiteral("type"), s.str(u"type")},
                                   {QStringLiteral("time"), s.str(u"time")},
                                   {QStringLiteral("chn"), s.num(u"chn")},
                                   {QStringLiteral("path"), img ? img->str(u"path") : QString()},
                                   {QStringLiteral("x"), real(roi, u"x")},
                                   {QStringLiteral("y"), real(roi, u"y")},
                                   {QStringLiteral("w"), real(roi, u"w")},
                                   {QStringLiteral("h"), real(roi, u"h")}};
        }
    }
    QVariantMap out{{QStringLiteral("samples"), samples}};
    if (h)
        out.insert(QStringLiteral("handle"), h->text.trimmed().toLongLong());
    if (count)
        out.insert(QStringLiteral("count"), count->text.trimmed().toLongLong());
    if (finished)
        out.insert(QStringLiteral("finished"), finished->text.trimmed().toLongLong() != 0);
    return out;
}

QByteArray buildAiSampleBatch(const QStringList &ids, const QString &op)
{
    QByteArray x = "<AiAlarmSampleBatch version=\"1.1\"><ids>";
    for (const QString &id : ids)
        x += el("id", id);
    return wrap(x + "</ids>" + el("op", op) + "</AiAlarmSampleBatch>");
}

QStringList parseAiSampleBatchFailed(const QByteArray &xml, bool *parsed)
{
    Node root;
    const bool ok = parseTree(xml, u"body", &root);
    if (parsed)
        *parsed = ok;
    return ok ? leaves(findDeep(root, u"failedIds"), u"id") : QStringList();
}

} // namespace rl::bcfeatures
