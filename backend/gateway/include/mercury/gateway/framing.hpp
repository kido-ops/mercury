#ifndef MERCURY_GATEWAY_FRAMING_HPP
#define MERCURY_GATEWAY_FRAMING_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Phase 3A message framing: newline-delimited. TEMPORARY - see
// docs/decisions/0010-tcp-order-entry-gateway.md.
//
// extract_lines() pulls every complete line out of `buffer` (a running
// accumulation of received bytes), returns each with its trailing "\r?\n"
// removed, and erases the consumed bytes from the front of `buffer`. Whatever
// is left in `buffer` is an incomplete trailing line, kept for the next call.
// This is what makes "several commands in one read" and "one command split
// across several reads" both fall out for free.
//
// Bound: one line may not exceed `max_line_len` bytes, the delimiter included.
// If a complete line is longer than that, or `buffer` holds at least
// `max_line_len` bytes with no '\n' among them, the stream cannot be
// resynchronised (we do not know where the next real command begins): status
// is LineOverflow and the caller must close the connection. Any complete lines
// that appeared before the offending bytes are still returned.
//
// Phase 3B swaps this file for a length-prefixed frame extractor of the same
// shape (in: byte buffer; out: complete messages + a status). Session's single
// call site is the only other place that changes.

namespace mercury::gateway {

enum class FrameStatus : std::uint8_t { Ok, LineOverflow };

struct FramingResult {
  std::vector<std::string> lines;
  FrameStatus status = FrameStatus::Ok;
};

[[nodiscard]] FramingResult extract_lines(std::string& buffer, std::size_t max_line_len);

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_FRAMING_HPP
