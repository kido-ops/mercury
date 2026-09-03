#include "mercury/version.hpp"

#include <gtest/gtest.h>

namespace {

// Phase 0 smoke tests: these only prove that the test runner, linking and
// CTest discovery all work. They are not a specification of version().

TEST(VersionTest, IsNotEmpty) { EXPECT_FALSE(mercury::version().empty()); }

TEST(VersionTest, IsDeterministic) { EXPECT_EQ(mercury::version(), mercury::version()); }

} // namespace
