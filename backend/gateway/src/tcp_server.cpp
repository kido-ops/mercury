#include "mercury/gateway/tcp_server.hpp"

#include <algorithm>
#include <cstdio>
#include <string_view>
#include <utility>

#include "mercury/gateway/session.hpp"

namespace mercury::gateway {

TcpServer::TcpServer(net::io_context& io, OrderEntryService& service, ServerConfig config)
    : service_{service}, config_{std::move(config)}, acceptor_{io} {}

void TcpServer::start() {
  const net::ip::tcp::endpoint endpoint{net::ip::make_address(config_.bind_address), config_.port};
  acceptor_.open(endpoint.protocol());
  acceptor_.set_option(net::socket_base::reuse_address(true));
  acceptor_.bind(endpoint);
  acceptor_.listen(net::socket_base::max_listen_connections);
  arm_accept();
}

void TcpServer::stop() noexcept {
  if (stopped_) {
    return;
  }
  stopped_ = true;
  std::error_code ignored;
  acceptor_.close(ignored);
  for (const std::weak_ptr<Session>& weak : sessions_) {
    if (const std::shared_ptr<Session> session = weak.lock()) {
      session->stop();
    }
  }
  sessions_.clear();
}

std::uint16_t TcpServer::local_port() const { return acceptor_.local_endpoint().port(); }

std::size_t TcpServer::live_session_count() {
  prune();
  return sessions_.size();
}

void TcpServer::prune() {
  std::erase_if(sessions_, [](const std::weak_ptr<Session>& weak) { return weak.expired(); });
}

void TcpServer::arm_accept() {
  acceptor_.async_accept([this](const std::error_code& ec, net::ip::tcp::socket socket) {
    this->on_accept(ec, std::move(socket));
  });
}

// The accept handler is effectively noexcept: the try/catch(...) makes sure a
// single failed connection never unwinds through io_context::run().
void TcpServer::on_accept(const std::error_code& ec, net::ip::tcp::socket socket) {
  if (stopped_) {
    return;
  }
  if (ec) {
    if (ec == net::error::operation_aborted) {
      return; // acceptor closed by stop(): expected
    }
    if (config_.verbose) {
      std::fputs("[mercury.gateway] accept error; retrying\n", stderr);
    }
    arm_accept();
    return;
  }

  try {
    prune();
    if (sessions_.size() >= config_.max_sessions) {
      std::error_code ignored;
      constexpr std::string_view kRefusal = "ERR too_many_sessions\n";
      net::write(socket, net::buffer(kRefusal.data(), kRefusal.size()), ignored);
      socket.shutdown(net::ip::tcp::socket::shutdown_both, ignored);
      socket.close(ignored);
    } else {
      const std::shared_ptr<Session> session =
          std::make_shared<Session>(std::move(socket), service_, config_, next_session_id_++);
      sessions_.push_back(session);
      session->start();
    }
  } catch (...) {
    if (config_.verbose) {
      std::fputs("[mercury.gateway] accept handler exception; connection dropped\n", stderr);
    }
  }

  arm_accept();
}

} // namespace mercury::gateway
