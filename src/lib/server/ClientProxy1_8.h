/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2015 - 2021 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "server/ClientProxy1_7.h"

#include <memory>

namespace deskflow {
class ClipboardFileTransfer;
}

class ClientProxy1_8 : public ClientProxy1_7
{
public:
  ClientProxy1_8(
      const std::string &name, deskflow::IStream *adoptedStream, Server *server, IEventQueue *events,
      bool fileClipboard = false
  );
  ~ClientProxy1_8() override;

  void setClipboard(ClipboardID id, const IClipboard *clipboard) override;
  void grabClipboard(ClipboardID id) override;
  bool supportsClipboardFiles() const override;

  void keyDown(KeyID, KeyModifierMask, KeyButton, const std::string &) override;

protected:
  bool parseMessage(const uint8_t *code) override;

private:
  void synchronizeLanguages() const;

  std::unique_ptr<deskflow::ClipboardFileTransfer> m_fileTransfer;
};
