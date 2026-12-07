/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "BluetoothEndpoint.h"

#include <QRegularExpression>

namespace deskflow {

std::optional<BluetoothEndpoint> BluetoothEndpoint::parse(const QString &text)
{
  static const QRegularExpression format(QStringLiteral(
      R"(\A([0-9A-Fa-f]{12}|(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}|(?:[0-9A-Fa-f]{2}-){5}[0-9A-Fa-f]{2})/([1-9]|[12][0-9]|30)\z)"
  ));
  const auto match = format.match(text.trimmed());
  if (!match.hasMatch())
    return std::nullopt;

  const auto address = match.captured(1).remove(u':').remove(u'-').toULongLong(nullptr, 16);
  if (address == 0)
    return std::nullopt;

  return BluetoothEndpoint{address, static_cast<quint8>(match.captured(2).toUInt())};
}

QString BluetoothEndpoint::addressText() const
{
  return QStringLiteral("%1").arg(address, 12, 16, u'0').toUpper();
}

QString BluetoothEndpoint::toString() const
{
  return QStringLiteral("%1/%2").arg(addressText(), QString::number(channel));
}

} // namespace deskflow
