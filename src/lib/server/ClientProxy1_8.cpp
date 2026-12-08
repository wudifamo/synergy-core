/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2015 - 2021 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/Log.h"
#include "deskflow/ClipboardFileTransfer.h"
#include "deskflow/KeyboardLayoutManager.h"
#include "deskflow/ProtocolUtil.h"

#include "ClientProxy1_8.h"
#include "server/Server.h"

#include <QTemporaryDir>

ClientProxy1_8::ClientProxy1_8(
    const std::string &name, deskflow::IStream *adoptedStream, Server *server, IEventQueue *events, bool fileClipboard
)
    : ClientProxy1_7(name, adoptedStream, server, events)
{
  if (fileClipboard) {
    m_fileTransfer = std::make_unique<deskflow::ClipboardFileTransfer>(
        adoptedStream, events, [server] { return server->getMaximumClipboardFileSizeBytes(); },
        [server] { return server->clipboardRevision(); },
        [this, server](const auto &path, auto revision, auto directory) {
          return server->setClipboardFile(this, path, revision, std::move(directory));
        }
    );
  }
  synchronizeLanguages();
}

ClientProxy1_8::~ClientProxy1_8() = default;

void ClientProxy1_8::setClipboard(ClipboardID id, const IClipboard *clipboard)
{
  if (m_fileTransfer && id != kClipboardClipboard) {
    return;
  }
  if (m_fileTransfer && m_clipboard[id].m_dirty) {
    const auto path = IClipboard::localFile(clipboard);
    if (!path.empty()) {
      m_clipboard[id].m_dirty = false;
      m_fileTransfer->send(path);
      return;
    }
  }
  ClientProxy1_7::setClipboard(id, clipboard);
}

void ClientProxy1_8::grabClipboard(ClipboardID id)
{
  if (m_fileTransfer) {
    if (id != kClipboardClipboard) {
      return;
    }
    m_fileTransfer->cancelSend();
    m_fileTransfer->cancelReceive();
  }
  ClientProxy1_7::grabClipboard(id);
}

bool ClientProxy1_8::supportsClipboardFiles() const
{
  return m_fileTransfer != nullptr;
}

bool ClientProxy1_8::parseMessage(const uint8_t *code)
{
  if (m_fileTransfer && deskflow::ClipboardFileTransfer::isMessage(code)) {
    m_fileTransfer->queueMessage();
    return true;
  }
  return ClientProxy1_7::parseMessage(code);
}

void ClientProxy1_8::synchronizeLanguages() const
{
  deskflow::KeyboardLayoutManager layoutManager;
  auto localLayouts = layoutManager.getSerializedLocalLayouts();
  if (!localLayouts.empty()) {
    LOG_VERBOSE("send server languages to the client: %s", localLayouts.c_str());
    ProtocolUtil::writef(getStream(), kMsgDLanguageSynchronisation, &localLayouts);
  } else {
    LOG_ERR("failed to read server languages");
  }
}

void ClientProxy1_8::keyDown(KeyID key, KeyModifierMask mask, KeyButton button, const std::string &language)
{
  LOG(
      (CLOG_VERBOSE "send key down to \"%s\" id=%d, mask=0x%04x, button=0x%04x, layout=%s", getName().c_str(), key,
       mask, button, language.c_str())
  );
  ProtocolUtil::writef(getStream(), kMsgDKeyDownLang, key, mask, button, &language);
}
