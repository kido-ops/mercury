#include "mercury/gateway/framing.hpp"

#include <cstddef>
#include <string>

namespace mercury::gateway {

FramingResult extract_lines(std::string& buffer, std::size_t max_line_len) {
  FramingResult result;

  for (;;) {
    const std::size_t newline = buffer.find('\n');
    if (newline == std::string::npos) {
      break;
    }

    const std::size_t raw_len = newline + 1; // bytes consumed, delimiter included

    // A complete line longer than the bound is a protocol violation. Discard it
    // unparsed and stop: there is nothing trustworthy left to hand upward.
    if (raw_len > max_line_len) {
      buffer.erase(0, raw_len);
      result.status = FrameStatus::LineOverflow;
      return result;
    }

    std::size_t end = newline; // exclusive end of the line's content
    if (end > 0 && buffer[end - 1] == '\r') {
      --end;
    }
    result.lines.emplace_back(buffer, 0, end);
    buffer.erase(0, raw_len);
  }

  // No delimiter yet, and already at/over the cap: the eventual line cannot fit,
  // and we cannot know where the next real command begins.
  if (buffer.size() >= max_line_len) {
    result.status = FrameStatus::LineOverflow;
  }
  return result;
}

} // namespace mercury::gateway
