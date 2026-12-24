// DeviceManager: the auto reply's audio files ("My Audio"), split out of
// DeviceManager.cpp.
// deleteAudioFile {id} (cmd 348), then the auto reply and the list read
// again.
// The same import / save {type 'replay', fileFormat 'adpcm'} and delete on
// the hub's own channel (-1 for the hub's main device), PCM turned into ADPCM
// always (no AAC branch there). hostLevel selects it.
#include "DeviceManager.h"
#include "device/BcJobSession.h"
#include "TalkSession.h"
#include "core/Log.h"
#include "media/AudioFileCodec.h"
#include "media/VoiceChanger.h"
#include "protocol/BaichuanControl.h"
#include "protocol/BaichuanFeatures.h"

#include <QUrl>
#include <QtConcurrent/QtConcurrent>

namespace rl {

void DeviceManager::prepareReplyAudio(int row, const QUrl &file)
{
    const QString cmd = QStringLiteral("action:prepareAudio");
    if (row < 0 || row >= m_entries.size())
        return;
    m_replyPcm.remove(pcmKey(row));
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    emit settingStarted(row, cmd);
    m_pending.run(&m_featurePool, [this, ref = rowRef(row), cmd, path] {
        QByteArray pcm;
        QString error;
        bool ok = audiofile::decodeToPcm(path, &pcm, &error);
        if (!ok) {
            qCWarning(lcProto) << "reply audio decode failed" << path << error;
            error = tr("Upload failed.");
        } else if (audiofile::pcmDurationMs(pcm) > 10000) {
            ok = false;
            error = tr("The sound may be %1s long at most.").arg(10);
        }
        postToRow(ref, [this, ref, cmd, ok, error, pcm](int row) {
            if (ok)
                m_replyPcm.insert({ref.hostId, ref.channel}, pcm);
            emit settingApplied(row, cmd, ok, error);
        });
    });
}

void DeviceManager::uploadReplyAudio(int row, const QString &name, bool aac, bool hostLevel)
{
    const QString cmd = QStringLiteral("action:uploadAudio");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    const QByteArray pcm = m_replyPcm.take(pcmKey(row));
    if (pcm.isEmpty()) {
        emit settingApplied(row, cmd, false, tr("Upload failed."));
        return;
    }
    emit settingStarted(row, cmd);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = hostLevel ? -1 : qMax(e.channel, 0);
    if (hostLevel)
        aac = false;
    m_writes.enqueue(e.rec.id, [this, ref = rowRef(row), cmd, p, ch, pcm, name, aac] {
        QString error;
        QByteArray data;
        const QString format = aac ? QStringLiteral("aac") : QStringLiteral("adpcm");
        if (aac) {
            if (!audiofile::aacEncode(pcm, &data, &error))
                qCWarning(lcProto) << "reply audio AAC encode failed" << error;
        } else {
            data = audiofile::adpcmEncode(pcm); // empty under one 2048-byte block
        }
        bool ok = false;
        if (data.isEmpty()) {
            error = tr("Upload failed.");
        } else {
            BaichuanControl bc(p);
            if (!bc.open()) {
                error = tr("couldn't connect to the device");
            } else {
                quint16 status = 0;
                int lastPercent = -1;
                const bool sent = bc.uploadBinary(
                    261, ch, bcfeatures::importAudioFileBody(ch, data.size(), ch < 0 ? QString() : format), data,
                    [this, ref, &lastPercent](qint64 done, qint64 total) {
                        const int pct = int(done * 100 / qMax<qint64>(total, 1));
                        if (pct == lastPercent)
                            return;
                        lastPercent = pct;
                        postToRow(ref, [this, pct](int row) { emit uploadProgress(row, pct); });
                    },
                    &status, {}, ch >= 0);
                if (sent) {
                    bc.transact(262, ch, bcfeatures::saveAudioFileBody(ch, QStringLiteral("reply"), name, format),
                                &status);
                    ok = status == 200;
                }
                if (!ok)
                    error = tr("Upload failed.");
                qCInfo(lcProto) << p.host << "reply audio upload" << format << data.size() << "bytes"
                                << "sent" << sent << "status" << status;
                bc.close();
            }
        }
        postToRow(ref, [this, cmd, ok, error](int row) { emit settingApplied(row, cmd, ok, error); });
    });
}

void DeviceManager::deleteAudioFile(int row, int id, bool hostLevel)
{
    const QString cmd = QStringLiteral("action:deleteAudio");
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.isAdmin) {
        emit settingApplied(row, cmd, false, tr("requires an administrator account"));
        return;
    }
    emit settingStarted(row, cmd);
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    const int ch = hostLevel ? -1 : qMax(e.channel, 0);
    runHostJob(row, true, p, [this, ref = rowRef(row), cmd, p, ch, id](BcJobSession &bc) {
        bool ok = false;
        QString error = tr("couldn't connect to the device");
        if (bc.open()) {
            quint16 status = 0;
            bc.transact(348, ch, bcfeatures::deleteAudioFileBody(ch, id), &status);
            ok = status == 200;
            error = ok ? QString() : tr("the device refused the change (%1)").arg(status);
            bc.close();
        }
        qCInfo(lcProto) << p.host << "delete audio file" << id << "ok" << ok;
        postToRow(ref, [this, cmd, ok, error](int row) { emit settingApplied(row, cmd, ok, error); });
    });
}

int DeviceManager::talkState(int row) const
{
    return row >= 0 && row == talkRow() ? m_talkState : 0;
}

void DeviceManager::setTalkMuted(int row, bool muted)
{
    if (m_talk && row == talkRow())
        m_talk->setMuted(muted);
}

bool DeviceManager::talkMixAudio(int row) const
{
    return m_talk && row == talkRow() && m_talkState == TalkSession::Talking && m_talk->mixAudio();
}

void DeviceManager::setTalkListening(int row, bool on)
{
    if (m_talk && row == talkRow())
        m_talk->setListening(on);
}

bool DeviceManager::talkVoiceChanger(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return false;
    const Entry &e = m_entries.at(row);
    return e.talk
           && (e.caps.voiceChanger || e.caps.doorbell
               || (e.rec.kind == QLatin1String("camera") && bcfeatures::isDoorbellModel(e.rec.model)));
}

int DeviceManager::talkVoice(int row) const
{
    return m_talk && row == talkRow() ? m_talk->voice() : 0;
}

void DeviceManager::setTalkVoice(int row, int voice)
{
    if (m_talk && row == talkRow() && voice >= 0 && voice < VoiceChanger::VoiceCount)
        m_talk->setVoice(voice);
}

void DeviceManager::setTalk(int row, bool on)
{
    if (m_talk && (!on || row != talkRow())) {
        // The session closes talk (cmd 11) and reports Idle; the row goes
        // idle now so a second press doesn't wait on the network.
        TalkSession *old = m_talk;
        const int oldRow = talkRow();
        m_talk = nullptr;
        m_talkRef = {};
        m_talkState = 0;
        disconnect(old, &TalkSession::stateChanged, this, nullptr);
        connect(old, &TalkSession::stateChanged, old, [old](int state) {
            if (state == TalkSession::Idle)
                old->deleteLater();
        });
        old->stop();
        if (oldRow >= 0)
            emit talkStateChanged(oldRow, 0, QString());
    }
    if (!on || m_talk)
        return;
    if (row < 0 || row >= m_entries.size())
        return;
    const Entry &e = m_entries.at(row);
    if (!e.talk) {
        emit talkStateChanged(row, 0, tr("This camera doesn't offer two-way talk"));
        return;
    }
    BaichuanControl::Params p;
    p.host = e.rec.addr;
    p.username = e.rec.username;
    p.password = e.password;
    auto *session = new TalkSession(p, qMax(e.channel, 0), this);
    m_talk = session;
    m_talkRef = rowRef(row);
    connect(session, &TalkSession::stateChanged, this, [this, session](int state, const QString &error) {
        if (m_talk != session)
            return;
        // The camera's row now: rows move when a host is removed or rebuilt.
        const int row = talkRow();
        m_talkState = state;
        if (state == TalkSession::Idle) {
            m_talk = nullptr;
            m_talkRef = {};
            session->deleteLater();
        }
        if (row >= 0)
            emit talkStateChanged(row, state, error);
    });
    session->start();
}

} // namespace rl
