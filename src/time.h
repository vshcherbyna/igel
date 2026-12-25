/*
*  Igel - a UCI chess playing engine derived from GreKo 2018.01
*
*  Copyright (C) 2018-2025 Volodymyr Shcherbyna <volodymyr@shcherbyna.com>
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

#ifndef TIME_H
#define TIME_H

#include <cstdint>
#include "tune.h"
#include "types.h"

class Time
{
public:
    Time();
    ~Time() = default;
    static Time & instance();

public:
    enum TimeControl
    {
        Infinite,
        DepthLimit,
        NodesLimit,
        TimeLimit
    };

public:
    void onNewGame();
    void adjust(EVAL score, int depth);
    void resetAdjustment();
    bool parseTime(const std::vector<std::string> & cmdline, bool whiteSide, int ply = 0);
    TimeControl getTimeMode();
    bool isIncremental();
    bool isOver(U32 elapsed, U64 softLimit);
    void setPonderMode(bool ponder);
    U32 getSoftLimit();
    U32 getHardLimit();
    U32 getDepthLimit();
    U32 getNodesLimit();

private:
    void reset();
    bool evaluate(int ply);
    void setIncrementLimits(int ply);
    U32 getEnemyLowTimeBonus();
    U32 getMiddleGameTimeBonus(U32 remainingTime, U32 hardLimit);

private:
    U32 m_softLimit;
    U32 m_hardLimit;

private:
    bool m_infinite;
    bool m_incremental;
    U32 m_movetime,
        m_increment,
        m_moves,
        m_depth,
        m_nodes,
        m_remainingTime,
        m_remainingEnemyTime;

private:
    bool m_onPv;
    EVAL m_prevScore;
    U32  m_movesPlayed;
    double m_gameScale;

    TUNABLE(s_movesAhead,  "TimeMovesAhead",      50,     20,     100,      4.00, 0.0020);
    TUNABLE(s_overhead,    "TimeOverhead",        10,      4,      40,      2.00, 0.0020);
    TUNABLE(s_gameLog,     "TimeGameLog",       3272,   1500,    5500,    100.00, 0.0020);
    TUNABLE(s_gameBase,    "TimeGameBase",      4141,      0,    9000,    300.00, 0.0020);
    TUNABLE(s_shareBase,   "TimeShareBase",    12112,   4000,   24000,   2500.00, 0.0020);
    TUNABLE(s_sharePly,    "TimeSharePly",    322713,      0, 2000000, 110000.00, 0.0020);
    TUNABLE(s_sharePower,  "TimeSharePower",   46866,  20000,   80000,   1500.00, 0.0020);
    TUNABLE(s_shareGrowth, "TimeShareGrowth",  29869,  12000,   45000,   4000.00, 0.0020);
    TUNABLE(s_shareLog,    "TimeShareLog",     33554, -20000,  100000,  15000.00, 0.0020);
    TUNABLE(s_shareMax,    "TimeShareMax",     19404,   8000,   32000,   2500.00, 0.0020);
    TUNABLE(s_hardMax,     "TimeHardMax",       6873,   3000,   12000,    800.00, 0.0020);
    TUNABLE(s_hardClock,   "TimeHardClock",     8097,   5000,    9200,    390.00, 0.0020);
};

//
//  How much of the soft limit a move gets, from the iterations it has finished
//

class TimeFactor
{
public:
    void start();
    double update(EVAL score, int stability, int bestMoveChanges, int bestMoveShare);

private:
    double m_average       = CHECKMATE_SCORE;
    double m_prevAverage   = CHECKMATE_SCORE;
    double m_reduction     = s_firstReduction / 1000.0;
    double m_prevReduction = s_firstReduction / 1000.0;
    double m_changes       = 0;
    EVAL   m_scores[4]     = {};
    int    m_iterations    = 0;

    TUNABLE(s_stableBase,       "TimeStableBase",        25418,      0,  60000,  4000.00, 0.0020);
    TUNABLE(s_stableSlope,      "TimeStableSlope",       77585,  30000, 150000, 11000.00, 0.0020);
    TUNABLE(s_stableMin,        "TimeStableMin",           629,    300,    960,    80.00, 0.0020);
    TUNABLE(s_stableMax,        "TimeStableMax",          1544,   1000,   3000,   100.00, 0.0020);
    TUNABLE(s_fallBase,         "TimeFallBase",           1148,  -4000,   6000,  1100.00, 0.0020);
    TUNABLE(s_fallAverage,      "TimeFallAverage",        2300,      0,   6000,   600.00, 0.0020);
    TUNABLE(s_fallIteration,    "TimeFallIteration",      1100,      0,   5000,   380.00, 0.0020);
    TUNABLE(s_fallMin,          "TimeFallMin",             576,    300,    960,    45.00, 0.0020);
    TUNABLE(s_fallMax,          "TimeFallMax",            1728,   1000,   3200,   250.00, 0.0020);
    TUNABLE(s_changesBase,      "TimeChangesBase",        1077,    500,   2000,    50.00, 0.0020);
    TUNABLE(s_changesMul,       "TimeChangesMul",         2229,      0,   6000,   650.00, 0.0020);
    TUNABLE(s_changesDecay,     "TimeChangesDecay",        512,      0,    960,    80.00, 0.0020);
    TUNABLE(s_reductionBase,    "TimeReductionBase",      1468,    200,   4000,   200.00, 0.0020);
    TUNABLE(s_reductionDivisor, "TimeReductionDivisor",   2284,   1200,   4500,    80.00, 0.0020);
    TUNABLE(s_effortBase,       "TimeEffortBase",       164225, 140000, 200000,  7500.00, 0.0020);
    TUNABLE(s_effortSlope,      "TimeEffortSlope",       88819,  40000, 130000,  8000.00, 0.0020);
    TUNABLE(s_effortMax,        "TimeEffortMax",           838,    500,   1300,    75.00, 0.0020);
    TUNABLE(s_averageWeight,    "TimeAverageWeight",       512,     64,   1024,    80.00, 0.0020);
    TUNABLE(s_firstReduction,   "TimeFirstReduction",      850,    400,   1600,   150.00, 0.0020);
};

#endif // TIME_H
