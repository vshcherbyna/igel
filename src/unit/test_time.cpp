#include "../time.h"
#include <gtest/gtest.h>

TEST(TimeManagement, StableMoveKeepsOnlyRecentScoreDrop)
{
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100"}, true));
    ASSERT_EQ(800u, time.getHardLimit());

    // Two drops with full recoveries raise the 200 ms allowance to 450 ms.
    time.adjust(100, 7);
    time.adjust(60, 8);
    time.adjust(100, 9);
    time.adjust(60, 10);
    time.adjust(100, 11);

    EXPECT_EQ(450u, time.getSoftLimit(4, 900, 0));
    EXPECT_EQ(450u, time.getSoftLimit(5, 899, 0));
    EXPECT_EQ(200u, time.getSoftLimit(5, 900, -20));
    EXPECT_EQ(250u, time.getSoftLimit(5, 900, 20));
    EXPECT_EQ(300u, time.getSoftLimit(5, 900, 80));
    EXPECT_EQ(450u, time.getSoftLimit(0, 900, 0));
    EXPECT_EQ(800u, time.getHardLimit());
}

TEST(TimeManagement, CapNeverAddsTimeOrCarriesOverToOtherControls)
{
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100"}, true));
    EXPECT_EQ(200u, time.getSoftLimit(5, 900, 40));

    ASSERT_TRUE(time.parseTime({"go", "movetime", "500"}, true));
    EXPECT_EQ(500u, time.getSoftLimit(5, 900, 0));

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "movestogo", "20"}, true));
    time.adjust(100, 7);
    time.adjust(60, 8);
    EXPECT_EQ(time.getSoftLimit(0, 0, 0), time.getSoftLimit(5, 900, 0));

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850"}, true));
    time.adjust(100, 7);
    time.adjust(60, 8);
    EXPECT_EQ(time.getSoftLimit(0, 0, 0), time.getSoftLimit(5, 900, 0));
}
