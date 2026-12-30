#pragma once

#include <QByteArray>
#include <QDate>
#include <QList>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <optional>


class QDateTime;
class QTimeZone;

// Structured Baichuan features: settings whose replies carry lists or whose
// requests need elements the device's own reply leaves out, so the flat
// read-modify-write path (BaichuanSettings) can't express them.
// Each feature has a parser (reply XML -> QVariantMap, lists as QVariantList)
// and a builder that produces the request; each entry describes its own.
namespace rl::bcfeatures {

struct Feature {
    const char *name;
    quint32 getCommand;
    quint32 setCommand;
    bool hostScope; // true: host-level, sent without a channel
    // Parses a GET reply. Returns an empty map when the reply isn't this feature.
    QVariantMap (*parse)(const QByteArray &xml);
    // Builds the SET body from a value map (the parser's shape) for a channel.
    QByteArray (*build)(int channel, const QVariantMap &value);
    // The support check, on the channel's cmd-199 Support <item> (null when
    // the device lists none for it). Null: no check.
    bool (*supported)(const QHash<QString, int> *ability);
    // The GET request body, from fetch/write args. Null: none.
    QByteArray (*query)(int channel, const QVariantMap &args);
    // The per-device options that come from the ability (cmd 199), not from
    // the reply; returned to the UI as value["range"]. Null: none.
    QVariantMap (*range)(const QHash<QString, int> *ability) = nullptr;
    // The request's <Extension> document when it isn't the usual
    // <channelId> one (the RF alarm's carries <rfId>). Null: the usual.
    QByteArray (*extension)(int channel, const QVariantMap &value) = nullptr;
    // The range needs the user's cmd-151 AbilityInfo too (parseUserAbility
    // keys added to the ability).
    bool userAbility = false;
    // Set when the write takes several requests (all to setCommand, in order,
    // stopping at the first refused); build is then unused.
    QList<QByteArray> (*buildParts)(int channel, const QVariantMap &value) = nullptr;
    // >= 0: this feature is always sent on that channel; the row's own
    // channel's cmd-199 leaves are then added to the ability as "cam.<tag>".
    int fixedChannel = -1;
};

// cmd 151 (the user's AbilityInfo): device-wide entries as
// "@user.<module>.<name>" -> 1, e.g. "@user.network.ptop"; channel entries
// as "@user.<ch>.<module>.<name>".
QHash<QString, int> parseUserAbility(const QByteArray &xml);
// Adds parseUserAbility's entries to a feature's ability: the device-wide
// ones as they are, the given channel's as "@user.chn.<module>.<name>".
void addUserAbility(QHash<QString, int> &ability, const QHash<QString, int> &user, int channel);
// The <Extension> sent with cmd 151.
QByteArray userAbilityExtension(const QString &userName);

// The ability key DeviceManager adds to a host-scope ability (the cmd-199
// host leaves): the login DeviceInfo <type>.
inline const QString kDeviceTypeKey = QStringLiteral("@eType");
// From the login DeviceInfo: <userVer>.
inline const QString kUserVerKey = QStringLiteral("@userVer");
// From the login DeviceInfo: <sdCard> (0/1) and <diskNum>, which the HDD / SD
// card support checks fall back on.
inline const QString kSdCardKey = QStringLiteral("@sdCard");
inline const QString kDiskNumKey = QStringLiteral("@diskNum");
// From the login DeviceInfo: <IOInputPortNum>.
inline const QString kIoInPortsKey = QStringLiteral("@ioInPorts");
// From the login DeviceInfo: <binoType> and <channelNum>, and for a
// fixed-channel feature on an NVR/hub that channel's cmd-145 <streamSupport>
// listing externStream (0/1).
inline const QString kBinoTypeKey = QStringLiteral("@binoType");
// From the login DeviceInfo: <operatingSystem> (3 = rtosIot).
inline const QString kOsKey = QStringLiteral("@os");
inline const QString kChannelNumKey = QStringLiteral("@channelNum");
inline const QString kExternStreamKey = QStringLiteral("@externStream");
// From the login DeviceInfo: <AuthorizationType> (1 LAN, 2 Bluetooth, 3 QR code
// proximity checks).
inline const QString kAuthTypeKey = QStringLiteral("@authType");
// From the login DeviceInfo: <authMode>: password 0 (also anything unknown),
// signature 1, authCode 2.
inline const QString kAuthModeKey = QStringLiteral("@authMode");
// From the login DeviceInfo: <supportBatteryDevice>.
inline const QString kBatteryDeviceKey = QStringLiteral("@supportBatteryDevice");
inline const QString kDoorbellModelKey = QStringLiteral("@doorbellModel");
bool isDoorbellModel(const QString &model);
// The channel's cmd-199 <channelType> Doorbell when it sends one, else a
// smart_bell login type or a doorbell model.
bool isDoorbellDevice(const QHash<QString, int> *ability);
// 0 when unknown.
int deviceTypeCode(const QString &type);

const Feature *find(const QString &name);

// Exposed for tests.
QVariantMap parseSysGeneral(const QByteArray &xml);
QByteArray buildSystemTime(int channel, const QVariantMap &value);
QVariantMap systemTimeRange(const QHash<QString, int> *ability);
QByteArray buildLoginLock(int channel, const QVariantMap &value);
QByteArray buildDeviceName(int channel, const QVariantMap &value);
QVariantMap parseDst(const QByteArray &xml);
QByteArray buildDst(int channel, const QVariantMap &value);
QVariantMap parseNtp(const QByteArray &xml);
QByteArray buildNtp(int channel, const QVariantMap &value);
QVariantMap ntpRange(const QHash<QString, int> *ability);
QVariantMap parseLocalLink(const QByteArray &xml);
bool localLinkSupported(const QHash<QString, int> *ability);
QVariantMap localLinkRange(const QHash<QString, int> *ability);
QByteArray buildLocalLink(int channel, const QVariantMap &value);
QVariantMap parseUpnp(const QByteArray &xml);
QByteArray buildUpnp(int channel, const QVariantMap &value);
bool upnpSupported(const QHash<QString, int> *ability);
QVariantMap parseDdns(const QByteArray &xml);
QByteArray buildDdns(int channel, const QVariantMap &value);
bool ddnsSupported(const QHash<QString, int> *ability);
QVariantMap parseP2p(const QByteArray &xml);
QByteArray buildP2p(int channel, const QVariantMap &value);
QVariantMap p2pRange(const QHash<QString, int> *ability);
QVariantMap parseHybridge(const QByteArray &xml);
QByteArray buildHybridge(int channel, const QVariantMap &value);
bool hybridgeSupported(const QHash<QString, int> *ability);
QVariantMap parseHttpsCert(const QByteArray &xml);
QByteArray buildHttpsCert(int channel, const QVariantMap &value);
bool httpsCertSupported(const QHash<QString, int> *ability);
QVariantMap httpsCertRange(const QHash<QString, int> *ability);
// Users (58/59): the requests' <Extension> names the login user, passed in
// the value as "@loginUser" (DeviceManager adds it).
QVariantMap parseUserCfg(const QByteArray &xml);
QByteArray buildUserCfg(int channel, const QVariantMap &value);
QByteArray userCfgExtension(int channel, const QVariantMap &value);
QVariantMap userCfgRange(const QHash<QString, int> *ability);
// A camera's own password, set through its NVR / hub (cmd 59 on the channel).
bool chPasswordSupported(const QHash<QString, int> *ability);
QVariantMap chPasswordRange(const QHash<QString, int> *ability);
QByteArray chPasswordExtension(int channel, const QVariantMap &value);
QVariantMap parseOnlineUsers(const QByteArray &xml);
// IO alarms (401-404, host): value {items: [{status, name}]}; range
// {inputs, outputs, nvr, nameMax} from the host <IOInputNum> / <IOOutputNum>.
QVariantMap parseIoInCfg(const QByteArray &xml);
QByteArray buildIoInCfg(int channel, const QVariantMap &value);
QVariantMap parseIoOutCfg(const QByteArray &xml);
QByteArray buildIoOutCfg(int channel, const QVariantMap &value);
bool ioInSupported(const QHash<QString, int> *ability);
bool ioOutSupported(const QHash<QString, int> *ability);
QVariantMap ioRange(const QHash<QString, int> *ability);
bool ioReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
// SNMP (680/681, host): value {port, v1Enable, v2cEnable, readCommunity,
// writeCommunity, trap {ipAddr, port, community}, v3Enable, read / write
// {userName, securityLevel, authAlgo, authPasswd, privAlgo, privPasswd}};
// range {v1v2c, v3 (host <SNMPVersion> bits 0 / 1), the v3 option lists}.
QVariantMap parseSnmpCfg(const QByteArray &xml);
QByteArray buildSnmpCfg(int channel, const QVariantMap &value);
bool snmpSupported(const QHash<QString, int> *ability);
QVariantMap snmpRange(const QHash<QString, int> *ability);
bool snmpReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
// NVR / Home Hub Wi-Fi AP (481/482, host): value {apCfg [{ssid, password,
// wifiFreq "2.4g"/"5g", countryCode, channel, hideSsid, enableDfs, enable}]
// (5 GHz first), advance {meshState, meshFreq}, gateway, supportWifiEnable,
// wifi2D4GList, wifi5GList, DFSList}; range {wifiFreq, meshFreq, supportMesh,
// supportInitAp, supportDiagnosisData, nvr, homeHub}.
QVariantMap parseApCfg(const QByteArray &xml);
QByteArray buildApCfg(int channel, const QVariantMap &value);
bool apCfgSupported(const QHash<QString, int> *ability);
QVariantMap apCfgRange(const QHash<QString, int> *ability);
bool apCfgReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
// A Home Hub camera's Wi-Fi (116/117, test 200, single-band 537/538;
// channel scope). parseHubIpcWifi: {wifiInfo {mode, ssid, password,
// countryCode, wifiFreq, freqPolicy, protocol, isNVRSsid, disableWifi,
// disableDFS, channel, ability}, wifiList [{ssid, signal, level, encrypt,
// wifiFreq, protocol}], supportFreqPolicy [ints]}; range {supportWifiTest,
// supportWifiTestAtWireless, supportWifiSdbCfg, supportFreqPolicy,
// supportWire, supportWifi, supportWifi24G, supportWifi5G, supportCellular}.
QByteArray hubIpcWifiQuery(int channel, const QVariantMap &args);
QVariantMap parseHubIpcWifi(const QByteArray &xml);
QByteArray buildHubIpcWifiSet(int channel, const QVariantMap &value);
QByteArray buildHubIpcWifiTest(int channel, const QVariantMap &value);
QVariantMap parseHubIpcWifiSdb(const QByteArray &xml);
QByteArray buildHubIpcWifiSdbSet(int channel, const QVariantMap &value);
QVariantMap parseHubIpcWifiSignal(const QByteArray &xml);
bool hubIpcWifiSupported(const QHash<QString, int> *ability);
bool cameraWifiSupported(const QHash<QString, int> *ability);
QVariantMap parseScanApList(const QByteArray &xml);
bool scanApListSupported(const QHash<QString, int> *ability);
QVariantMap hubIpcWifiRange(const QHash<QString, int> *ability);
// Wi-Fi repeater (device type 14; BaichuanFeaturesRepeater.cpp): wire
// 537 / 538 <expandWifi> as {mode router|repeater|mesh, dfs, meshName,
// wifiIn {ssid, key, freq}, wifiOut [{ssid, key, countryCode, channel,
// freq, encryptType}]}; wire 553 (Wi-Fi test result) -> {ok}.
bool repeaterSupported(const QHash<QString, int> *ability);
QVariantMap parseExpandWifi(const QByteArray &xml);
QByteArray buildExpandWifi(int channel, const QVariantMap &value);
QVariantMap parseWifiTestRet(const QByteArray &xml);
// Wire 563: {stationList24G, stationList5G: [{mac, rssi, txRate, linkTime}]}.
QVariantMap parseRptStations(const QByteArray &xml);
// The <size> of a network diagnosis download's first reply (wire 357), or -1.
qint64 diagnosisDataSize(const QByteArray &xml);
// Webhook (host 787/788 commands, 791 trigger; 838/839 notifications, 840
// test; "...Ch" on a camera behind an NVR / hub). webhook value {items
// [{name, url, icon, schedules [{enable, week [sunday ..], hour, min}]}],
// webhookMaxNum, scheduleMaxNum}; trigger {url}; webhookNotify {items
// [{platform, enable, botToken, chatId, webhookUrl, notificationContent,
// alarmType [JSON names], channelBits [channels]}], platforms, contents},
// range {ipc, alarmTypes, byChannel}; test {platform, botToken, chatId,
// webhookUrl}.
QVariantMap parseWebhookCfg(const QByteArray &xml);
QByteArray buildWebhookCfg(int channel, const QVariantMap &value);
bool webhookReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
QByteArray buildWebhookTrigger(int channel, const QVariantMap &value);
QVariantMap parseWebhookNotifyCfg(const QByteArray &xml);
QByteArray buildWebhookNotifyCfg(int channel, const QVariantMap &value);
bool webhookNotifyReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
QByteArray buildWebhookTest(int channel, const QVariantMap &value);
bool webhookSupported(const QHash<QString, int> *ability);
bool webhookNotifySupported(const QHash<QString, int> *ability);
QVariantMap webhookNotifyRange(const QHash<QString, int> *ability);
// File encryption (507/506, host): value {enable, pwdValid}; writes take
// {mode (1 set code | 2 enable), enable, key, prompt}; key travels as
// Base64(SHA-256(code)). range {supportEncryptRecord (host <encryptRecord>
// bit 0), nvr, homeHub, keyMax}; supported also on a Home Hub.
QVariantMap parseRecEncCfg(const QByteArray &xml);
QByteArray buildRecEncCfg(int channel, const QVariantMap &value);
bool recEncSupported(const QHash<QString, int> *ability);
QVariantMap recEncRange(const QHash<QString, int> *ability);
bool recEncReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
QString recEncKeyHash(const QString &code);
// Storage (102 disk list, 103 format with value["init"] = [{number, storageType}]).
QVariantMap parseStorage(const QByteArray &xml);
QByteArray buildStorageInit(int channel, const QVariantMap &value);
QVariantMap storageRange(const QHash<QString, int> *ability);
QVariantMap parseRecordOverwrite(const QByteArray &xml);
bool recordOverwriteSupported(const QHash<QString, int> *ability);
QVariantMap parseRecTaskStatus(const QByteArray &xml);
QByteArray buildRecTaskStatus(int channel, const QVariantMap &value);
bool recTaskStatusSupported(const QHash<QString, int> *ability);
// Video Export (USB record backup): wire 500/281/502 replies, 533/501/539/557 requests.
QVariantMap parseUsbDeviceInfo(const QByteArray &xml);
QVariantMap parseRecordDeviceList(const QByteArray &xml);
QVariantMap parseBackupState(const QByteArray &xml);
QVariantMap parseBackupSearchResult(const QByteArray &xml);
QByteArray buildBackupSearch(const QVariantMap &value);
QByteArray buildBackupStart(const QVariantMap &value);
QByteArray buildBackupResume(const QVariantMap &value);
QByteArray buildUsbFormat(const QVariantMap &value);
bool recordBackupSupported(const QHash<QString, int> *ability);
// Time lapse tasks to a USB partition (540); tasks: [{uid, taskId, type}].
QByteArray buildBackupTimelapse(int partId, const QVariantList &tasks);
// Administration: auto reboot (101/100), restore body (99), and the
// Restore screen's gating (read with cmd 80).
QVariantMap parseAutoReboot(const QByteArray &xml);
QByteArray buildAutoReboot(int channel, const QVariantMap &value);
QByteArray buildRestore(bool keepPassword);
QVariantMap parseMaintenance(const QByteArray &xml);
QVariantMap maintenanceRange(const QHash<QString, int> *ability);
// Firmware upgrade (wire 67) and auto update (195/196); see
// BaichuanFeaturesSystem.cpp.
QByteArray upgradeFileInfoBody(const QString &fileName, qint64 fileSize, bool reset, quint64 channelBits);
QVariantMap parseFirmwareInfo(const QByteArray &xml);
QVariantMap firmwareRange(const QHash<QString, int> *ability);
// Device Info / Diagnostics (BaichuanFeaturesDiagnostics.cpp).
QStringList logFileTypeNames(int bits);
int logFileTypeBits(const QStringList &names);
QVariantMap parseLogFileCfg(const QByteArray &xml);
QByteArray buildLogFileCfg(int channel, const QVariantMap &value);
bool logFileCfgSupported(const QHash<QString, int> *ability);
QVariantMap logFileCfgRange(const QHash<QString, int> *ability);
QByteArray logFileListBody(int year, int month, int startDay, int endDay, int typeBits);
QVariantList parseLogFileList(const QByteArray &xml);
QList<QVariantMap> logSearchRanges(const QDate &today);
QByteArray logFileExportBody(const QString &filePath);
QVariantMap channelVersionRange(const QHash<QString, int> *ability);
bool wifiInfoSupported(const QHash<QString, int> *ability);
QVariantMap parseWifiInfo(const QByteArray &xml);
QVariantMap parseWifiSignal(const QByteArray &xml);
bool simInfoSupported(const QHash<QString, int> *ability);
QVariantMap parseSimInfo(const QByteArray &xml);
QVariantMap parseAutoUpdate(const QByteArray &xml);
QByteArray buildAutoUpdate(int channel, const QVariantMap &value);
bool autoUpdateSupported(const QHash<QString, int> *ability);
// Hub device migration (wire 781-784); see BaichuanFeaturesSystem.cpp.
// fileSize < 0: the 781 request (no <fileSize>).
QByteArray switchDeviceFileBody(const QString &type, qint64 fileSize = -1);
QByteArray switchDeviceResultBody(bool success);
qint64 parseSwitchDeviceFileSize(const QByteArray &xml);
QVariantMap parseSwitchDeviceStatus(const QByteArray &xml);
int switchDeviceErrorCode(int wireStatus);
int upgradeErrorCode(int status);
QUrl latestRomUrl(const QString &uid, const QString &build, const QString &scene, const QString &language);
QVariantMap parseLatestRom(const QByteArray &json);
bool timelapseExportSupported(const QHash<QString, int> *ability);
// Time Lapse: cfg 319/320 (channel 0), task search 321.
QVariantMap parseTimelapseCfg(const QByteArray &xml);
QByteArray buildTimelapseCfg(int channel, const QVariantMap &value);
bool timelapseSupported(const QHash<QString, int> *ability);
QVariantMap timelapseRange(const QHash<QString, int> *ability);
bool timelapseIsIpc(const QHash<QString, int> *ability);
QVariantMap parseTimelapseTasks(const QByteArray &xml);
QByteArray buildTimelapseTaskSearch(int channel, const QString &uid);
// Time Lapse gallery: date table 322, file search 323/324/325, MP4 cover 326,
// download 327 (stop 328), task delete 329, file delete 330, and the
// recording decryption key 508 a 431 (RecordPrompt) reply asks for.
QByteArray buildTimelapseDateSearch(int channel, const QString &uid, const QString &taskId);
QVariantMap parseTimelapseDates(const QByteArray &xml);
// handle < 0: an open (a JPEG search sends its [start, end] window, zeros
// when invalid); otherwise next/close.
QByteArray buildTimelapseFileSearch(int channel, const QString &uid, const QString &taskId,
                                    bool mp4, int handle, int fromWhere,
                                    const QDateTime &start, const QDateTime &end);
QVariantMap parseTimelapseFiles(const QByteArray &xml);
QByteArray buildTimelapseCover(const QString &fileId);
QByteArray buildTimelapseDownload(const QString &fileId, qint64 position, bool mp4);
QByteArray buildTimelapseTaskDelete(const QString &uid, const QString &taskId);
QByteArray buildTimelapseFileDelete(bool mp4, const QStringList &ids);
QByteArray buildRecDecKey(const QString &password, const QString &fileName, int type);
QVariantMap parseRecordPrompt(const QByteArray &xml);
QVariantMap parseNetPort(const QByteArray &xml);
QList<QByteArray> buildNetPortParts(int channel, const QVariantMap &value);
QVariantMap netPortRange(const QHash<QString, int> *ability);
QVariantMap hostEntryGatesRange(const QHash<QString, int> *ability);
// This computer's time as the device wants it: {time: SystemGeneral fields,
// dst: Dst fields, supported: the local DST rule fits the device's format}.
// deviceDst is the device's Dst (kept, disabled, when the computer has no
// DST); dateFormat MDY/YMD/DMY.
QVariantMap localTimeSync(const QDateTime &now, const QTimeZone &tz, const QVariantMap &deviceDst,
                          const QString &dateFormat, bool use24Hour);
// MDY / YMD / DMY from a QLocale short date pattern.
QString boardDateFormat(const QString &shortDatePattern);
QVariantMap parseDayNightThreshold(const QByteArray &xml);
QByteArray buildDayNightThreshold(int channel, const QVariantMap &value);
QVariantMap parseShelter(const QByteArray &xml);
QByteArray buildShelter(int channel, const QVariantMap &value);
// Cmd 545: turn the camera to a track mask's pPos/tPos/ zPos. `mask` is one
// of parseShelter's trackMasks.
QByteArray trackAreaBody(const QVariantMap &mask);
QVariantMap parseNightVisionMode(const QByteArray &xml);
QByteArray buildNightVisionMode(int channel, const QVariantMap &value);
QVariantMap parseNightVisionScene(const QByteArray &xml);
QByteArray buildNightVisionScene(int channel, const QVariantMap &value);
QByteArray queryNightVisionScene(int channel, const QVariantMap &args);
QVariantMap parseIspScene(const QByteArray &xml);
QByteArray buildIspScene(int channel, const QVariantMap &value);
QByteArray queryIspScene(int channel, const QVariantMap &args);
QVariantMap parseHumanBlur(const QByteArray &xml);
QVariantMap parseMdSens(const QByteArray &xml);
QByteArray buildMdSens(int channel, const QVariantMap &value);
QVariantMap parseImageDetect(const QByteArray &xml);
QByteArray buildImageDetect(int channel, const QVariantMap &value);
QVariantMap parseSoundDetect(const QByteArray &xml);
QByteArray buildSoundDetect(int channel, const QVariantMap &value);
// YOLO-World detect config (cmd 628/629): items [{type, sensitivity,
// stayTime, min/maxTargetWidth/Height, labels}], width/height/area,
// targetSizeSeparate, yoloVersion, supportLabel, range. Writes take
// value["patch"] = [{type, field: value...}].
QVariantMap parseYoloWorld(const QByteArray &xml);
QByteArray buildYoloWorld(int channel, const QVariantMap &value);
QVariantList yoloPatched(const QVariantMap &value);
bool yoloWorldSupported(const QHash<QString, int> *ability);
bool imageDetectSupported(const QHash<QString, int> *ability);
QVariantMap imageDetectRange(const QHash<QString, int> *ability);
QVariantMap parseDoorbellButtonAudio(const QByteArray &xml);
QByteArray buildDoorbellButtonAudio(int channel, const QVariantMap &value);
QVariantMap parseAudioFileList(const QByteArray &xml);
QVariantMap parseAutoReply(const QByteArray &xml);
QByteArray buildAutoReply(int channel, const QVariantMap &value);
QByteArray buildAudioFileList(int channel, const QVariantMap &value);
QByteArray buildHubAudioFileList(int channel, const QVariantMap &value);
QByteArray deleteAudioFileBody(int channel, int id);
QByteArray importAudioFileBody(int channel, qint64 fileSize, const QString &format);
QByteArray saveAudioFileBody(int channel, const QString &type, const QString &fileName,
                             const QString &format);
QVariantMap parseDoorbellLedRgb(const QByteArray &xml);
QVariantMap parseSceneMode(const QByteArray &xml);
bool sceneModeSupported(const QHash<QString, int> *ability);
QVariantMap sceneModeRange(const QHash<QString, int> *ability);
QVariantMap parseSceneStatus(const QByteArray &xml);
QByteArray buildSceneModeCfg(int channel, const QVariantMap &v);
QVariantMap parseSceneIdList(const QByteArray &xml);
QByteArray querySceneId(int channel, const QVariantMap &args);
QVariantMap parseScene(const QByteArray &xml);
QByteArray buildScene(int channel, const QVariantMap &v);
bool sceneScheduleV2Supported(const QHash<QString, int> *ability);
QVariantMap parseSceneScheduleV2(const QByteArray &xml);
QVariantMap parseSceneScheduleV1(const QByteArray &xml);
QByteArray buildSceneScheduleV2(int channel, const QVariantMap &v);
// Timed Sleep (423/424, device level) and Privacy Mode (574/575, channel
// level) (BaichuanFeaturesSleep.cpp).
QVariantMap parsePowerSaving(const QByteArray &xml);
QByteArray buildPowerSaving(int channel, const QVariantMap &v);
bool powerSavingSupported(const QHash<QString, int> *ability);
QVariantMap parseSleepCfg(const QByteArray &xml);
QByteArray buildSleepState(int channel, const QVariantMap &v);
QByteArray buildSleepPosition(int channel, const QVariantMap &v);
// The privacy-mode report, cmd 623: each item's channel (an index into the
// device's channel list) and state. Empty when the report can't be read.
constexpr quint32 kCmdSleepStatusReport = 623;
struct SleepStatusItem {
    int channel = 0;
    bool sleep = false;
};
QList<SleepStatusItem> parseSleepStatusReport(const QByteArray &xml, bool *ok = nullptr);
// False when it would refuse it, else atoi's value.
bool sdkXmlInt(QStringView text, int *out);
// Arming Rules / IFTTT (685, 668, 665-667; BaichuanFeaturesIfttt.cpp).
// Ids value {ids, linkageMaxNum, timeRangeMaxNum}, range {actions, md, types,
// yolo, smart}; rules value {rules: [{id, name, enable, abandon,
// description, timeRange [{startHour, startMin, endHour, endMin, weekday}],
// timer, srcType, srcChannel, ioType, alarmType [names], alarmBits,
// aiCondition [{aiType, aiName}], customAi, dstType, dstChannel, actions
// {record, ftp, email, push, speaker, cloud, io, ioBitmap}}]}.
bool iftttSupported(const QHash<QString, int> *ability);
// Fisheye settings (443/444), binocular Image Stitching (417/418) and
// Cross-Camera Events (795/796, host) (BaichuanFeaturesLens.cpp). {value,
// range, initial}; cross-camera {enable, chnbits}.
QVariantMap parseFishEyeCfg(const QByteArray &xml);
QByteArray buildFishEyeCfg(int channel, const QVariantMap &v);
bool fishEyeCfgSupported(const QHash<QString, int> *ability);
QVariantMap parseBinoStitchCfg(const QByteArray &xml);
QByteArray buildBinoStitchCfg(int channel, const QVariantMap &v);
bool binoStitchSupported(const QHash<QString, int> *ability);
QVariantMap parseCrossCameraTrack(const QByteArray &xml);
// Alert Training (BaichuanFeaturesAiSample.cpp): 854/855 overview, 856-858
// sample query, 859 batch.
QVariantMap parseAiSampleOverview(const QByteArray &xml);
QByteArray buildAiSampleOverview(int channel, const QVariantMap &v);
bool aiAlarmSampleSupported(const QHash<QString, int> *ability);
QByteArray buildAiSampleQuery(const QVariantMap &filter);
QVariantMap parseAiSampleQueryReply(const QByteArray &xml);
QByteArray buildAiSampleBatch(const QStringList &ids, const QString &op);
QStringList parseAiSampleBatchFailed(const QByteArray &xml, bool *parsed = nullptr);
// Event History (BaichuanFeaturesEventLog.cpp): 516 open, 517 next page,
// 518 close, 519 brief. Times are "yyyy-MM-dd HH:mm:ss" (device local).
bool eventLogSupported(const QHash<QString, int> *ability);
bool eventLogBriefSupported(const QHash<QString, int> *ability);
QString eventLogAlarmText(quint64 bits);
QStringList eventLogAlarmTypes(const QHash<QString, int> *ability);
bool eventTypeListSupported(const QHash<QString, int> *ability);
QStringList eventLogRnTypes(const QString &wireAlarmType);
QStringList parseEventTypeList(const QByteArray &xml);
QByteArray buildEventLogOpen(const QVariantMap &filter);
QByteArray buildEventLogNext(qint64 handle, int maxEventCount);
QByteArray buildEventLogClose(qint64 handle);
QVariantMap parseEventLogOpen(const QByteArray &xml);
QVariantMap parseEventLogPage(const QByteArray &xml);
QByteArray lz4BlockDecode(const QByteArray &in, int rawSize);
QByteArray buildEventLogBrief(const QVariantMap &filter);
QByteArray queryEventLogBrief(int channel, const QVariantMap &args);
QVariantMap parseEventLogBrief(const QByteArray &xml);
// Cross-camera clusters of a mode-4 search (BaichuanEventLogClusters.cpp):
// one per search handle.
struct EventLogClusters {
    struct Cluster {
        bool finished = false;
        QVariantList events;
    };
    QHash<QString, Cluster> byTrack; // trackId -> its events so far
    // Files each event with a trackList under its tracks (adding "trackInfo")
    // and returns the list rows.
    QVariantList merge(const QVariantList &events);
    void finishAll();
};
// isClusterEvent / isSingletonClusterEvent.
bool isClusterEvent(const QVariantMap &event);
bool isSingletonClusterEvent(const QVariantMap &event);
// Start times "yyyy-MM-dd HH:mm:ss" more than maxSpan s apart; never when
// maxSpan <= 0.
bool clusterSpanExceeded(const QString &firstStart, const QString &lastStart, qint64 maxSpan);
QByteArray buildEventLogDetail(const QString &detailId);
QVariantMap parseEventLogDetail(const QByteArray &xml);
QVariantList clipInfoFeatureTags(const QString &clipInfo);
// The file name an exported imageName is saved under (its last non-empty path
// part, else the name itself).
QString exportImageFileName(const QString &imageName);
// Wire 511 access users (BaichuanFeaturesAccessUser.cpp): the playback
// permission of an authCode login.
QVariantMap parseAccessUserCfg(const QByteArray &xml);
bool accessUserPlaybackAllowed(const QVariantMap &cfg, const QString &userName);
bool accessUserCfgSupported(const QHash<QString, int> *a);
// The authCode login's channelAbility ("" when the user isn't listed) and the
// channel filter on it (BaichuanFeaturesAccessUser.cpp).
QString accessUserChannelAbility(const QVariantMap &cfg, const QString &userName);
bool channelAbilityAllows(const QString &channelAbility, int slotCount, int channel);
// Smart Security Summary (BaichuanFeaturesAiSummary.cpp): 750 AI boost
// info, 757 summary report info, 758 summary report query.
bool aiBoostSupported(const QHash<QString, int> *ability);
QVariantMap parseAiBoostInfo(const QByteArray &xml);
QVariantMap parseSummaryReportInfo(const QByteArray &xml);
bool summaryReportStructured(const QVariantMap &summaryReportInfo);
QByteArray buildSummaryReportQuery(const QVariantMap &filter);
QString summaryAlarmTypeName(const QString &wire);
QVariantMap parseSummaryReportQuery(const QByteArray &xml);
QVariantList mergeSummaryAlarmTypes(const QVariantList &types);
QVariantList summaryClipLabels(const QString &clipInfo);
QVariantList summaryDeviceList(const QVariantList &slotList, bool nvr);
quint64 summaryChannelBits(const QVariantList &slotList);
QByteArray buildCrossCameraTrack(int channel, const QVariantMap &v);
bool crossCameraTrackSupported(const QHash<QString, int> *ability);
QVariantMap parseIftttIdList(const QByteArray &xml);
QVariantMap iftttRange(const QHash<QString, int> *ability);
QByteArray queryIftttRules(int channel, const QVariantMap &args);
QVariantMap parseIftttRules(const QByteArray &xml);
QByteArray buildIftttAdd(int channel, const QVariantMap &v);
QByteArray buildIftttUpdate(int channel, const QVariantMap &v);
QByteArray buildIftttDelete(int channel, const QVariantMap &v);
bool sleepModeSupported(const QHash<QString, int> *ability);
QVariantMap sleepModeRange(const QHash<QString, int> *ability);
// cmd 109 snapshot request, and the picture size its first reply announces
// (-1 when absent).
QByteArray snapBody(int channel, bool subStream);
qint64 snapPictureSize(const QByteArray &xml);
QVariantMap parseLedState(const QByteArray &xml);
QByteArray buildLedState(int channel, const QVariantMap &value);
QByteArray buildDoorbellLedRgb(int channel, const QVariantMap &value);
bool doorbellLedRgbSupported(const QHash<QString, int> *ability);
QByteArray buildHumanBlur(int channel, const QVariantMap &value);
QVariantMap parseEncodeCfg(const QByteArray &xml);
// Whether a cmd-56 reply is `channel`'s own and has a main stream with a size.
bool encodeCfgHasMain(const QByteArray &xml, int channel);
QByteArray buildEncodeCfg(int channel, const QVariantMap &value);
QVariantMap encodeCfgRange(const QHash<QString, int> *ability);
QVariantMap parseEncodeTable(const QByteArray &xml);
QVariantMap parseOsd(const QByteArray &xml);
QByteArray buildOsd(int channel, const QVariantMap &value);
QVariantMap parseIspDefaults(const QByteArray &xml);
QVariantMap ispDefaultsRange(const QHash<QString, int> *ability);
QVariantMap parseEmail(const QByteArray &xml);
QByteArray buildEmail(int channel, const QVariantMap &value);
bool emailSupported(const QHash<QString, int> *ability);
QVariantMap emailRange(const QHash<QString, int> *ability);
QVariantMap parseFtp(const QByteArray &xml);
QByteArray buildFtp(int channel, const QVariantMap &value);
bool ftpSupported(const QHash<QString, int> *ability);
QVariantMap ftpRange(const QHash<QString, int> *ability);
QVariantMap parseBuzzerEnable(const QByteArray &xml);
QByteArray buildBuzzerEnable(int channel, const QVariantMap &value);
bool buzzerEnableSupported(const QHash<QString, int> *ability);
bool nvrMainSwitchSupported(const QHash<QString, int> *ability);
QVariantMap parseAiSnapTlps(const QByteArray &xml);
QByteArray buildAiSnapTlps(int channel, const QVariantMap &value);
bool aiSnapTlpsSupported(const QHash<QString, int> *ability);
// BaichuanFeaturesPolygonMask.cpp (wire 820/821).
QVariantMap parsePolygonMask(const QByteArray &xml);
QByteArray buildPolygonMask(int channel, const QVariantMap &value);
bool polygonMaskSupported(const QHash<QString, int> *ability);
// How many points an area of `points` corners is sent with: the smallest
// count the camera takes, 0 = none.
int polygonMaskPointCount(int points, int maxPoints, const QVariantList &validCounts);
bool polygonMaskReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
// BaichuanFeaturesChannels.cpp: an NVR's or hub's cameras.
inline constexpr quint32 kCmdDevManageAdd = 497;
inline constexpr quint32 kCmdDevManageRemove = 498;
inline constexpr quint32 kCmdDeviceScan = 448;
QVariantMap parseUiCfg(const QByteArray &xml);
QByteArray buildUiCfg(int channel, const QVariantMap &value);
bool uiCfgSupported(const QHash<QString, int> *ability);
bool deviceManagementSupported(const QHash<QString, int> *ability);
// {channel, chnType, port, proto, ip, uid, userName, password}
QByteArray buildDevManage(const QVariantMap &device);
// netType: 0 = cameras with an IP address, 1 = by UID (battery cameras).
QByteArray buildDeviceScan(int netType);
QVariantList parseDeviceScan(const QByteArray &xml, int netType);
// Both searches in one list, an IP result replacing the same UID's other one.
QVariantList mergeDeviceScans(const QVariantList &byUid, const QVariantList &byIp);
// The 497 reply: {channel (-1 = none), remainTimes, unlockTime (seconds)}.
QVariantMap parseDevManageReply(const QByteArray &xml);
QVariantMap parseSnapTlpsEnable(const QByteArray &xml);
QByteArray buildSnapTlpsEnable(int channel, const QVariantMap &value);
bool snapTlpsEnableSupported(const QHash<QString, int> *ability);
QVariantMap parseBuzzerTask(const QByteArray &xml);
QByteArray buildBuzzerTask(int channel, const QVariantMap &value);
bool buzzerTaskSupported(const QHash<QString, int> *ability);
QVariantMap buzzerTaskRange(const QHash<QString, int> *ability);
QVariantMap parseMdAlarmAudio(const QByteArray &xml);
QByteArray buildMdAlarmAudio(int channel, const QVariantMap &value);
bool mdAlarmAudioSupported(const QHash<QString, int> *ability);
QVariantMap parseEmailEnable(const QByteArray &xml);
QByteArray buildEmailEnable(int channel, const QVariantMap &value);
QVariantMap parseFtpEnable(const QByteArray &xml);
QByteArray buildFtpEnable(int channel, const QVariantMap &value);
QVariantMap parseEmailTask(const QByteArray &xml);
QByteArray buildEmailTask(int channel, const QVariantMap &value);
bool emailTaskSupported(const QHash<QString, int> *ability);
QVariantMap emailTaskRange(const QHash<QString, int> *ability);
QVariantMap parseFtpTask(const QByteArray &xml);
QVariantMap parseRecordSchedule(const QByteArray &xml);
QByteArray buildRecordSchedule(int channel, const QVariantMap &v);
QVariantMap recordScheduleRange(const QHash<QString, int> *ability);
QVariantMap parseAiExtRec(const QByteArray &xml);
QByteArray buildAiExtRec(int channel, const QVariantMap &value);
bool aiExtRecSupported(const QHash<QString, int> *ability);
QVariantMap parseAiEnhanceDetect(const QByteArray &xml);
QByteArray buildAiEnhanceDetect(int channel, const QVariantMap &value);
bool aiEnhanceDetectSupported(const QHash<QString, int> *ability);
// Battery state for the Recording page (BaichuanFeaturesBattery.cpp, read
// only): batteryInfo 253 {powerSupplyStatus, hasPowerSupplyStatus} + range
// {supportBatteryMode, supportAdapterMode}; batteryMode 626 {mode,
// recordTimeSec, aiExtendRecord, supportAiExtendRecord}; adapterWorkMode 771
// {adapterWorkMode}.
bool batteryDeviceSupported(const QHash<QString, int> *ability);
QVariantMap parseBatteryInfo(const QByteArray &xml);
QVariantMap batteryInfoRange(const QHash<QString, int> *ability);
// Online-time tip gate (BaichuanFeaturesBattery.cpp): previewReplayLimit 469
// (host) {closeLimit, isLimit}, gate host <previewReplayLimit> bit 0.
QVariantMap parsePreviewReplayLimit(const QByteArray &xml);
bool previewReplayLimitSupported(const QHash<QString, int> *ability);
// Battery page (BaichuanFeaturesBattery.cpp): batteryMode 626 /
// 627 ({mode} alone = mode-only write), adapterWorkMode 771 / 772,
// adapterWorkModeDiy 779 / 780.
QVariantMap parseBatteryMode(const QByteArray &xml);
QByteArray buildBatteryMode(int channel, const QVariantMap &value);
bool batteryModeSupported(const QHash<QString, int> *ability);
bool batteryModeReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
QVariantMap parseAdapterWorkMode(const QByteArray &xml);
QByteArray buildAdapterWorkMode(int channel, const QVariantMap &value);
bool adapterWorkModeSupported(const QHash<QString, int> *ability);
QVariantMap parseAdapterWorkModeDiy(const QByteArray &xml);
QByteArray buildAdapterWorkModeDiy(int channel, const QVariantMap &value);
// Battery page part 2 (BaichuanFeaturesBatteryPower.cpp): batteryType 767 /
// 768 {dryBatteryType, rangeDryBatteryType}; doorLock 797 / 798
// {selfReturning, unlock, enable} (a write sends unlock when >= 0, else
// enable); the battery doorbell's power switch, wire 805 (dryRun = check
// only), whose reply status switchBatteryAdapterModeCode maps to 130 / 131 /
// 132 (0 = other).
QVariantMap parseBatteryType(const QByteArray &xml);
QByteArray buildBatteryType(int channel, const QVariantMap &value);
bool batteryTypeSupported(const QHash<QString, int> *ability);
QVariantMap parseDoorLock(const QByteArray &xml);
QByteArray buildDoorLock(int channel, const QVariantMap &value);
bool doorLockSupported(const QHash<QString, int> *ability);
constexpr quint32 kCmdBatteryInfo = 253;
constexpr quint32 kCmdDoorLockGet = 797;
constexpr quint32 kCmdDoorLockSet = 798;
constexpr quint32 kCmdSwitchBatteryAdapterMode = 805;
QByteArray buildSwitchBatteryAdapterMode(bool adapter, bool dryRun);
int switchBatteryAdapterModeCode(int status);
// Customer Flow Analysis (BaichuanFeaturesFlow.cpp). flowCross 716/717,
// flowRegion 718/719 (channel; the *Host variants are the NVR page's own,
// channelId -1): value {maxNum, point min/max, enable / enableMap, items,
// initial}; writes {op add|delete|modify|switch, item, enable | enableMap}.
// heatmapCfg 721/722 (host): {mainEnable, enableBitmap}. flowDataDelete 725
// (write-only): {type, indexMap}.
QVariantMap parseFlowCross(const QByteArray &xml);
QVariantMap parseFlowRegion(const QByteArray &xml);
QByteArray buildFlowCross(int channel, const QVariantMap &value);
QByteArray buildFlowRegion(int channel, const QVariantMap &value);
QByteArray buildFlowCrossHost(int channel, const QVariantMap &value);
QByteArray buildFlowRegionHost(int channel, const QVariantMap &value);
QVariantMap parseNothingFlow(const QByteArray &xml);
// Delete recordings (<DeleteRecordFile>, 650, write-only), channel;
// BaichuanFeaturesRecDelete.cpp. {chnbits, streamType, merge, start, end}.
QByteArray buildRecordDelete(int channel, const QVariantMap &value);
QByteArray buildFlowDataDelete(int channel, const QVariantMap &value);
QByteArray buildFlowDataDeleteHost(int channel, const QVariantMap &value);
bool flowCrossSupported(const QHash<QString, int> *ability);
bool flowRegionSupported(const QHash<QString, int> *ability);
QVariantMap parseHeatmapCfg(const QByteArray &xml);
QByteArray buildHeatmapCfg(int channel, const QVariantMap &value);
bool heatmapSupported(const QHash<QString, int> *ability);
QVariantMap heatmapRange(const QHash<QString, int> *ability);
bool flowReadBackMatches(const QString &feature, const QVariantMap &wanted, const QVariantMap &after);
QVariantMap parseTamperAlarm(const QByteArray &xml);
QByteArray buildTamperAlarm(int channel, const QVariantMap &value);
bool tamperAlarmSupported(const QHash<QString, int> *ability);
// HomeKit pairing state, read only (BaichuanFeaturesHomeKit.cpp).
QVariantMap parseHomeKitInfo(const QByteArray &xml);
bool homeKitInfoSupported(const QHash<QString, int> *ability);

// Smart battery mode (451/452) and Trigger Recording (MD chnHandleType,
// 46/47), channel; BaichuanFeaturesPowerMode.cpp. Long-run pre-record
// (longRunModeCfg, 594/595), channel; BaichuanFeaturesPreRecord.cpp.
QVariantMap parsePreRecord(const QByteArray &xml);
// Photo record (<photoRecord>, 479/480), channel; BaichuanFeaturesPhoto.cpp.
QVariantMap parsePhotoRecord(const QByteArray &xml);
QByteArray buildPhotoRecord(int channel, const QVariantMap &value);
bool photoRecordSupported(const QHash<QString, int> *ability);
bool photoRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
QByteArray buildPreRecord(int channel, const QVariantMap &value);
bool preRecordSupported(const QHash<QString, int> *ability);
bool preRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
QVariantMap parsePowerMode(const QByteArray &xml);
QByteArray buildPowerMode(int channel, const QVariantMap &value);
bool powerModeSupported(const QHash<QString, int> *ability);
QVariantMap powerModeRange(const QHash<QString, int> *ability);
bool powerModeReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
QVariantMap parseMdTriggerRecord(const QByteArray &xml);
QByteArray buildMdTriggerRecord(int channel, const QVariantMap &value);
bool mdTriggerRecordSupported(const QHash<QString, int> *ability);
bool mdTriggerRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
// The camera Record switch's routes and its scene-mode alarm types
// (BaichuanFeaturesSceneAlarm.cpp).
QVariantMap parseSceneAlarm(const QByteArray &xml);
QByteArray buildSceneAlarm(int channel, const QVariantMap &value);
bool sceneAlarmSupported(const QHash<QString, int> *ability);
QVariantMap sceneAlarmRange(const QHash<QString, int> *ability);
bool sceneAlarmReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
bool mdRecordSelfSupported(const QHash<QString, int> *ability);
bool rfAlarmRecSupported(const QHash<QString, int> *ability);
QVariantMap parseRfAlarmRec(const QByteArray &xml);
QByteArray buildRfAlarmRec(int channel, const QVariantMap &value);
// The battery pack paired to a large-battery camera (449/450, channel 0;
// BaichuanFeaturesBatteryPack.cpp).
QVariantMap parseLargeBattery(const QByteArray &xml);
QByteArray buildLargeBattery(int channel, const QVariantMap &value);
bool largeBatterySupported(const QHash<QString, int> *ability);
QVariantMap largeBatteryRange(const QHash<QString, int> *ability);
bool largeBatteryAddressValid(const QString &address);
// Remaining-charge statistics (259; BaichuanFeaturesBatteryStats.cpp).
QVariantMap parseBatteryAnalysis(const QByteArray &xml);
bool batteryAnalysisSupported(const QHash<QString, int> *ability);

// Sports Mode (852/853, channel; BaichuanFeaturesSport.cpp).
QVariantMap parseSportRecordCfg(const QByteArray &xml);
QByteArray buildSportRecordCfg(int channel, const QVariantMap &value);
bool sportRecordSupported(const QHash<QString, int> *ability);
bool sportRecordReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
// The cmd-199 half of the gate, for the live view (no login DeviceInfo):
// <recordCfg> bit 10 on the host record (lone camera) or the channel's item.
bool sportRecordAbilityBit(const QHash<QString, int> &host, const QString &deviceType, bool sdCard, int diskNum);
// A cmd-860 push.
constexpr quint32 kCmdSportRecordStatus = 860;
struct SportStatus {
    bool valid = false;
    int status = 0; // 0 stopped, 1 recording, 2 countdown
    int remainTime = 0; // countdown seconds left
    qint64 startTime = 0; // epoch seconds
};
SportStatus parseSportStatus(const QByteArray &xml);

// Expansion devices (BaichuanFeaturesExpansion.cpp): a lone camera's DK1
// dongle kit and the RLA-BP1 battery packs paired to it.
constexpr quint32 kCmdDingDongUpgradeStat = 598;
constexpr quint32 kCmdLargeBatteryStatus = 636;
constexpr quint32 kCmdLargeBatteryInfo = 637;
constexpr quint32 kCmdSetLargeBatteryInfo = 638;
constexpr quint32 kCmdPeripheralList = 639;
constexpr quint32 kCmdDongleSub1gCtrl = 660;
constexpr quint32 kCmdPairedDongleList = 661;
constexpr quint32 kCmdDongleDevOpt = 662;
constexpr quint32 kCmdDongleScanReport = 663; // push
constexpr quint32 kCmdDongleSensorInfo = 664;
constexpr quint32 kCmdSetLargeBatteryStatus = 684;
struct ExpansionAbility {
    bool peripheralList = false;  // host <IOTLink> bit 3
    bool upgradeStat = false;     // host <IOTLink> bit 8
    bool pairBatteryPack = false; // host <DK1Version> bit 0
};
ExpansionAbility expansionAbility(const QHash<QString, int> &host);
int peripheralTypeCode(const QString &type);
QVariantList parsePeripheralList(const QByteArray &xml);
QVariantMap parseDongleList(const QByteArray &xml);
QVariantMap parseDongleSensorInfo(const QByteArray &xml);
QVariantMap parseLargeBatteryInfo(const QByteArray &xml);
QVariantMap parseLargeBatteryStatus(const QByteArray &xml);
QVariantList parseDingDongUpgradeState(const QByteArray &xml);
QByteArray buildLargeBatteryQuery(qint64 deviceId, const QString &deviceType);
QByteArray buildLargeBatteryInfo(qint64 deviceId, const QString &deviceType, const QString &name);
QByteArray buildLargeBatteryStatusQuery(qint64 deviceId);
QByteArray buildBpLight(qint64 deviceId, bool on);
QByteArray buildSub1gCtrl(const QString &ctrl);
QByteArray buildDongleDevOpt(bool pair, qint64 id);
QVariantMap parsePostRecordTime(const QByteArray &xml);
bool postRecordTimeSupported(const QHash<QString, int> *ability);
QVariantMap postRecordTimeRange(const QHash<QString, int> *ability);
QVariantMap parseRecordEnable(const QByteArray &xml);
QByteArray buildRecordEnable(int channel, const QVariantMap &value);
QVariantMap parseNvrRecordCfg(const QByteArray &xml);
QByteArray buildNvrRecordCfg(int channel, const QVariantMap &value);
bool nvrRecordSupported(const QHash<QString, int> *ability);
QVariantMap nvrRecordRange(const QHash<QString, int> *ability);
QByteArray buildFtpTask(int channel, const QVariantMap &value);
bool mdAlarmEmailSupported(const QHash<QString, int> *ability);
QVariantMap parseRfAlarmEmail(const QByteArray &xml);
QByteArray buildRfAlarmEmail(int channel, const QVariantMap &value);
bool rfAlarmEmailSupported(const QHash<QString, int> *ability);
QByteArray rfAlarmExtension(int channel, const QVariantMap &value);
// Ability-only gates (no device read; getCommand 0), BaichuanFeaturesGates.cpp.
QVariantMap detectGatesRange(const QHash<QString, int> *ability);
QVariantMap displayGatesRange(const QHash<QString, int> *ability);
// The playback Event Type filter rows (BaichuanFeaturesGates.cpp).
QVariantMap playbackEventGatesRange(const QHash<QString, int> *ability);
QVariantMap soundGatesRange(const QHash<QString, int> *ability);
// The doorbell's Chime page (BaichuanFeaturesChime.cpp): the Reolink Chime,
// the existing wired chime and their gates (<doorbellVersion> bits).
QVariantMap chimeGatesRange(const QHash<QString, int> *ability);
constexpr quint32 kCmdChimeCtrl = 483;
constexpr quint32 kCmdChimeList = 484;
constexpr quint32 kCmdChimeDevOpt = 485;
constexpr quint32 kCmdChimeCfg = 486;
constexpr quint32 kCmdSetChimeCfg = 487;
constexpr quint32 kCmdChimeScanReport = 490; // push
constexpr quint32 kCmdChimeSilent = 609;
constexpr quint32 kCmdSetChimeSilent = 610;
QVariantMap parseChimeList(const QByteArray &xml);
QVariantMap parseChimeOption(const QByteArray &xml);
QByteArray buildChimeOptionQuery(qint64 id);
QByteArray buildChimeOption(qint64 id, int volume, bool ledOn, const QString &name);
QByteArray buildChimeRing(qint64 id, int musicId);
QByteArray buildChimePair(bool pair, qint64 id);
QVariantMap parseChimeCfg(const QByteArray &xml);
QByteArray buildChimeCfg(const QVariantList &paired);
// ctrl = the JSON names (exitPairingMode ... oneWaySucc); type/open/time
// only for setMachineDingDongState.
QByteArray buildChimeCtrl(const QString &ctrl, const QString &type = {}, bool open = false, int time = 0);
QVariantMap parseChimeCtrl(const QByteArray &xml);
QByteArray buildChimeSilentQuery(qint64 id);
QByteArray buildChimeSilent(qint64 id, bool enable, int duration);
QVariantMap parseChimeSilent(const QByteArray &xml);
QVariantList chimeSilentDurations();
QByteArray audioAlarmPlayBody(int channel, int playMode, int times, int duration = 0, int onOff = 0);

// The live view's siren button: the cmd-199 item's <audioVersion> bit 2 when
// listed, else no.
inline bool supportManualRingDown(const QHash<QString, int> &item)
{
    const auto it = item.constFind(QStringLiteral("audioVersion"));
    return it != item.cend() && (it.value() & 0x4) != 0;
}
inline bool isDoorbellChannelType(const QHash<QString, int> &item)
{
    return item.value(QStringLiteral("@channelType"), -1) == 4;
}
// Home Hub Notification / Alarm Volume (cmd 504/505, BaichuanFeaturesAudio.cpp).
QVariantMap parseDeviceAudioCfg(const QByteArray &xml);
QByteArray buildDeviceAudioCfg(int channel, const QVariantMap &value);
QVariantMap deviceAudioCfgRange(const QHash<QString, int> *ability);
QByteArray playAudioFileBody(int channel, int id, int timeout);
QVariantMap lightGatesRange(const QHash<QString, int> *ability);
QVariantMap entryGatesRange(const QHash<QString, int> *ability);
bool dayNightThresholdSupported(const QHash<QString, int> *ability);
bool whistleMdSupported(const QHash<QString, int> *ability);
bool whistleRfSupported(const QHash<QString, int> *ability);
// BaichuanFeaturesPir.cpp: the PIR page's RF alarm and Out-of-View Detection.
QVariantMap parseRfAlarmCfg(const QByteArray &xml);
QByteArray buildRfAlarmCfg(int channel, const QVariantMap &value);
QVariantMap rfAlarmCfgRange(const QHash<QString, int> *ability);
QByteArray buildRfAlarmEnable(int rfId, bool on);
bool rfConfigAbility(const QHash<QString, int> &item, const QHash<QString, int> &host, int loginRfNumber,
                     bool device);
bool rfAlarmCfgSupported(const QHash<QString, int> *ability);
// Smart Linking (BaichuanFeaturesIotLink.cpp): the camera's IoT actions
// (394/395), the IoT device's bind list (393) and the 391/392 bind body.
QVariantMap parseIotAction(const QByteArray &xml);
QByteArray buildIotActionSet(int channel, const QVariantMap &value);
bool iotActionSupported(const QHash<QString, int> *ability);
QVariantMap iotActionRange(const QHash<QString, int> *ability);
QVariantMap iotLinkGatesRange(const QHash<QString, int> *ability);
QVariantMap parseIotBindInfo(const QByteArray &xml);
QVariantMap iotBindInfoRange(const QHash<QString, int> *ability);
QByteArray iotBindBody(const QString &name, const QString &uid, const QString &user, const QString &password,
                       int deviceType, bool bind);
// DC Output (617/618, channel; BaichuanFeaturesDcOutput.cpp).
QVariantMap parseDcOutput(const QByteArray &xml);
QByteArray buildDcOutput(int channel, const QVariantMap &value);
bool dcOutputSupported(const QHash<QString, int> *ability);
QVariantMap parsePirMotion(const QByteArray &xml);
QByteArray buildPirMotion(int channel, const QVariantMap &value);
bool pirMotionSupported(const QHash<QString, int> *ability);
QVariantMap parseRfAlarmAudio(const QByteArray &xml);
QByteArray buildRfAlarmAudio(int channel, const QVariantMap &value);
// BaichuanFeaturesWhiteLed.cpp: the floodlight / spotlight and Light Alarm
// pages' FloodlightTask.
QVariantMap parseWhiteLed(const QByteArray &xml);
QByteArray buildWhiteLed(int channel, const QVariantMap &value);
QVariantMap whiteLedRange(const QHash<QString, int> *ability);
bool whiteLedSupported(const QHash<QString, int> *ability);
bool whiteLedReadBackMatches(const QVariantMap &wanted, const QVariantMap &after);
// BaichuanFeaturesFloodlightV2.cpp: an IoT light's mode schedule, wire 607
// (read: {scheduleList [{index, valid, action, dayMap, days, time, timeStamp}],
// maxNumber}) and 608 (write one {op add|modify|delete, ...item}); gate
// <ledCtrl> bit 16 (supportScheduleModeV2).
QVariantMap parseFloodlightTaskV2(const QByteArray &xml);
QByteArray buildFloodlightTaskV2(int channel, const QVariantMap &value);
bool floodlightTaskV2Supported(const QHash<QString, int> *ability);
// The test actions (host scope): email cmd 141, FTP cmd 194.
QByteArray buildEmailTest(const QVariantMap &value);
QVariantMap parseEmailTest(const QByteArray &xml);
QByteArray buildFtpTest(const QVariantMap &value);
QVariantMap parseFtpTest(const QByteArray &xml);
// Type order.
QStringList sortScheduleTypes(const QStringList &types);
bool isSmartAiScheduleType(const QString &type);
// Smart AI rules (527/528 line crossing, 529/530 zone intrusion, 531/532
// zone loitering, 549/550 forgotten object, 551/552 object removal): the
// reply is {maxNum, pointMinNum, pointMaxNum, separateCfg, supportTargetSize?,
// items: [{index, location, name, sensitivity, aiType: [...], stayTime |
// timeThresh, direction, min/maxTargetWidth/Height, points: [{x, y}],
// imageName?, ptzPos?}]}; a write is {op: add|modify|delete, item}.
#define RL_SMART_AI_DECL(N, n)                                                                     \
    QVariantMap parse##N(const QByteArray &xml);                                                   \
    QByteArray build##N(int channel, const QVariantMap &value);                                    \
    bool n##Supported(const QHash<QString, int> *ability);                                         \
    QVariantMap n##Range(const QHash<QString, int> *ability);
RL_SMART_AI_DECL(SmartAiCrossline, smartAiCrossline)
RL_SMART_AI_DECL(SmartAiIntrusion, smartAiIntrusion)
RL_SMART_AI_DECL(SmartAiLoitering, smartAiLoitering)
RL_SMART_AI_DECL(SmartAiLegacy, smartAiLegacy)
RL_SMART_AI_DECL(SmartAiLoss, smartAiLoss)
#undef RL_SMART_AI_DECL
bool shelterSupported(const QHash<QString, int> *ability);
bool nightVisionModeSupported(const QHash<QString, int> *ability);

// Horizontal tracking range (cmds 434/435, 433, 420/421; see
// BaichuanFeaturesTrack.cpp). A limit below 0 is unset.
struct TrackLimit {
    bool ok = false; // the reply parsed
    int left = -1;
    int right = -1;
    QString leftImage;
    QString rightImage;
};
TrackLimit parseTrackLimit(const QByteArray &xml);
QByteArray buildTrackLimit(int channel, const TrackLimit &t);
std::optional<int> parsePtzPan(const QByteArray &xml);
// Cmd 433's pPos/tPos/zPos (missing ones 0); empty when the reply has no
// <ptzCurPos><pPos>.
QVariantMap parsePtzPosition(const QByteArray &xml);
QByteArray importImageBody(int channel, qint64 fileSize, const QString &name);
QByteArray exportImageBody(int channel, const QString &name, const QString &storageType = {});
// AI auto-tracking cfg (cmd 299/300 tracking fields) and its schedule
// (cmd 436/437); BaichuanFeaturesTrack.cpp.
QVariantMap parseAiTrack(const QByteArray &xml);
QByteArray buildAiTrack(int channel, const QVariantMap &value);
bool aiTrackSupported(const QHash<QString, int> *ability);
QVariantMap aiTrackRange(const QHash<QString, int> *ability);
QVariantMap parseTrackSchedule(const QByteArray &xml);
QByteArray buildTrackSchedule(int channel, const QVariantMap &value);
bool trackScheduleSupported(const QHash<QString, int> *ability);
// Auto Framing (cmd 803/804 feature-track cfg); BaichuanFeaturesTrack.cpp.
QVariantMap parseFeatureTrack(const QByteArray &xml);
QByteArray buildFeatureTrack(int channel, const QVariantMap &value);
bool featureTrackSupported(const QHash<QString, int> *ability);
QVariantMap featureTrackRange(const QHash<QString, int> *ability);
// Which lenses can play back the tracking (featureTrack, 6) stream: bit 0 the
// NORMAL stream group (lens 1), bit 1 the SUB group (an NVR binocular
// channel's lens 2). see BaichuanFeaturesTrack.cpp.
int replayFeatureTrackLenses(const QHash<QString, int> &item, const QHash<QString, int> &host,
                             bool ipcHost);

// Playback covers (wire 298 <CoverPreview>); BaichuanFeaturesCover.cpp.
// destination = the SD-card channel or -1; uid only for a Home Hub.
QList<int> coverFrameNumbers(qint64 durationSec);
QByteArray coverStreamTypeName(int streamType);
int coverStreamType(int fileStreamType, bool binocular, bool previewSubStream);
// desc / frames: the event log cover's (frames 1, 2, 3); empty frames =
// playback's coverFrameNumbers.
QByteArray buildCoverPreview(int channel, int destination, const QString &uid, int streamType,
                             const QDateTime &start, const QDateTime &end, bool desc = false,
                             const QList<int> &frames = {});
// Bit 0: the device supports covers; bit 1: the channel's SD files do;
// bit 2: a Home Hub (the request names the uid).
int playbackCoverCaps(const QHash<QString, int> &item, const QHash<QString, int> &host, int deviceType);
// The ability block's (<replayVersion>) bit 15, the host block for the hub's
// disk (channel -1), the channel item for its SD card. Bit 0 host, bit 1
// channel.
int evtFileFasterCaps(const QHash<QString, int> &item, const QHash<QString, int> &host);
int replaySpeedCaps(const QHash<QString, int> &item, const QHash<QString, int> &host);
int replayV2Caps(const QHash<QString, int> &item, const QHash<QString, int> &host);
bool previewSubStream(const QHash<QString, int> &item, const QHash<QString, int> &host, bool ipcHost);

// True when `after` (a fresh read) holds every value `wanted` asked for.
// Only keys present in `wanted` are compared; lists are compared item by item.
bool readBackMatches(const QString &feature, const QVariantMap &wanted, const QVariantMap &after);
// encodeCfg: the change sets a stream's resolution.
bool encodeResized(const QVariantMap &wanted);
// encodeCfg: what an accepted change left the camera with. `after` is the
// read that followed it; without streams in it (no answer, or an empty one)
// the camera is restarting for a new resolution, or a new video format where
// the device restarts for those, so that is what was sent. Any other change
// is then unconfirmed: empty.
QVariantMap encodeReadBack(const QVariantMap &wanted, const QVariantMap &sent, const QVariantMap &after);
// encodeCfg: a stream still has its old size after a change to another one.
// (A size the camera adjusted is neither.)
bool encodeSizeIgnored(const QVariantMap &wanted, const QVariantMap &before, const QVariantMap &after);

} // namespace rl::bcfeatures
