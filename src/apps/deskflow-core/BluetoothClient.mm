/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "BluetoothClient.h"

#include "base/Log.h"
#include "common/BluetoothEndpoint.h"

#include <QTcpSocket>
#include <QTimer>

#import <IOBluetooth/IOBluetooth.h>

#include <utility>

namespace deskflow {
class BluetoothClient;
}

@interface DeskflowRFCOMMDelegate : NSObject <IOBluetoothRFCOMMChannelDelegate>
@property(nonatomic, assign) deskflow::BluetoothClient *client;
@end

namespace deskflow {
namespace {

constexpr qint64 kBufferLimit = 1024 * 1024;

IOBluetoothDevice *pairedDevice(const BluetoothEndpoint &endpoint)
{
  const auto address = endpoint.addressText();
  for (IOBluetoothDevice *device in [IOBluetoothDevice pairedDevices]) {
    auto deviceAddress = QString::fromUtf8([[device addressString] UTF8String]);
    if (deviceAddress.remove(u':').remove(u'-').compare(address, Qt::CaseInsensitive) == 0)
      return device;
  }
  return nil;
}

} // namespace

class BluetoothClient : public QTcpServer
{
public:
  explicit BluetoothClient(const BluetoothEndpoint &endpoint)
      : m_endpoint(endpoint),
        m_delegate([DeskflowRFCOMMDelegate new])
  {
    m_delegate.client = this;
    m_openTimer.setSingleShot(true);
    connect(&m_openTimer, &QTimer::timeout, this, [this] {
      LOG_WARN("timed out connecting to Bluetooth server %s", qPrintable(m_endpoint.toString()));
      closeConnection();
    });
    connect(this, &QTcpServer::newConnection, this, &BluetoothClient::acceptConnection);
  }

  ~BluetoothClient() override
  {
    m_delegate.client = nullptr;
    closeConnection();
  }

  void opened(IOBluetoothRFCOMMChannel *channel, IOReturn status)
  {
    QMetaObject::invokeMethod(
        this,
        [this, channel, status] {
          if (!m_socket || channel != m_channel)
            return;
          m_openTimer.stop();
          if (status != kIOReturnSuccess) {
            connectionError("could not connect to Bluetooth server", status);
            return;
          }
          m_connected = true;
          LOG_INFO("connected to Bluetooth server %s", qPrintable(m_endpoint.toString()));
          send();
        },
        Qt::QueuedConnection
    );
  }

  void received(IOBluetoothRFCOMMChannel *channel, const void *buffer, size_t size)
  {
    const QByteArray data(static_cast<const char *>(buffer), static_cast<qsizetype>(size));
    QMetaObject::invokeMethod(
        this,
        [this, channel, data] {
          if (!m_socket || channel != m_channel)
            return;
          if (m_socket->bytesToWrite() + data.size() > kBufferLimit || m_socket->write(data) != data.size()) {
            LOG_WARN("could not forward Bluetooth data to the local client");
            closeConnection();
          }
        },
        Qt::QueuedConnection
    );
  }

  void wrote(IOBluetoothRFCOMMChannel *channel, IOReturn status)
  {
    QMetaObject::invokeMethod(
        this,
        [this, channel, status] {
          if (channel != m_channel)
            return;
          m_outgoing.clear();
          if (status != kIOReturnSuccess) {
            connectionError("could not send Bluetooth data", status);
            return;
          }
          send();
        },
        Qt::QueuedConnection
    );
  }

  void closed(IOBluetoothRFCOMMChannel *channel)
  {
    QMetaObject::invokeMethod(
        this,
        [this, channel] {
          if (channel == m_channel)
            closeConnection();
        },
        Qt::QueuedConnection
    );
  }

private:
  void acceptConnection()
  {
    auto *socket = nextPendingConnection();
    if (!socket)
      return;
    if (m_socket) {
      socket->abort();
      socket->deleteLater();
      return;
    }

    m_socket = socket;
    m_socket->setReadBufferSize(kBufferLimit);
    m_socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    connect(socket, &QTcpSocket::readyRead, this, &BluetoothClient::send);
    connect(socket, &QTcpSocket::disconnected, this, &BluetoothClient::closeConnection);

    IOBluetoothDevice *device = pairedDevice(m_endpoint);
    if (!device) {
      LOG_WARN("Bluetooth server %s is not paired with this computer", qPrintable(m_endpoint.addressText()));
      closeConnection();
      return;
    }

    IOBluetoothRFCOMMChannel *channel = nil;
    const auto status = [device openRFCOMMChannelAsync:&channel withChannelID:m_endpoint.channel delegate:m_delegate];
    m_channel = channel;
    if (status != kIOReturnSuccess || !m_channel) {
      connectionError("could not open Bluetooth channel", status);
      return;
    }
    m_openTimer.start(15000);
  }

  void send()
  {
    if (!m_connected || !m_socket || !m_outgoing.isEmpty())
      return;
    m_outgoing = m_socket->read([m_channel getMTU]);
    if (m_outgoing.isEmpty())
      return;
    const auto status = [m_channel writeAsync:m_outgoing.data()
                                       length:static_cast<UInt16>(m_outgoing.size())
                                       refcon:nullptr];
    if (status != kIOReturnSuccess)
      connectionError("could not buffer Bluetooth data", status);
  }

  void connectionError(const char *message, IOReturn status)
  {
    LOG_WARN("%s (IOBluetooth error %#x)", message, static_cast<unsigned>(status));
    closeConnection();
  }

  void closeConnection()
  {
    m_openTimer.stop();
    m_connected = false;
    IOBluetoothRFCOMMChannel *channel = m_channel;
    m_channel = nil;
    [channel setDelegate:nil];
    [channel closeChannel];
    m_outgoing.clear();

    if (auto *socket = std::exchange(m_socket, nullptr)) {
      socket->disconnect(this);
      socket->abort();
      socket->deleteLater();
    }
  }

  const BluetoothEndpoint m_endpoint;
  DeskflowRFCOMMDelegate *m_delegate;
  IOBluetoothRFCOMMChannel *m_channel = nil;
  QTcpSocket *m_socket = nullptr;
  QByteArray m_outgoing;
  QTimer m_openTimer;
  bool m_connected = false;
};

std::unique_ptr<QTcpServer> startBluetoothClient(const BluetoothEndpoint &endpoint)
{
  auto client = std::make_unique<BluetoothClient>(endpoint);
  if (!client->listen(QHostAddress::LocalHost, 0)) {
    LOG_ERR("could not start the local Bluetooth relay: %s", qPrintable(client->errorString()));
    return {};
  }
  return client;
}

} // namespace deskflow

@implementation DeskflowRFCOMMDelegate

- (void)rfcommChannelOpenComplete:(IOBluetoothRFCOMMChannel *)channel status:(IOReturn)status
{
  if (self.client)
    self.client->opened(channel, status);
}

- (void)rfcommChannelData:(IOBluetoothRFCOMMChannel *)channel data:(void *)buffer length:(size_t)size
{
  if (self.client)
    self.client->received(channel, buffer, size);
}

- (void)rfcommChannelWriteComplete:(IOBluetoothRFCOMMChannel *)channel refcon:(void *)refcon status:(IOReturn)status
{
  Q_UNUSED(refcon);
  if (self.client)
    self.client->wrote(channel, status);
}

- (void)rfcommChannelClosed:(IOBluetoothRFCOMMChannel *)channel
{
  if (self.client)
    self.client->closed(channel);
}

@end
