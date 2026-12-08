/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "deskflow/ClipboardFileTransfer.h"

#include "base/IEventQueue.h"
#include "base/Log.h"
#include "deskflow/DeskflowException.h"
#include "deskflow/ProtocolUtil.h"
#include "io/IStream.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cstring>
#include <utility>

namespace deskflow {
namespace {

constexpr char kMessage[] = "CFIL%1i%4i%s";
constexpr char kHeader[] = "%1i%4i%4i";
constexpr uint32_t kChunkBytes = 64 * 1024;
constexpr size_t kMaxNameBytes = 255;

bool validFileName(const QString &name)
{
  static const QRegularExpression invalidChars(QStringLiteral(R"([\x00-\x1f<>:"/\\|?*])"));
  static const QRegularExpression reservedName(
      QStringLiteral(R"(^(CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|COM[1-9\x{b9}\x{b2}\x{b3}]|LPT[1-9\x{b9}\x{b2}\x{b3}])$)"),
      QRegularExpression::CaseInsensitiveOption
  );
  return !name.isEmpty() && !name.endsWith(u'.') && !name.endsWith(u' ') && !name.contains(invalidChars) &&
         !name.section(u'.', 0, 0).trimmed().contains(reservedName);
}

} // namespace

struct ClipboardFileTransfer::Packet : EventData
{
  uint8_t type;
  uint32_t id;
  std::string payload;
};

ClipboardFileTransfer::ClipboardFileTransfer(
    IStream *stream, IEventQueue *events, SizeLimit limit, Revision revision, Publish publish
)
    : m_stream(stream),
      m_events(events),
      m_limit(std::move(limit)),
      m_revision(std::move(revision)),
      m_publish(std::move(publish))
{
  m_events->addHandler(EventTypes::ClipboardFileSending, this, [this](const auto &) { sendOffer(); });
  m_events->addHandler(EventTypes::ClipboardFileReceived, this, [this](const auto &event) {
    handleMessage(*static_cast<const Packet *>(event.getDataObject()));
  });
}

ClipboardFileTransfer::~ClipboardFileTransfer()
{
  m_events->removeHandler(EventTypes::ClipboardFileSending, this);
  m_events->removeHandler(EventTypes::ClipboardFileReceived, this);
  resetReceive();
}

void ClipboardFileTransfer::send(const std::string &path)
{
  cancelSend();
  const auto limit = m_limit();
  if (limit == 0) {
    return;
  }

  const QFileInfo file(QString::fromStdString(path));
  if (!file.isAbsolute() || !file.isFile() || file.isSymLink() || !validFileName(file.fileName()) ||
      file.fileName().toUtf8().size() > kMaxNameBytes) {
    LOG_WARN("clipboard file must be a single regular file with a supported name");
    return;
  }

  m_source.setFileName(file.filePath());
  if (!m_source.open(QIODevice::ReadOnly)) {
    LOG_WARN("could not open clipboard file");
    return;
  }
  const auto size = m_source.size();
  if (size < 0 || static_cast<uint64_t>(size) > limit) {
    LOG_WARN("clipboard file exceeds the configured clipboard size limit");
    resetSend();
    return;
  }

  if (++m_sendId == 0) {
    ++m_sendId;
  }
  m_sendRemaining = size;
  m_events->addEvent(Event(EventTypes::ClipboardFileSending, this));
}

void ClipboardFileTransfer::cancelSend()
{
  if (m_offerSent) {
    write(Message::Cancel, m_sendId);
  }
  resetSend();
}

void ClipboardFileTransfer::cancelReceive()
{
  if (m_receiveDirectory) {
    write(Message::Reject, m_receiveId);
  }
  resetReceive();
}

bool ClipboardFileTransfer::isMessage(const uint8_t *code)
{
  return std::memcmp(code, kMessage, 4) == 0;
}

ClipboardFileTransfer::Packet ClipboardFileTransfer::readMessage()
{
  constexpr uint32_t headerSize = sizeof(uint8_t) + 2 * sizeof(uint32_t);
  const auto packetSize = m_stream->getSize();
  Packet packet;
  uint32_t size = 0;
  if (packetSize < headerSize || !ProtocolUtil::readf(m_stream, kHeader, &packet.type, &packet.id, &size) ||
      size > kChunkBytes || size != packetSize - headerSize || packet.id == 0 ||
      packet.type > static_cast<uint8_t>(Message::Reject)) {
    throw BadClientException("invalid clipboard file packet");
  }
  const auto type = static_cast<Message>(packet.type);
  if ((type == Message::Offer && (size <= sizeof(uint64_t) || size > sizeof(uint64_t) + kMaxNameBytes)) ||
      (type == Message::Data && size == 0) || (type >= Message::Ack && size != 0)) {
    throw BadClientException("invalid clipboard file packet size");
  }
  packet.payload.resize(size);
  if (size != 0 && m_stream->read(packet.payload.data(), size) != size) {
    throw BadClientException("truncated clipboard file packet");
  }
  return packet;
}

void ClipboardFileTransfer::receiveMessage()
{
  handleMessage(readMessage());
}

void ClipboardFileTransfer::queueMessage()
{
  // The server handles clipboard ownership on the event queue.
  m_events->addEvent(Event(EventTypes::ClipboardFileReceived, this, new Packet(readMessage())));
}

void ClipboardFileTransfer::handleMessage(const Packet &packet)
{
  switch (static_cast<Message>(packet.type)) {
  case Message::Offer:
    receiveOffer(packet);
    break;
  case Message::Data:
    receiveChunk(packet);
    break;
  case Message::Ack:
    if (m_offerSent && packet.id == m_sendId) {
      sendChunk();
    }
    break;
  case Message::Cancel:
    if (packet.id == m_receiveId) {
      resetReceive();
    }
    break;
  case Message::Reject:
    if (m_offerSent && packet.id == m_sendId) {
      LOG_INFO("clipboard file transfer declined by receiver");
      resetSend();
    }
    break;
  }
}

void ClipboardFileTransfer::write(Message type, uint32_t id, const std::string &payload)
{
  ProtocolUtil::writef(m_stream, kMessage, static_cast<uint32_t>(type), id, &payload);
}

void ClipboardFileTransfer::sendOffer()
{
  if (!m_source.isOpen() || m_offerSent) {
    return;
  }
  std::string payload(sizeof(m_sendRemaining), '\0');
  qToBigEndian(m_sendRemaining, payload.data());
  payload += QFileInfo(m_source.fileName()).fileName().toStdString();
  m_offerSent = true;
  write(Message::Offer, m_sendId, payload);
}

void ClipboardFileTransfer::sendChunk()
{
  if (m_sendRemaining == 0) {
    resetSend();
    return;
  }

  if (m_limit() == 0) {
    cancelSend();
    return;
  }
  const auto size = std::min<uint64_t>(m_sendRemaining, kChunkBytes);
  const auto data = m_source.read(static_cast<qint64>(size));
  if (data.size() != static_cast<qsizetype>(size)) {
    LOG_WARN("could not read clipboard file during transfer");
    cancelSend();
    return;
  }
  write(Message::Data, m_sendId, data.toStdString());
  m_sendRemaining -= size;
}

void ClipboardFileTransfer::receiveOffer(const Packet &packet)
{
  cancelReceive();
  const auto size = qFromBigEndian<uint64_t>(packet.payload.data());
  const auto encodedName =
      QByteArray::fromRawData(packet.payload.data() + sizeof(size), packet.payload.size() - sizeof(size));
  const auto name = QString::fromUtf8(encodedName);
  const auto limit = m_limit();
  if (limit == 0 || size > limit || name.toUtf8() != encodedName || !validFileName(name)) {
    write(Message::Reject, packet.id);
    return;
  }

  m_receiveId = packet.id;
  m_receiveBytes = size;
  m_receiveRemaining = size;
  m_receiveRevision = m_revision();
  m_receiveDirectory =
      std::make_unique<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("deskflow-clipboard-XXXXXX")));
  if (!m_receiveDirectory->isValid()) {
    LOG_WARN("could not create clipboard file directory");
    cancelReceive();
    return;
  }
  m_destination.setFileName(m_receiveDirectory->filePath(name));
  if (!m_destination.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
    LOG_WARN("could not create clipboard file");
    cancelReceive();
    return;
  }
  acknowledgeReceive();
}

void ClipboardFileTransfer::receiveChunk(const Packet &packet)
{
  if (!m_receiveDirectory || packet.id != m_receiveId) {
    return;
  }

  const auto limit = m_limit();
  if (limit == 0 || m_receiveBytes > limit || m_revision() != m_receiveRevision ||
      packet.payload.size() > m_receiveRemaining) {
    cancelReceive();
    return;
  }
  const auto size = static_cast<qint64>(packet.payload.size());
  if (m_destination.write(packet.payload.data(), size) != size) {
    LOG_WARN("could not write clipboard file");
    cancelReceive();
    return;
  }
  m_receiveRemaining -= packet.payload.size();
  acknowledgeReceive();
}

void ClipboardFileTransfer::acknowledgeReceive()
{
  if (m_receiveRemaining == 0) {
    const bool flushed = m_destination.flush();
    m_destination.close();
    if (!flushed ||
        !m_publish(m_destination.fileName().toStdString(), m_receiveRevision, std::move(m_receiveDirectory))) {
      write(Message::Reject, m_receiveId);
      resetReceive();
      return;
    }
    LOG_INFO("clipboard file is ready to paste (%llu bytes)", static_cast<unsigned long long>(m_receiveBytes));
  }
  write(Message::Ack, m_receiveId);
  if (m_receiveRemaining == 0) {
    resetReceive();
  }
}

void ClipboardFileTransfer::resetSend()
{
  m_source.close();
  m_offerSent = false;
  m_sendRemaining = 0;
}

void ClipboardFileTransfer::resetReceive()
{
  m_destination.close();
  m_receiveDirectory.reset();
  m_receiveId = 0;
}

} // namespace deskflow
