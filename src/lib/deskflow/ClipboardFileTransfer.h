/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QFile>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class IEventQueue;
class QTemporaryDir;

namespace deskflow {

class IStream;

class ClipboardFileTransfer
{
public:
  using SizeLimit = std::function<size_t()>;
  using Revision = std::function<uint64_t()>;
  using Publish = std::function<bool(const std::string &, uint64_t, std::unique_ptr<QTemporaryDir>)>;

  ClipboardFileTransfer(IStream *stream, IEventQueue *events, SizeLimit limit, Revision revision, Publish publish);
  ~ClipboardFileTransfer();

  void send(const std::string &path);
  void cancelSend();
  void cancelReceive();
  static bool isMessage(const uint8_t *code);
  void receiveMessage();
  void queueMessage();

private:
  enum class Message : uint8_t
  {
    Offer,
    Data,
    Ack,
    Cancel,
    Reject
  };
  struct Packet;

  Packet readMessage();
  void handleMessage(const Packet &packet);
  void write(Message type, uint32_t id, const std::string &payload = {});
  void sendOffer();
  void sendChunk();
  void receiveOffer(const Packet &packet);
  void receiveChunk(const Packet &packet);
  void acknowledgeReceive();
  void resetSend();
  void resetReceive();

  IStream *m_stream;
  IEventQueue *m_events;
  SizeLimit m_limit;
  Revision m_revision;
  Publish m_publish;
  QFile m_source;
  uint32_t m_sendId = 0;
  uint64_t m_sendRemaining = 0;
  bool m_offerSent = false;
  std::unique_ptr<QTemporaryDir> m_receiveDirectory;
  QFile m_destination;
  uint32_t m_receiveId = 0;
  uint64_t m_receiveBytes = 0;
  uint64_t m_receiveRemaining = 0;
  uint64_t m_receiveRevision = 0;
};

} // namespace deskflow
