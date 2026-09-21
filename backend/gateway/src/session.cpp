#include "mercury/gateway/session.hpp"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <new>
#include <string>
#include <utility>

#include "mercury/gateway/response.hpp"
#include "mercury/gateway/wire.hpp"

namespace mercury::gateway {

namespace {

// Best-effort diagnostic. Only reached from inside the completion handlers'
// try-blocks, but written not to throw regardless.
void log(const ServerConfig& config, std::uint64_t id, const char* what,
         const char* detail = nullptr) {
  if (!config.verbose) {
    return;
  }
  try {
    std::string line = "[mercury.gateway] session " + std::to_string(id) + ": " + what;
    if (detail != nullptr) {
      line += ": ";
      line += detail;
    }
    line += '\n';
    std::fputs(line.c_str(), stderr);
  } catch (...) { // NOLINT(bugprone-empty-catch): logging must never propagate
  }
}

} // namespace

Session::Session(net::ip::tcp::socket socket, OrderEntryService& service,
                 const ServerConfig& config, std::uint64_t id)
    : socket_{std::move(socket)}, service_{service}, config_{config}, id_{id} {}

Session::~Session() { close(); }

void Session::start() {
  log(config_, id_, "connected");
  arm_read();
}

void Session::stop() noexcept { close(); }

void Session::arm_read() {
  if (closed_ || close_after_flush_) {
    return;
  }
  socket_.async_read_some(net::buffer(readbuf_),
                          [self = shared_from_this()](const std::error_code& ec, std::size_t n) {
                            self->on_read(ec, n);
                          });
}

// noexcept: an Asio completion handler must not let anything unwind through
// io_context::run(). Every path that could throw is contained here.
void Session::on_read(const std::error_code& ec, std::size_t n) noexcept {
  if (closed_) {
    return;
  }
  try {
    if (ec) {
      if (ec != net::error::operation_aborted && ec != net::error::eof &&
          ec != net::error::connection_reset) {
        log(config_, id_, "read error", ec.message().c_str());
      }
      close();
      return;
    }

    handle_input(n);

    if (close_after_flush_ && !writing_ && write_queue_.empty()) {
      close();
      return;
    }
    arm_read();
  } catch (const std::bad_alloc&) {
    log(config_, id_, "fatal", "out of memory handling input");
    close();
  } catch (const std::exception& e) {
    log(config_, id_, "fatal", e.what());
    close();
  } catch (...) {
    log(config_, id_, "fatal", "unknown exception");
    close();
  }
}

void Session::handle_input(std::size_t n) {
  inbuf_.append(readbuf_.data(), n);

  // extract_frames() drains every complete, header-valid frame (many may have
  // arrived in one read) and leaves only a partial trailing frame in inbuf_.
  wire::FrameExtraction framed = wire::extract_frames(inbuf_);

  for (const wire::InboundFrame& frame : framed.frames) {
    process_frame(frame);
    if (close_after_flush_) {
      // A malformed enum in this frame put the session on the close path; the
      // remaining already-extracted frames are dropped and inbuf_ was cleared.
      return;
    }
  }

  if (framed.error != wire::FrameError::None) {
    // A structural protocol error: reject with the mapped reason, discard the
    // rest of the (untrustworthy) stream, and close once the reject is flushed.
    enqueue(wire::encode_protocol_reject(wire::to_reject_reason(framed.error),
                                         /*order_id=*/0, framed.error_correlation_id));
    inbuf_.clear();
    close_after_flush_ = true;
  }
}

void Session::process_frame(const wire::InboundFrame& frame) {
  const wire::DecodeResult decoded = wire::decode_payload(frame.msg_type, frame.payload);
  if (!decoded.command.has_value()) {
    // extract_frames already validated the type and exact payload size, so the
    // only way decode fails is a malformed `side` enum. That is a protocol
    // failure: reject and close conservatively rather than trust the rest of the
    // stream.
    enqueue(wire::encode_protocol_reject(wire::RejectReason::MalformedEnum,
                                         /*order_id=*/0, frame.correlation_id));
    inbuf_.clear();
    close_after_flush_ = true;
    return;
  }

  // apply() converts expected domain-invalid input to an ErrorResponse (encoded
  // as a business REJECT); an unexpected exception (e.g. std::bad_alloc
  // mid-match) propagates and is caught by on_read as fatal to this connection -
  // never as client input.
  const Response response = service_.apply(*decoded.command);
  enqueue(wire::encode_response(response, frame.correlation_id));
}

void Session::enqueue(std::string bytes) {
  if (closed_) {
    return;
  }
  if (write_queue_bytes_ + bytes.size() > config_.max_write_queue_bytes) {
    log(config_, id_, "closing", "response backlog exceeds limit (slow consumer)");
    close();
    return;
  }
  write_queue_bytes_ += bytes.size();
  write_queue_.push_back(std::move(bytes));
  if (!writing_) {
    begin_write();
  }
}

void Session::begin_write() {
  writing_ = true;
  net::async_write(socket_, net::buffer(write_queue_.front()),
                   [self = shared_from_this()](const std::error_code& ec, std::size_t n) {
                     self->on_write(ec, n);
                   });
}

void Session::on_write(const std::error_code& ec, std::size_t /*n*/) noexcept {
  if (closed_) {
    return;
  }
  try {
    if (ec) {
      if (ec != net::error::operation_aborted) {
        log(config_, id_, "write error", ec.message().c_str());
      }
      close();
      return;
    }

    write_queue_bytes_ -= write_queue_.front().size();
    write_queue_.pop_front();
    if (!write_queue_.empty()) {
      begin_write();
      return;
    }
    writing_ = false;
    if (close_after_flush_) {
      close();
    }
  } catch (...) {
    log(config_, id_, "fatal", "exception completing write");
    close();
  }
}

void Session::close() noexcept {
  if (closed_) {
    return;
  }
  closed_ = true;
  std::error_code ignored;
  socket_.shutdown(net::ip::tcp::socket::shutdown_both, ignored);
  socket_.close(ignored);
}

} // namespace mercury::gateway
