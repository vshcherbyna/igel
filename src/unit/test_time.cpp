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
    EXPECT_TRUE(time.isDynamic());
    EXPECT_EQ(408u, time.getSoftLimit());
    EXPECT_EQ(3053u, time.getHardLimit());

    // Score drops act through TimeFactor
    time.adjust(100, 7);
    time.adjust(60, 8);
    EXPECT_EQ(408u, time.getSoftLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "btime", "60000", "binc", "600"}, false, 17));
    EXPECT_EQ(3349u, time.getSoftLimit());
    EXPECT_EQ(25225u, time.getHardLimit());

    // The scale and the hard limit have a lower ceiling if the increment is small
    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1800000", "winc", "3000"}, true, 16));
    EXPECT_EQ(61361u, time.getSoftLimit());
    EXPECT_EQ(245445u, time.getHardLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1800000", "winc", "18000"}, true, 16));
    EXPECT_EQ(145092u, time.getSoftLimit());
    EXPECT_EQ(1092830u, time.getHardLimit());

    // It starts when the first clock is above 250 increments
    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "750100", "winc", "3000"}, true, 16));
    EXPECT_EQ(44649u, time.getSoftLimit());
    EXPECT_EQ(336298u, time.getHardLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "750101", "winc", "3000"}, true, 16));
    EXPECT_EQ(28112u, time.getSoftLimit());
    EXPECT_EQ(112449u, time.getHardLimit());
}

TEST(TimeManagement, HardLimitOfAFastGame) {
    struct Case { const char * clock; const char * increment; int ply; U32 softLimit; U32 hardLimit; };

    const Case cases[] = {
        {"1000", "10", 16, 18, 62},
        {"1000", "10", 24, 19, 100},
        {"700", "10", 40, 13, 122},
        {"300", "10", 90, 3, 140},
        {"60", "1", 16, 1, 1},
        {"3000", "30", 16, 90, 490},
        {"10000", "100", 16, 408, 3053},
        {"10000", "100", 0, 299, 2207},
        {"60000", "600", 16, 3306, 24903},

        // The limit of a small increment
        {"3000", "5", 0, 45, 89},
        {"3000", "5", 60, 84, 338}
    };

    for (const auto & [clock, increment, ply, softLimit, hardLimit] : cases) {
        Time time;
        ASSERT_TRUE(time.parseTime({"go", "wtime", clock, "winc", increment}, true, ply));
        EXPECT_EQ(softLimit, time.getSoftLimit()) << clock << " + " << increment << ", ply " << ply;
        EXPECT_EQ(hardLimit, time.getHardLimit()) << clock << " + " << increment << ", ply " << ply;
    }
}

TEST(TimeManagement, MovesToGo) {
    struct Case { const char * clock; const char * increment; const char * moves; int ply; U32 softLimit; U32 hardLimit; };

    // The first and later moves of a period, the second period, long clocks, more moves than are planned for, an increment, and short clocks
    const Case cases[] = {
        {"10000", "0", "40", 16, 268, 1715}, {"5000", "0", "20", 56, 229, 1323}, {"1300", "0", "5", 86, 222, 757}, {"600", "0", "2", 92, 229, 359}, {"300", "0", "1", 94, 130, 140},
        {"10200", "0", "40", 96, 448, 2616}, {"60000", "0", "40", 16, 2205, 13390}, {"900000", "0", "40", 16, 43813, 250377}, {"60000", "0", "80", 16, 2162, 13177}, {"10000", "100", "40", 16, 395, 2361},
        {"1000", "0", "40", 16, 10, 71}, {"500", "0", "20", 56, 7, 50}, {"250", "0", "5", 86, 13, 64}
    };

    for (const auto & [clock, increment, moves, ply, softLimit, hardLimit] : cases) {
        Time time;
        ASSERT_TRUE(time.parseTime({"go", "wtime", clock, "btime", "100", "winc", increment, "movestogo", moves}, true, ply));
        EXPECT_TRUE(time.isDynamic());
        EXPECT_EQ(softLimit, time.getSoftLimit()) << clock << " + " << increment << ", " << moves << " to go";
        EXPECT_EQ(hardLimit, time.getHardLimit()) << clock << " + " << increment << ", " << moves << " to go";

        // Score drops act through TimeFactor
        time.adjust(100, 7);
        time.adjust(60, 8);
        EXPECT_EQ(softLimit, time.getSoftLimit());
    }
}

TEST(TimeManagement, MovesToGoValues) {
    const std::pair<std::string, U32> values[] = {
        {"20", 520}, {"20junk", 520}, {"47", 260}, {"48", 260}, {"2147483648", 260}, {"4294967298", 260}, {"99999999999999999999", 260}
    };

    for (const auto & [text, softLimit] : values) {
        Time time;
        ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "movestogo", text}, true, 16));
        EXPECT_EQ(softLimit, time.getSoftLimit()) << text;
    }

    // None to go, a number below zero and no number at all are the same as no keyword
    const std::vector<std::string> lines[] = {
        {"go", "wtime", "9850", "movestogo", "0"}, {"go", "wtime", "9850", "movestogo", "-5"}, {"go", "wtime", "9850", "movestogo"}, {"go", "movestogo", "wtime", "9850"}
    };

    for (const auto & line : lines) {
        Time time;
        ASSERT_TRUE(time.parseTime(line, true, 16));
        EXPECT_FALSE(time.isDynamic());
        EXPECT_EQ(750u, time.getHardLimit());
    }

    // A limit behind an empty one is still read, and needs its number
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "movestogo", "depth", "8"}, true, 16));
    EXPECT_EQ(Time::TimeControl::DepthLimit, time.getTimeMode());
    EXPECT_EQ(8u, time.getDepthLimit());

    for (const auto limit : { "depth", "nodes", "movetime" })
        EXPECT_FALSE(time.parseTime({"go", "wtime", "9850", "movestogo", limit}, true, 16)) << limit;
}

//
//  The soft limit with 1 s for 20 moves, after moves that took 20 ms each and cost this much more
//

static U32 softLimitAfterMoves(const std::vector<int> & overheads, int increment = 0) {
    Time time;
    int  moves = 20 + static_cast<int>(overheads.size());
    int  ply   = 56 - 2 * static_cast<int>(overheads.size());
    int  clock = 1000;

    for (const auto overhead : overheads)
        clock += 20 + overhead - increment;

    for (const auto overhead : overheads) {
        EXPECT_TRUE(time.parseTime({"go", "wtime", std::to_string(clock), "winc", std::to_string(increment), "movestogo", std::to_string(moves--)}, true, ply));
        time.onMove(20);
        clock -= 20 + overhead - increment;
        ply   += 2;
    }

    EXPECT_TRUE(time.parseTime({"go", "wtime", std::to_string(clock), "winc", std::to_string(increment), "movestogo", std::to_string(moves)}, true, ply));
    return time.getSoftLimit();
}

TEST(TimeManagement, OverheadOfAMove) {
    EXPECT_EQ(27u, softLimitAfterMoves({}));
    EXPECT_EQ(27u, softLimitAfterMoves(std::vector<int>(20, 6)));
    EXPECT_EQ(30u, softLimitAfterMoves(std::vector<int>(20, 3)));
    EXPECT_EQ(33u, softLimitAfterMoves(std::vector<int>(20, 0)));

    // More than 6 ms count as 6, and a clock that goes up as none
    EXPECT_EQ(27u, softLimitAfterMoves(std::vector<int>(20, 15)));
    EXPECT_EQ(33u, softLimitAfterMoves(std::vector<int>(20, -10)));

    // An increment is no overhead
    EXPECT_EQ(softLimitAfterMoves({}, 10), softLimitAfterMoves(std::vector<int>(20, 6), 10));

    // It falls step by step and goes up at once
    std::vector<int> overheads(3, 0);
    EXPECT_EQ(30u, softLimitAfterMoves(overheads));
    overheads.resize(20);
    overheads.back() = 6;
    EXPECT_EQ(27u, softLimitAfterMoves(overheads));
}

TEST(TimeManagement, OnlyTheNextMoveShowsAnOverhead) {
    const auto softLimit = [](Time time, const std::string & moves, int ply) {
        EXPECT_TRUE(time.parseTime({"go", "wtime", "1000", "movestogo", moves}, true, ply));
        return time.getSoftLimit();
    };

    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1000", "movestogo", "20"}, true, 16));
    time.onMove(0);

    // The next move of the same side and period shows that this one cost nothing, others show nothing
    EXPECT_GT(softLimit(time, "19", 18), softLimit(Time(), "19", 18));
    EXPECT_EQ(softLimit(time, "19", 17), softLimit(Time(), "19", 17));
    EXPECT_EQ(softLimit(time, "18", 18), softLimit(Time(), "18", 18));
    EXPECT_EQ(softLimit(time, "40", 18), softLimit(Time(), "40", 18));

    // A new game forgets it
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1000", "movestogo", "19"}, true, 18));
    time.onNewGame();
    EXPECT_EQ(softLimit(time, "18", 20), softLimit(Time(), "18", 20));

    // Two plies after the largest ones is no move
    for (const auto & [ply, wrapped] : { std::pair(INT32_MAX - 1, INT32_MIN), std::pair(INT32_MAX, INT32_MIN + 1) }) {
        Time last;
        ASSERT_TRUE(last.parseTime({"go", "wtime", "1000", "movestogo", "20"}, true, ply));
        last.onMove(0);
        ASSERT_TRUE(last.parseTime({"go", "wtime", "1000", "movestogo", "19"}, true, wrapped));
        EXPECT_EQ(softLimit(last, "20", 56), softLimit(Time(), "20", 56));
    }
}

TEST(TimeManagement, IncrementsAfterMovesToGo) {
    Time time;

    for (int moves = 20; moves > 0; --moves) {
        ASSERT_TRUE(time.parseTime({"go", "wtime", "1000", "movestogo", std::to_string(moves)}, true, 96 - 2 * moves));
        time.onMove(0);
    }

    // These moves cost nothing, but the limits are those of a game with an increment
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1000", "winc", "10"}, true, 96));
    EXPECT_EQ(28u, time.getSoftLimit());
    EXPECT_EQ(652u, time.getHardLimit());
}

TEST(TimeManagement, EveryMoveToGoGetsItsPart) {
    for (const int period : { 5, 20, 40, 60 }) {
        for (const int percent : { 100, 125, 150 }) {
            U32 clock = 250 * period;

            // Moves that take this much of the soft limit leave time for the last one
            for (int moves = period; moves > 0; --moves) {
                Time time;
                ASSERT_TRUE(time.parseTime({"go", "wtime", std::to_string(clock), "movestogo", std::to_string(moves)}, true, 16 + 2 * (period - moves)));
                ASSERT_GE(time.getSoftLimit(), 30u) << moves << " of " << period << " to go, " << percent << "%";
                clock -= std::min(time.getSoftLimit() * percent / 100, time.getHardLimit());
            }

            EXPECT_GE(clock, 80u);
            EXPECT_LE(clock, 210u);
        }
    }
}

TEST(TimeManagement, FirstClockOfAGameSetsItsScale) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "2000", "winc", "100"}, true, 80));
    EXPECT_EQ(228u, time.getSoftLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "100"}, true, 16));
    ASSERT_TRUE(time.parseTime({"go", "wtime", "2000", "winc", "100"}, true, 80));
    EXPECT_EQ(259u, time.getSoftLimit());

    // A long game keeps its ceilings, a game that starts here has the higher ones
    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "1800000", "winc", "3000"}, true, 16));
    ASSERT_TRUE(time.parseTime({"go", "wtime", "180000", "winc", "3000"}, true, 52));
    EXPECT_EQ(13392u, time.getSoftLimit());
    EXPECT_EQ(53568u, time.getHardLimit());

    time.onNewGame();
    ASSERT_TRUE(time.parseTime({"go", "wtime", "180000", "winc", "3000"}, true, 52));
    EXPECT_EQ(19299u, time.getSoftLimit());
    EXPECT_EQ(131447u, time.getHardLimit());
}

TEST(TimeManagement, OtherLimitsLeaveTheScaleAlone) {
    for (const auto limit : { "depth", "nodes", "movestogo" }) {
        Time time;
        ASSERT_TRUE(time.parseTime({"go", "wtime", "2000", "winc", "100", limit, "1"}, true, 16));
        ASSERT_TRUE(time.parseTime({"go", "wtime", "10000", "winc", "100"}, true, 16));
        EXPECT_EQ(408u, time.getSoftLimit());
    }
}

TEST(TimeManagement, LimitsStayInsideTheClock) {
    for (const auto increment : { "0", "1", "100", "30000", "4294967295" }) {
        for (const auto moves : { "0", "1", "2", "5", "40", "4294967295" }) {
            Time time;
            ASSERT_TRUE(time.parseTime({"go", "wtime", "10800000", "winc", increment}, true, 0));

            for (U32 clock = 0; clock < 20000; clock += clock < 2000 ? 1 : 97) {
                const U32 usable = clock > 200 ? clock - 100 : clock / 2;

                for (int ply : { 0, 80, 1000 }) {
                    ASSERT_TRUE(time.parseTime({"go", "wtime", std::to_string(clock), "winc", increment, "movestogo", moves}, true, ply));

                    if (!time.isDynamic())
                        continue;

                    ASSERT_GE(time.getSoftLimit(), 1u);
                    ASSERT_GE(time.getHardLimit(), time.getSoftLimit());
                    ASSERT_LE(time.getHardLimit(), usable * 74 / 100 + 1) << clock << " + " << increment << ", " << moves << " to go";
                }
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
    EXPECT_FALSE(time.isDynamic());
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
        {"go", "wtime", "9850", "winc"}, {"go", "wtime", "9850", "binc"}, {"go", "wtime", "9850", "btime"}, {"go", "btime", "binc", "winc", "wtime", "9850"}
    };

    for (const auto & line : lines) {
        Time time;
        ASSERT_TRUE(time.parseTime(line, true, 16));
        EXPECT_FALSE(time.isDynamic());
        EXPECT_EQ(750u, time.getHardLimit());
    }

    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime"}, true));
    EXPECT_EQ(0u, time.getHardLimit());
}

TEST(TimeManagement, LargestCyclicClocks) {
    for (const auto clock : { "2147483647", "3000000100", "4294967295" }) {
        for (const auto increment : { "0", "202", "1000000000", "4294967295" }) {
            for (const auto moves : { "1", "2", "40", "4294967295" }) {
                Time time;
                ASSERT_TRUE(time.parseTime({"go", "wtime", clock, "winc", increment, "movestogo", moves}, true));
                ASSERT_GE(time.getSoftLimit(), 2147483547u / 50);
                ASSERT_GE(time.getHardLimit(), time.getSoftLimit());
                ASSERT_LE(time.getHardLimit(), 2147483547u / 100 * 74);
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

    ASSERT_TRUE(time.parseTime({"go", "wtime", "201", "movestogo", "1"}, true, 94));
    EXPECT_EQ(68u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "200", "movestogo", "1"}, true, 94));
    EXPECT_EQ(67u, time.getHardLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "150"}, true, 120));
    EXPECT_EQ(11u, time.getHardLimit());
}

TEST(TimeManagement, OtherControlsKeepTheirLimits) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850"}, true, 16));
    EXPECT_FALSE(time.isDynamic());
    EXPECT_EQ(125u, time.getSoftLimit());
    EXPECT_EQ(750u, time.getHardLimit());

    time.adjust(100, 7);
    time.adjust(60, 8);
    EXPECT_EQ(187u, time.getSoftLimit());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "movetime", "500"}, true, 16));
    EXPECT_FALSE(time.isDynamic());
    EXPECT_EQ(500u, time.getSoftLimit());
    EXPECT_EQ(500u, time.getHardLimit());
}

TEST(TimeManagement, OnlyATimeLimitIsDynamic) {
    Time time;
    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "depth", "8"}, true));
    EXPECT_FALSE(time.isDynamic());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "winc", "100", "nodes", "1000"}, true));
    EXPECT_FALSE(time.isDynamic());

    ASSERT_TRUE(time.parseTime({"go", "wtime", "9850", "movestogo", "20", "depth", "8"}, true));
    EXPECT_FALSE(time.isDynamic());

    ASSERT_TRUE(time.parseTime({"go", "infinite"}, true));
    EXPECT_FALSE(time.isDynamic());

    ASSERT_TRUE(time.parseTime({"go", "ponder", "wtime", "9850", "winc", "100"}, true));
    EXPECT_TRUE(time.isDynamic());
    time.setPonderMode(true);
    EXPECT_FALSE(time.isDynamic());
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

struct TimeTestAccess {
    // How much of its soft limit the next move gets after a first iteration that is far above every earlier score
    static double nextFactor(const Search & search) {
        auto factor = search.m_timeFactor;
        factor.start();
        return factor.update(1000, 0, 0, 0);
    }
};

//
//  A move with moves to go counts for the time of the next one, whatever its control, until a new game starts
//

TEST(TimeManagement, FactorOutlastsTheControl) {
    InitBitboards();
    Position::InitHashNumbers();
    if (!Evaluator::initEval())
        GTEST_SKIP() << "no usable embedded network; this check needs a real evaluation";

    ASSERT_TRUE(TTable::instance().setHashSize(16, 1));

    auto search = std::make_unique<Search>();
    search->m_principalSearcher = true;
    search->setInitialPosition();

    const auto play = [&](const std::vector<std::string> & line) {
        Time time;
        EXPECT_TRUE(time.parseTime(line, true, 16));
        testing::internal::CaptureStdout();
        search->startSearch(time, 1, false);
        testing::internal::GetCapturedStdout();
        return TimeTestAccess::nextFactor(*search);
    };

    const auto first = TimeTestAccess::nextFactor(*search);
    EXPECT_EQ(first, play({"go", "depth", "1"}));
    EXPECT_GT(first, play({"go", "wtime", "100", "movestogo", "1"}));

    search->clearStacks();
    EXPECT_EQ(first, TimeTestAccess::nextFactor(*search));
}

//
//  The clock that a search leaves is the one that the next move expects
//

TEST(TimeManagement, SearchTimeIsNoOverhead) {
    InitBitboards();
    Position::InitHashNumbers();
    if (!Evaluator::initEval())
        GTEST_SKIP() << "no usable embedded network; this check needs a real evaluation";

    ASSERT_TRUE(TTable::instance().setHashSize(16, 1));

    auto search = std::make_unique<Search>();
    search->m_principalSearcher = true;
    search->setInitialPosition();

    // A busy machine can delay a single move
    auto shorter = true;

    for (int i = 0; i < 20 && shorter; ++i) {
        Time time, fresh;
        ASSERT_TRUE(time.parseTime({"go", "wtime", "2000", "movestogo", "20"}, true, 16));

        const auto start = GetProcTime();
        testing::internal::CaptureStdout();
        search->startSearch(time, 1, false);
        testing::internal::GetCapturedStdout();
        const auto clock = std::to_string(2000 - (GetProcTime() - start));

        time = Time::instance();
        ASSERT_TRUE(time.parseTime({"go", "wtime", clock, "movestogo", "19"}, true, 18));
        ASSERT_TRUE(fresh.parseTime({"go", "wtime", clock, "movestogo", "19"}, true, 18));
        shorter = time.getSoftLimit() <= fresh.getSoftLimit();
    }

    Time::instance().onNewGame();
    EXPECT_FALSE(shorter);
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
