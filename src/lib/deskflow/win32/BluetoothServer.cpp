/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "BluetoothServer.h"

#include <winsock2.h>
#include <ws2bth.h>

#include "base/Log.h"
#include "common/BluetoothEndpoint.h"

#include <array>
#include <memory>
#include <system_error>

namespace deskflow {
namespace {

enum class SocketReady
{
  Read,
  Write
};

class Socket
{
public:
  explicit Socket(SOCKET handle) : handle(handle)
  {
  }
  ~Socket()
  {
    if (handle != INVALID_SOCKET)
      closesocket(handle);
  }

  Socket(const Socket &) = delete;
  Socket &operator=(const Socket &) = delete;

  const SOCKET handle;
};

bool setNonblocking(SOCKET socket)
{
  u_long enabled = 1;
  return ioctlsocket(socket, FIONBIO, &enabled) == 0;
}

bool waitForSocket(SOCKET socket, SocketReady ready, std::stop_token stop)
{
  while (!stop.stop_requested()) {
    fd_set handles;
    FD_ZERO(&handles);
    FD_SET(socket, &handles);
    fd_set errors = handles;
    timeval timeout{0, 100000};

    const bool write = ready == SocketReady::Write;
    const auto result = select(0, write ? nullptr : &handles, write ? &handles : nullptr, &errors, &timeout);
    if (result != 0)
      return result > 0 && FD_ISSET(socket, &handles) && !FD_ISSET(socket, &errors);
  }
  return false;
}

void forward(SOCKET from, SOCKET to, std::stop_token stop)
{
  std::array<char, 16384> buffer;
  while (waitForSocket(from, SocketReady::Read, stop)) {
    const int count = recv(from, buffer.data(), static_cast<int>(buffer.size()), 0);
    if (count == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
      continue;
    if (count <= 0)
      return;

    for (int offset = 0; offset < count;) {
      if (!waitForSocket(to, SocketReady::Write, stop))
        return;
      const int sent = send(to, buffer.data() + offset, count - offset, 0);
      if (sent == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)
        continue;
      if (sent <= 0)
        return;
      offset += sent;
    }
  }
}

bool connectToCore(SOCKET socket, std::uint16_t localPort, std::stop_token stop)
{
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(localPort);
  if (connect(socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0)
    return true;
  return WSAGetLastError() == WSAEWOULDBLOCK && waitForSocket(socket, SocketReady::Write, stop);
}

void relayToCore(SOCKET peer, std::uint16_t localPort, std::stop_token stop)
{
  const Socket core(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
  if (core.handle == INVALID_SOCKET || !setNonblocking(peer) || !setNonblocking(core.handle) ||
      !connectToCore(core.handle, localPort, stop)) {
    LOG_WARN("could not connect Bluetooth peer to the local Deskflow server");
    return;
  }
  constexpr int noDelay = 1;
  setsockopt(core.handle, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&noDelay), sizeof(noDelay));

  std::stop_source connection;
  const std::stop_callback cancelOnStop(stop, [&connection] { connection.request_stop(); });
  const auto connectionStop = connection.get_token();

  try {
    // Winsock select sets cannot mix TCP and Bluetooth service providers.
    std::jthread outgoing([&] {
      forward(core.handle, peer, connectionStop);
      connection.request_stop();
    });
    forward(peer, core.handle, connectionStop);
    connection.request_stop();
  } catch (const std::system_error &error) {
    LOG_ERR("could not start Bluetooth relay: %s", error.what());
  }
}

class BluetoothListener
{
public:
  ~BluetoothListener()
  {
    if (m_registered && WSASetServiceW(&m_service, RNRSERVICE_DELETE, 0) == SOCKET_ERROR)
      LOG_WARN("could not remove Bluetooth SDP record (Winsock error %d)", WSAGetLastError());
  }

  bool open()
  {
    if (m_socket.handle == INVALID_SOCKET)
      return false;

    constexpr ULONG authenticate = TRUE;
    if (setsockopt(
            m_socket.handle, SOL_RFCOMM, SO_BTH_AUTHENTICATE, reinterpret_cast<const char *>(&authenticate),
            sizeof(authenticate)
        ) == SOCKET_ERROR)
      return false;

    m_address.addressFamily = AF_BTH;
    m_address.port = BT_PORT_ANY;
    auto *address = reinterpret_cast<sockaddr *>(&m_address);
    int size = sizeof(m_address);
    if (bind(m_socket.handle, address, size) == SOCKET_ERROR ||
        getsockname(m_socket.handle, address, &size) == SOCKET_ERROR || listen(m_socket.handle, 1) == SOCKET_ERROR ||
        !setNonblocking(m_socket.handle))
      return false;

    m_endpoint.LocalAddr = {address, size};
    m_endpoint.RemoteAddr = m_endpoint.LocalAddr;
    m_endpoint.iSocketType = SOCK_STREAM;
    m_endpoint.iProtocol = BTHPROTO_RFCOMM;
    m_service.dwSize = sizeof(m_service);
    m_service.lpszServiceInstanceName = s_name;
    m_service.lpServiceClassId = &m_id;
    m_service.dwNameSpace = NS_BTH;
    m_service.dwNumberOfCsAddrs = 1;
    m_service.lpcsaBuffer = &m_endpoint;
    m_registered = WSASetServiceW(&m_service, RNRSERVICE_REGISTER, 0) == 0;
    return m_registered;
  }

  BluetoothEndpoint endpoint() const
  {
    return BluetoothEndpoint{m_address.btAddr, static_cast<quint8>(m_address.port)};
  }

  void serve(std::uint16_t localPort, std::stop_token stop) const
  {
    while (waitForSocket(m_socket.handle, SocketReady::Read, stop)) {
      const Socket peer(accept(m_socket.handle, nullptr, nullptr));
      if (peer.handle != INVALID_SOCKET) {
        relayToCore(peer.handle, localPort, stop);
      } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
        break;
      }
    }
    if (!stop.stop_requested())
      LOG_ERR("Bluetooth listener stopped (Winsock error %d)", WSAGetLastError());
  }

private:
  Socket m_socket{socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM)};
  SOCKADDR_BTH m_address{};
  GUID m_id{0x9e77c2b1, 0x5f0a, 0x4c11, {0x9a, 0x57, 0xf4, 0xe5, 0xfb, 0xd1, 0x86, 0x6e}};
  inline static wchar_t s_name[] = L"Deskflow Bluetooth";
  CSADDR_INFO m_endpoint{};
  WSAQUERYSETW m_service{};
  bool m_registered = false;
};

} // namespace

std::jthread startBluetoothServer(std::uint16_t localPort)
{
  auto listener = std::make_unique<BluetoothListener>();
  if (!listener->open()) {
    LOG_ERR("could not start Bluetooth listener (Winsock error %d)", WSAGetLastError());
    return {};
  }
  const auto endpoint = listener->endpoint();
  if (endpoint.address == 0) {
    LOG_ERR("could not read the local Bluetooth address");
    return {};
  }
  try {
    std::jthread worker([listener = std::move(listener), localPort](std::stop_token stop) {
      listener->serve(localPort, stop);
    });
    LOG_INFO("Bluetooth address and channel: %s", qPrintable(endpoint.toString()));
    return worker;
  } catch (const std::system_error &error) {
    LOG_ERR("could not start Bluetooth listener thread: %s", error.what());
    return {};
  }
}

} // namespace deskflow
