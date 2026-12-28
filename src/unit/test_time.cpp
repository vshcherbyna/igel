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

#include "../bitboards.h"
#include "../moves.h"
#include "../search.h"
#include "../time.h"
#include "../tt.h"
#include <gtest/gtest.h>
#include <memory>

TEST(TimeManagement, IncrementGame) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "btime", "1000", "winc", "100"}, true, 16));
    EXPECT_TRUE(time.isIncremental());
    EXPECT_EQ(408u, time.getSoftLimit());
    EXPECT_EQ(3072u, time.getHardLimit());

    // Score drops act through TimeFactor
    time.adjust(100, 7);
    time.adjust(60, 8);
    EXPECT_EQ(408u, time.getSoftLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "btime", "60000", "binc", "600"}, false, 17));
    EXPECT_EQ(3349u, time.getSoftLimit());
    EXPECT_EQ(25225u, time.getHardLimit());

    // The scale has a ceiling if the increment is small
    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1800000", "winc", "3000"}, true, 16));
    EXPECT_EQ(61361u, time.getSoftLimit());
    EXPECT_EQ(462172u, time.getHardLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1800000", "winc", "18000"}, true, 16));
    EXPECT_EQ(145092u, time.getSoftLimit());
    EXPECT_EQ(1092830u, time.getHardLimit());

    // It starts when the first clock is above 250 increments
    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "750100", "winc", "3000"}, true, 16));
    EXPECT_EQ(44649u, time.getSoftLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "750101", "winc", "3000"}, true, 16));
    EXPECT_EQ(28112u, time.getSoftLimit());
}

TEST(TimeManagement, FirstClockOfAGameSetsItsScale) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "2000", "winc", "100"}, true, 80));
    EXPECT_EQ(228u, time.getSoftLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "100"}, true, 16));
    ASSERT_TRUE(time.parseTime({"go", "wtime", "2000", "winc", "100"}, true, 80));
    EXPECT_EQ(259u, time.getSoftLimit());

    // A long game keeps its ceiling, a game that starts here has none
    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1800000", "winc", "3000"}, true, 16));
    ASSERT_TRUE(time.parseTime({"go", "wtime", "180000", "winc", "3000"}, true, 52));
    EXPECT_EQ(13392u, time.getSoftLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "180000", "winc", "3000"}, true, 52));
    EXPECT_EQ(19299u, time.getSoftLimit());
}

TEST(TimeManagement, FixedLimitsLeaveTheScaleAlone) {
    for (const auto limit : { "depth", "nodes" }) {
        Time time;
        ASSERT_TRUE(time.parseTime({"go", "wtime", "2000", "winc", "100", limit, "1"}, true, 16));
        ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "100"}, true, 16));
        EXPECT_EQ(408u, time.getSoftLimit());
    }
}

TEST(TimeManagement, LimitsStayInsideTheClock) {
    for (const auto increment : { "1", "100", "30000", "4294967295" }) {
        Time time;
        ASSERT_TRUE(time.parseTime({"go", "wtime", "10800000", "winc", increment}, true, 0));

        for (U32 clock = 0; clock < 20000; clock += clock < 2000 ? 1 : 97) {
            const U32 usable = clock > 200 ? clock - 100 : clock / 2;

            for (int ply : { 0, 80, 1000 }) {
                ASSERT_TRUE(time.parseTime({"go", "wtime", std::to_string(clock), "winc", increment}, true, ply));
                ASSERT_GE(time.getSoftLimit(), 1u);
                ASSERT_GE(time.getHardLimit(), time.getSoftLimit());
                ASSERT_LE(time.getHardLimit(), usable * 74 / 100 + 1) << clock << " + " << increment;
            }
        }
    }
}

TEST(TimeManagement, ClockValues) {
    const std::pair<std::string, U32> values[] = {
        {"9850", 750}, {"9850ms", 750}, {"-30", 0}, {"-99999999999999999999", 0}, {"clock", 0},
        {"2147483647", 165191042}, {"2147483648", 165191042}, {"4294967295", 165191042}, {"4294967296", 165191042}, {"99999999999999999999", 165191042}
    };

    for (const auto & [text, hardLimit] : values) {
        Time time;
        ASSERT_TRUE(time.parseTime({"go", "wtime", text, "btime", "1"}, true));
        EXPECT_EQ(hardLimit, time.getHardLimit()) << text;

        ASSERT_TRUE(time.parseTime({"go", "wtime", "1", "btime", text}, false));
        EXPECT_EQ(hardLimit, time.getHardLimit()) << text;
    }
}

TEST(TimeManagement, IncrementValues) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "-30", "btime", "5000", "winc", "100"}, true, 90));
    EXPECT_EQ(1u, time.getSoftLimit());
    EXPECT_EQ(1u, time.getHardLimit());

    // An increment below zero is none
    ASSERT_TRUE(time.parseTime({"go", "btime", "9850", "binc", "-1"}, false, 17));
    EXPECT_FALSE(time.isIncremental());
    EXPECT_EQ(750u, time.getHardLimit());

    // The largest one and anything beyond it are the same
    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "2147483647"}, true, 16));
    EXPECT_EQ(6435u, time.getSoftLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "99999999999999999999"}, true, 16));
    EXPECT_EQ(6435u, time.getSoftLimit());
}

TEST(TimeManagement, MissingValueIsSkipped) {
    const std::vector<std::string> lines[] = {
        {"go", "wtime", "9850", "winc"}, {"go", "wtime", "9850", "binc"}, {"go", "wtime", "9850", "btime"}, {"go", "winc", "binc", "btime", "wtime", "9850"}
    };

    for (const auto & line : lines) {
        Time time;
        ASSERT_TRUE(time.parseTime(line, true, 16));
        EXPECT_FALSE(time.isIncremental());
        EXPECT_EQ(750u, time.getHardLimit());
    }

    // The clock after an empty increment is read: it adds a tenth of the lead
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "btime", "5000", "movestogo", "20"}, true));
    EXPECT_EQ(1477u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime"}, true));
    EXPECT_EQ(0u, time.getHardLimit());
}

TEST(TimeManagement, LargestCyclicClocks) {
    for (const auto clock : { "2147483647", "3000000100", "4294967295" }) {
        for (const auto increment : { "202", "1000000000", "4294967295" }) {
            for (const auto moves : { "1", "2", "40" }) {
                Time time;
                ASSERT_TRUE(time.parseTime({"go", "wtime", clock, "btime", "400000000", "winc", increment, "movestogo", moves}, true));
                ASSERT_GE(time.getHardLimit(), 2147483547u / 40);
                ASSERT_LE(time.getHardLimit(), 2147483547u);
                ASSERT_EQ(time.getHardLimit() / 2, time.getSoftLimit());

                // A falling score stretches the soft limit as far as the hard one
                for (int depth = 7; depth < 12; ++depth) {
                    const U32 softLimit = time.getSoftLimit();
                    time.adjust(-40 * depth, depth);
                    ASSERT_GE(time.getSoftLimit(), softLimit);
                    ASSERT_LE(time.getSoftLimit(), time.getHardLimit());
                }

                ASSERT_EQ(time.getHardLimit(), time.getSoftLimit());
            }
        }
    }
}

TEST(TimeManagement, LowClockKeepsHalf) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "100"}, true, 16));

    ASSERT_TRUE(time.parseTime({"go", "wtime", "201", "winc", "100"}, true, 120));
    EXPECT_EQ(68u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "200", "winc", "100"}, true, 120));
    EXPECT_EQ(67u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "100", "winc", "100"}, true, 120));
    EXPECT_EQ(31u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "150"}, true, 120));
    EXPECT_EQ(11u, time.getHardLimit());
}

TEST(TimeManagement, OtherControlsKeepTheirLimits) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850"}, true, 16));
    EXPECT_FALSE(time.isIncremental());
    EXPECT_EQ(125u, time.getSoftLimit());
    EXPECT_EQ(750u, time.getHardLimit());

    time.adjust(100, 7);
    time.adjust(60, 8);
    EXPECT_EQ(187u, time.getSoftLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "movestogo", "20"}, true, 16));
    EXPECT_FALSE(time.isIncremental());
    EXPECT_EQ(402u, time.getSoftLimit());
    EXPECT_EQ(805u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "movetime", "500"}, true, 16));
    EXPECT_FALSE(time.isIncremental());
    EXPECT_EQ(500u, time.getSoftLimit());
    EXPECT_EQ(500u, time.getHardLimit());
}

TEST(TimeManagement, OnlyATimeLimitIsIncremental) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "depth", "8"}, true));
    EXPECT_FALSE(time.isIncremental());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "nodes", "1000"}, true));
    EXPECT_FALSE(time.isIncremental());

    ASSERT_TRUE(time.parseTime({"go", "infinite"}, true));
    EXPECT_FALSE(time.isIncremental());

    ASSERT_TRUE(time.parseTime({"go", "ponder", "wtime", "9850", "winc", "100"}, true));
    EXPECT_TRUE(time.isIncremental());
    time.setPonderMode(true);
    EXPECT_FALSE(time.isIncremental());
}

TEST(TimeManagement, HardLimitEndsTheMove) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "20", "winc", "100"}, true, 0));
    ASSERT_EQ(1u, time.getHardLimit());
    EXPECT_FALSE(time.isOver(0, 13));
    EXPECT_TRUE(time.isOver(1, 13));

    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "100"}, true, 16));
    EXPECT_FALSE(time.isOver(407, 408));
    EXPECT_TRUE(time.isOver(408, 408));

    // No limit counts while pondering
    time.setPonderMode(true);
    EXPECT_FALSE(time.isOver(100000, 408));

    // The other controls stop at the soft limit, wherever it is
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850"}, true, 16));
    ASSERT_EQ(750u, time.getHardLimit());
    EXPECT_FALSE(time.isOver(750, 1000));
    EXPECT_TRUE(time.isOver(1000, 1000));

    ASSERT_TRUE(time.parseTime({"go", "depth", "8"}, true, 16));
    EXPECT_FALSE(time.isOver(100000, 1));
}

//
//  The soft limit at 10 s + 0.1 s, after a ponder search with 2 s + 0.1 s that opened the game and got a ponderhit, a stop or both
//

static U32 softLimitAfterPonder(bool ponderHit, bool stop) {
    auto search = std::make_unique<Search>();
    search->m_principalSearcher = true;
    search->setInitialPosition();
    Time::instance().onNewGame();

    auto time = Time::instance();
    time.parseTime({"go", "ponder", "wtime", "2000", "winc", "100"}, true, 16);

    if (ponderHit)
        search->setPonderHit();

    if (stop)
        search->stopPrincipalSearch();

    testing::internal::CaptureStdout();
    search->startSearch(time, 1, true);
    testing::internal::GetCapturedStdout();

    time = Time::instance();
    time.parseTime({"go", "wtime", "10000", "winc", "100"}, true, 16);
    Time::instance().onNewGame();
    return time.getSoftLimit();
}

TEST(TimeManagement, OnlyAPlayedMoveSetsTheScale) {
    InitBitboards();
    Position::InitHashNumbers();
    if (!Evaluator::initEval())
        GTEST_SKIP() << "no usable embedded network; this check needs a real evaluation";

    ASSERT_TRUE(TTable::instance().setHashSize(16, 1));

    EXPECT_EQ(408u, softLimitAfterPonder(false, true));
    EXPECT_EQ(359u, softLimitAfterPonder(true, true));
    EXPECT_EQ(359u, softLimitAfterPonder(true, false));
}

//
//  A game's second move, after a first one that ended at a score of 50 with an old best move
//

static TimeFactor secondMove() {
    TimeFactor factor;
    factor.start();

    for (int age = 0; age < 20; ++age)
        factor.update(50, age, 0, 900);

    factor.start();
    return factor;
}

TEST(TimeFactor, FirstMoveOfAGameGetsMore) {
    TimeFactor factor;
    factor.start();
    EXPECT_NEAR(2.677876, factor.update(50, 0, 0, 0), 1e-5);

    factor.start();
    factor.start(); // a search without a finished iteration changes nothing
    EXPECT_NEAR(0.761642, factor.update(50, 0, 0, 0), 1e-5);
}

TEST(TimeFactor, BestMove) {
    EXPECT_NEAR(1.000799, secondMove().update(50, 0, 0, 900), 1e-5);
    EXPECT_NEAR(0.409732, secondMove().update(50, 20, 0, 900), 1e-5);
    EXPECT_NEAR(0.893846, secondMove().update(50, 0, 0, 1000), 1e-5);

    // A change counts less in each later iteration
    auto factor = secondMove();
    EXPECT_NEAR(3.060958, factor.update(50, 0, 1, 900), 1e-5);
    EXPECT_NEAR(1.839750, factor.update(50, 1, 0, 900), 1e-5);
    EXPECT_NEAR(1.342442, factor.update(50, 2, 0, 900), 1e-5);
}

TEST(TimeFactor, FallingScore) {
    EXPECT_NEAR(1.598204, secondMove().update(20, 0, 0, 900), 1e-5);

    auto factor = secondMove();
    for (int i = 0; i < 4; ++i)
        EXPECT_NEAR(1.000799, factor.update(50, 0, 0, 900), 1e-5);

    EXPECT_NEAR(3.053631, factor.update(10, 0, 0, 900), 1e-5);

    // Four iterations later only the fall since the last move is left
    for (int i = 0; i < 3; ++i)
        factor.update(10, 0, 0, 900);

    EXPECT_NEAR(1.969490, factor.update(10, 0, 0, 900), 1e-5);
}
