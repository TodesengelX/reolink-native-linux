#pragma once

#include "device/BcHostSession.h"
#include "protocol/BaichuanControl.h"

#include <memory>

namespace rl {

// The session one device job (a read or a write queued by DeviceManager)
// talks on, with the BcRpc helpers: the host's shared control session where
// it can be used, else one of its own.
//
// - Read: the shared session (its slot is reserved by HostReadQueue's gate),
//   or its own when the row has none (not signed in yet), within the read
//   slot the job then holds. Requests go again after a dropped connection.
// - Write: the shared session if its slot of the host's budget can be had
//   without waiting, reserved until the job ends. Otherwise, or when the
//   shared session turns out unusable before anything went out (no request,
//   no login, no refusal: BcLease::unusedFailure) for another reason than
//   a connection that just failed, its own session, within the write
//   queue's slot. No request is ever sent twice.
//
// The lens (Params::subChannel) and reply timeout come from the params on
// either session, so the request bytes are the same. Use it on one thread.
class BcJobSession : public BcRpc
{
public:
    enum class Kind { Read, Write };

    BcJobSession(std::shared_ptr<BcHostSession> session, BaichuanControl::Params params, Kind kind);
    ~BcJobSession() override; // close(), and the end of the reservation
    BcJobSession(const BcJobSession &) = delete;
    BcJobSession &operator=(const BcJobSession &) = delete;

    bool open();
    // Closes its own session; the shared one stays open for the next job.
    void close();

    bool isOpen() const override;
    FailureKind lastFailure() const override;
    int subChannel() const override { return m_params.subChannel; }
    void setSubChannel(int subChannel);
    // Takes the shared session's slot now if it is free; false when it isn't
    // (or there is no shared session). open() does so by itself.
    bool reserve();
    // The login DeviceInfo's <type>.
    QString deviceType() const;
    // A request of this job went out. Without a reply (status 0) this tells
    // "the device may have acted on it" from "it never left".
    bool requestSent() const;
    // On the shared session (tests).
    bool shared() const { return m_lease && !m_own; }

    bool transactStream(quint32 cmdId, int channel, const QByteArray &bodyXml,
                        const std::function<bool(const StreamReply &)> &onReply, int idleTimeoutMs = 15000,
                        const std::atomic<bool> *cancel = nullptr) override;

protected:
    QByteArray exchange(quint32 requestCmd, quint32 responseCmd, int channel, const QByteArray &bodyXml,
                        const QByteArray &ext, quint16 *statusOut) override;

private:
    bool mayUseOwn() const;
    bool openOwn();

    std::shared_ptr<BcHostSession> m_session;
    BaichuanControl::Params m_params;
    Kind m_kind;
    bool m_reserved = false;
    bool m_ownSent = false;
    std::unique_ptr<BcLease> m_lease;
    std::unique_ptr<BaichuanControl> m_own; // set: it carries the job
};

} // namespace rl
