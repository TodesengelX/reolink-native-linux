#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace rl::bcsettings {

enum class ChannelScope { Channel, Host };

struct Schema {
    quint32 getCommand = 0;
    quint32 setCommand = 0;
    QString name;
    QByteArray requestBody;
    ChannelScope scope = ChannelScope::Channel;
    QStringList responseTags;
    bool expose = false;
    const char *provenance = "observed wire behavior";
};

struct Result {
    bool ok = false;
    bool transport = false;
    bool protocol = false;
    quint16 status = 0;
    QVariantMap fields;
    QVariantMap unknownFields;
    QString error;
};

struct WriteResult {
    bool ok = false;
    bool transport = false;
    bool auth = false;
    bool locked = false;
    bool protocol = false;
    bool deviceRejected = false;
    quint16 status = 0;
    QString error;
};

const Schema *schemaFor(quint32 getCommand);
Result parse(const QByteArray &xml, quint16 status, const Schema &schema);
bool validateChanges(quint32 getCommand, const QVariantMap &changes, QString *error);

// Cmd 345 body: one detection area copied to several detection types at once.
// <AlarmArea version="1.1"><chn>, then for each bit set in detectTypes, in
// bit order, an element (1 mdArea, 2 personArea, 4 vehicleArea, 8 faceArea,
// 16 dogCatArea, 32 otherArea, 64 packageArea) holding <width>, <height> and
// <area>: the width x height cells row-major, packed MSB first and
// base64-encoded. `bits` is that grid as '0'/'1' chars. Empty when nothing
// fits (no types, or a grid over the 18000-cell limit the writer enforces).
QByteArray alarmAreasXml(int channel, int detectTypes, int width, int height,
                         const QString &bits);

} // namespace rl::bcsettings