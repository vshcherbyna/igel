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
    void onMove(U32 elapsed);
    void adjust(EVAL score, int depth);
    void resetAdjustment();
    bool parseTime(const std::vector<std::string> & cmdline, bool whiteSide, int ply = 0);
    TimeControl getTimeMode();
    bool isDynamic();
    bool isOver(U32 elapsed, U64 softLimit);
    void setPonderMode(bool ponder);
    U32 getSoftLimit();
    U32 getHardLimit();
    U32 getDepthLimit();
    U32 getNodesLimit();

public:
    static int ceiling;

private:
    void reset();
    bool evaluate(int ply);
    void setIncrementLimits(int ply);
    void setCyclicLimits(int ply);

private:
    U32 m_softLimit;
    U32 m_hardLimit;

private:
    bool m_infinite;
    bool m_dynamic;
    U32 m_movetime,
        m_increment,
        m_moves,
        m_depth,
        m_nodes,
        m_remainingTime;

private:
    bool m_onPv;
    EVAL m_prevScore;
    double m_gameScale;
    double m_overhead;
    double m_clockLeft;
    int m_ply;
    double m_clockScale;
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
    double m_reduction     = 0.582;
    double m_prevReduction = 0.582;
    double m_changes       = 0;
    EVAL   m_scores[4]     = {};
    int    m_iterations    = 0;
};

#endif // TIME_H
