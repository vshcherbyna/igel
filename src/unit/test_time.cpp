/*
*  Igel - a UCI chess playing engine derived from GreKo 2018.01
*
*  Copyright (C) 2026 Volodymyr Shcherbyna <volodymyr@shcherbyna.com>
*
*  Igel is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation, either version 3 of the License, or
*  (at your option) any later version.
*
*  Igel is distributed in the hope that it will be useful,
*  but WITHOUT ANY WARRANTY; without even the implied warranty of
*  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*  GNU General Public License for more details.
*
*  You should have received a copy of the GNU General Public License
*  along with Igel.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "../position.h"
#include "../time.h"
#include <gtest/gtest.h>

TEST(TimeManagement, StableMoveKeepsOnlyRecentScoreDrop) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100"}, true));
    ASSERT_EQ(800u, time.getHardLimit());

    //
    // Two drops with full recoveries raise the 200 ms allowance to 450 ms
    //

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

TEST(TimeManagement, CapNeverAddsTimeOrCarriesOverToOtherControls) {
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

TEST(TimeManagement, PlainRecapture) {
    const Move last  = Move(C4, D5, PW, PB);
    const Move reply = Move(F6, D5, NB, PW);

    EXPECT_TRUE(reply.IsPlainRecapture(last));
    EXPECT_FALSE(reply.IsPlainRecapture(Move{}));
    EXPECT_FALSE(reply.IsPlainRecapture(Move(D4, D5, PW)));
    EXPECT_FALSE(Move(F6, E4, NB, PW).IsPlainRecapture(last));
    EXPECT_FALSE(Move(F6, D5, NB).IsPlainRecapture(last));
    EXPECT_FALSE(Move(E7, D8, PW, RB, QW).IsPlainRecapture(Move(D7, D8, RB, RW)));
}

TEST(TimeManagement, StableRecapture) {
    Time time;

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100"}, true));
    EXPECT_EQ(100u, time.getRecaptureLimit(201, 5, 900, 40));
    EXPECT_EQ(201u, time.getRecaptureLimit(201, 5, 900, 41));
    EXPECT_EQ(201u, time.getRecaptureLimit(201, 4, 900, 0));
    EXPECT_EQ(201u, time.getRecaptureLimit(201, 5, 899, 0));
    EXPECT_EQ(800u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "movetime", "500"}, true));
    EXPECT_EQ(201u, time.getRecaptureLimit(201, 5, 900, 0));

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "movestogo", "20"}, true));
    EXPECT_EQ(201u, time.getRecaptureLimit(201, 5, 900, 0));

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850"}, true));
    EXPECT_EQ(201u, time.getRecaptureLimit(201, 5, 900, 0));
}
