#include "mercury/gateway/framing.hpp"

#include <string>

#include <gtest/gtest.h>

namespace {

using mercury::gateway::extract_lines;
using mercury::gateway::FrameStatus;

constexpr std::size_t kMax = 64;

TEST(FramingTest, OneCompleteLine) {
  std::string buffer = "NEW 1 BUY 100 10\n";
  const auto result = extract_lines(buffer, kMax);
  EXPECT_EQ(result.status, FrameStatus::Ok);
  ASSERT_EQ(result.lines.size(), 1U);
  EXPECT_EQ(result.lines[0], "NEW 1 BUY 100 10");
  EXPECT_TRUE(buffer.empty());
}

TEST(FramingTest, SeveralCompleteLinesInOneBuffer) {
  std::string buffer = "CANCEL 1\nCANCEL 2\nCANCEL 3\n";
  const auto result = extract_lines(buffer, kMax);
  EXPECT_EQ(result.status, FrameStatus::Ok);
  ASSERT_EQ(result.lines.size(), 3U);
  EXPECT_EQ(result.lines[0], "CANCEL 1");
  EXPECT_EQ(result.lines[1], "CANCEL 2");
  EXPECT_EQ(result.lines[2], "CANCEL 3");
  EXPECT_TRUE(buffer.empty());
}

TEST(FramingTest, TrailingPartialLineIsRetained) {
  std::string buffer = "CANCEL 1\nCAN";
  const auto result = extract_lines(buffer, kMax);
  ASSERT_EQ(result.lines.size(), 1U);
  EXPECT_EQ(result.lines[0], "CANCEL 1");
  EXPECT_EQ(buffer, "CAN");
}

TEST(FramingTest, LineAssembledAcrossThreeChunks) {
  std::string buffer;
  buffer += "NEW 1 ";
  EXPECT_TRUE(extract_lines(buffer, kMax).lines.empty());
  buffer += "BUY 100";
  EXPECT_TRUE(extract_lines(buffer, kMax).lines.empty());
  buffer += " 10\n";
  const auto result = extract_lines(buffer, kMax);
  ASSERT_EQ(result.lines.size(), 1U);
  EXPECT_EQ(result.lines[0], "NEW 1 BUY 100 10");
  EXPECT_TRUE(buffer.empty());
}

TEST(FramingTest, StripsCarriageReturnBeforeNewline) {
  std::string buffer = "CANCEL 1\r\nCANCEL 2\r\n";
  const auto result = extract_lines(buffer, kMax);
  ASSERT_EQ(result.lines.size(), 2U);
  EXPECT_EQ(result.lines[0], "CANCEL 1");
  EXPECT_EQ(result.lines[1], "CANCEL 2");
}

TEST(FramingTest, EmptyLinesArePreservedAsEmptyStrings) {
  // The parser turns "" into ERR empty_line; framing just delivers the line.
  std::string buffer = "\n\nCANCEL 1\n";
  const auto result = extract_lines(buffer, kMax);
  ASSERT_EQ(result.lines.size(), 3U);
  EXPECT_EQ(result.lines[0], "");
  EXPECT_EQ(result.lines[1], "");
  EXPECT_EQ(result.lines[2], "CANCEL 1");
}

TEST(FramingTest, CompleteLineLongerThanMaxIsOverflowAndUnparsed) {
  std::string buffer(kMax, 'x');
  buffer += '\n';
  const auto result = extract_lines(buffer, kMax);
  EXPECT_EQ(result.status, FrameStatus::LineOverflow);
  EXPECT_TRUE(result.lines.empty()); // the offending line is discarded, not parsed
}

TEST(FramingTest, OverlongBufferWithoutNewlineIsOverflow) {
  std::string buffer(kMax + 5, 'x'); // no '\n' at all
  const auto result = extract_lines(buffer, kMax);
  EXPECT_TRUE(result.lines.empty());
  EXPECT_EQ(result.status, FrameStatus::LineOverflow);
}

TEST(FramingTest, GoodLinesBeforeAnOverflowAreStillReturned) {
  std::string buffer = "CANCEL 1\n";
  buffer.append(kMax + 1, 'x');
  buffer += '\n';
  const auto result = extract_lines(buffer, kMax);
  ASSERT_FALSE(result.lines.empty());
  EXPECT_EQ(result.lines.front(), "CANCEL 1");
  EXPECT_EQ(result.status, FrameStatus::LineOverflow);
}

TEST(FramingTest, ExactlyMaxLengthLineIsAccepted) {
  std::string content(kMax - 1, 'x'); // content + '\n' == kMax
  std::string buffer = content + "\n";
  const auto result = extract_lines(buffer, kMax);
  EXPECT_EQ(result.status, FrameStatus::Ok);
  ASSERT_EQ(result.lines.size(), 1U);
  EXPECT_EQ(result.lines[0], content);
}

} // namespace
