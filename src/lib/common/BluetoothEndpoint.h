/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QString>

#include <optional>

namespace deskflow {

struct BluetoothEndpoint
{
  quint64 address;
  quint8 channel;

  static std::optional<BluetoothEndpoint> parse(const QString &text);
  QString addressText() const;
  QString toString() const;
};

} // namespace deskflow
