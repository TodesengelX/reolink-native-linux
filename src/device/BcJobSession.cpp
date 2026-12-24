#include "BcJobSession.h"

namespace rl {

BcJobSession::BcJobSession(std::shared_ptr<BcHostSession> session, BaichuanControl::Params params, Kind kind)
    : m_session(std::move(session)), m_params(std::move(params)), m_kind(kind)
{
}

BcJobSession::~BcJobSession()
{
    close();
    if (m_reserved)
        m_session->releaseReservation();
}

// A read holds no slot for a session of its own, and a device that just
// didn't answer a connection isn't asked again.
bool BcJobSession::mayUseOwn() const
{
    return m_kind == Kind::Write && m_lease->unusedFailure() && !m_lease->connectFailed();
}

bool BcJobSession::openOwn()
{
    m_own = std::make_unique<BaichuanControl>(m_params);
    return m_own->open();
}

bool BcJobSession::reserve()
{
    if (m_session && !m_reserved)
        m_reserved = m_session->reserveSlot();
    return m_reserved;
}

void BcJobSession::setSubChannel(int subChannel)
{
    m_params.subChannel = subChannel;
    if (m_lease)
        m_lease->setSubChannel(subChannel);
    if (m_own)
        m_own->setSubChannel(subChannel);
}

bool BcJobSession::open()
{
    m_own.reset();
    reserve();
    // A read's slot is held by its queue already, so only a write can find
    // none here.
    if (!m_session || (!m_reserved && m_kind == Kind::Write))
        return openOwn();
    m_lease = std::make_unique<BcLease>(m_session, m_params.subChannel, m_params.replyTimeoutMs);
    m_lease->setIdempotent(m_kind == Kind::Read);
    if (m_lease->open())
        return true;
    return mayUseOwn() && openOwn();
}

void BcJobSession::close()
{
    if (m_own)
        m_own->close();
}

bool BcJobSession::isOpen() const
{
    return m_own ? m_own->isOpen() : m_lease && m_lease->isOpen();
}

BcRpc::FailureKind BcJobSession::lastFailure() const
{
    return m_own ? m_own->lastFailure() : m_lease ? m_lease->lastFailure() : FailureKind::None;
}

QString BcJobSession::deviceType() const
{
    return m_own ? m_own->deviceType() : m_lease ? m_lease->deviceType() : QString();
}

bool BcJobSession::requestSent() const
{
    return m_ownSent || (m_lease && m_lease->anySent());
}

QByteArray BcJobSession::exchange(quint32 requestCmd, quint32 responseCmd, int channel, const QByteArray &bodyXml,
                                  const QByteArray &ext, quint16 *statusOut)
{
    if (!m_own) {
        if (!m_lease)
            return {};
        const QByteArray reply = m_lease->exchange(requestCmd, responseCmd, channel, bodyXml, ext, statusOut);
        // The first request found the session gone and no new login to be
        // had, so nothing went out: once, on its own session.
        if (!mayUseOwn() || !openOwn())
            return reply;
    }
    if (m_own->isOpen())
        m_ownSent = true;
    return m_own->exchange(requestCmd, responseCmd, channel, bodyXml, ext, statusOut);
}

bool BcJobSession::transactStream(quint32 cmdId, int channel, const QByteArray &bodyXml,
                                  const std::function<bool(const StreamReply &)> &onReply, int idleTimeoutMs,
                                  const std::atomic<bool> *cancel)
{
    if (!m_own) {
        if (!m_lease)
            return false;
        if (m_lease->transactStream(cmdId, channel, bodyXml, onReply, idleTimeoutMs, cancel))
            return true;
        if (!mayUseOwn() || !openOwn())
            return false;
    }
    if (m_own->isOpen())
        m_ownSent = true;
    return m_own->transactStream(cmdId, channel, bodyXml, onReply, idleTimeoutMs, cancel);
}

} // namespace rl
