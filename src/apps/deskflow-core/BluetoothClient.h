/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QTcpServer>

#include <memory>

namespace deskflow {

struct BluetoothEndpoint;
std::unique_ptr<QTcpServer> startBluetoothClient(const BluetoothEndpoint &endpoint);

} // namespace deskflow
