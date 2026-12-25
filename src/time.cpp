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

#include "time.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

//
//  Reads the ms after a keyword
//

static U32 readTime(const std::vector<std::string> & cmdline, size_t & i) {
    if (i + 1 >= cmdline.size())
        return 0;

    char * end      = nullptr;
    const auto text = cmdline[i + 1].c_str();
    const auto time = std::strtoll(text, &end, 10);

    if (end != text)
        ++i;

    return static_cast<U32>(std::clamp<long long>(time, 0, INT32_MAX));
}

Time::Time() : m_movesPlayed(0), m_gameScale(0)
{
    reset();
}

Time & Time::instance()
{
    static Time instance;
    return instance;
}

void Time::reset()
{
    m_softLimit = 1000;
    m_hardLimit = 1000;

    m_infinite    = false;
    m_incremental = false;
    m_movetime    = 0;
    m_increment   = 0;
    m_moves       = 0;
    m_depth       = 0;
    m_nodes       = 0;

    m_remainingTime      = 0;
    m_remainingEnemyTime = 0;

    resetAdjustment();
}

void Time::onNewGame()
{
    m_movesPlayed = 0;
    m_gameScale   = 0;
}

bool Time::parseTime(const std::vector<std::string> & cmdline, bool whiteSide, int ply)
{
    reset();

    auto limit = cmdline.size();

    for (size_t i = 1; i < limit; ++i)
    {
        if (cmdline[i] == "infinite")
        {
            m_infinite = true;
            break;
        }
        else if (cmdline[i] == "depth")
        {
            m_depth = atoi(cmdline[i + 1].c_str());
            break;
        }
        else if (cmdline[i] == "nodes")
        {
            if (i + 1 >= limit)
                return false;
            m_nodes = atoi(cmdline[i + 1].c_str());
            break;
        }
        else if (cmdline[i] == "movetime")
        {
            if (i + 1 >= limit)
                return false;

            m_movetime = atoi(cmdline[i + 1].c_str());
            break;
        }
        else if (cmdline[i] == "movestogo")
        {
            if (i + 1 >= limit)
                return false;

            m_moves = atoi(cmdline[i + 1].c_str());
            ++i;
        }
        else if (cmdline[i] == "wtime" || cmdline[i] == "btime")
        {
            auto & clock = (cmdline[i] == "wtime") == whiteSide ? m_remainingTime : m_remainingEnemyTime;
            clock        = readTime(cmdline, i);
        }
        else if ((cmdline[i] == "winc" && whiteSide) || (cmdline[i] == "binc" && !whiteSide))
            m_increment = readTime(cmdline, i);
    }

    return evaluate(ply);
}

bool Time::evaluate(int ply)
{
    //
    //  Absolute time control per move
    //

    if (m_movetime)
    {
        m_hardLimit = m_movetime;
        m_softLimit = m_movetime;

        return true;
    }

    if (m_remainingTime > 200)
        m_remainingTime -= 100; // allocate some reserve
    else if (m_increment && !m_moves)
        m_remainingTime /= 2;

    //
    //  Fixed time per number of moves
    //

    if (m_moves)
    {
        m_hardLimit = (m_remainingTime / m_moves) + (m_increment / 2) + getEnemyLowTimeBonus();

        if (m_moves == 1)
            m_hardLimit /= 2;
        else
            m_hardLimit = getMiddleGameTimeBonus(m_remainingTime, m_hardLimit);

        m_softLimit = m_hardLimit / 2;
        return true;
    }

    //
    //  Normal time control
    //

    if (m_increment && getTimeMode() == TimeControl::TimeLimit)
        setIncrementLimits(ply);
    else {
        m_hardLimit = m_remainingTime / 13;
        m_softLimit = m_hardLimit / 6;
    }

    return true;
}

void Time::setIncrementLimits(int ply) {

    //
    //  Share out the clock and the increments of up to 50 more moves, less 10 ms of overhead for each
    //

    const double clock    = m_remainingTime;
    const int    moves    = clock < 1000 ? static_cast<int>(clock * s_movesAhead / 1000) : int(s_movesAhead);
    const double timeLeft = std::max(1.0, clock + m_increment * (moves - 1.0) - s_overhead * (moves + 2.0));

    if (m_gameScale <= 0)
        m_gameScale = s_gameLog / 10000.0 * std::log10(timeLeft) - s_gameBase / 10000.0;

    //
    //  The share of a move grows with the ply
    //

    const double logClock = std::log10(std::max(1.0, clock) / 1000);
    const double growth   = std::min(s_shareGrowth / 10000000.0 + s_shareLog / 100000000.0 * logClock, 0.004905);
    const double share    = std::min(s_shareBase / 1000000.0 + std::pow(ply + s_sharePly / 100000.0, s_sharePower / 100000.0) * growth, s_shareMax / 100000.0 * clock / timeLeft);
    const double room     = std::min(std::max(3.3744 + 3.0608 * logClock, 3.1441) + ply / 12.352, s_hardMax / 1000.0);
    const double plan     = std::min(share * std::max(m_gameScale, 0.1) * timeLeft, 0.65 * clock); // sane for any values of the options
    const double soft     = std::max(1.0, plan);

    m_incremental = true;
    m_softLimit   = static_cast<U32>(soft + 0.5);
    m_hardLimit   = static_cast<U32>(std::max(soft, std::min(s_hardClock / 10000.0 * clock - s_overhead, room * soft)) + 0.5);
}

void Time::adjust(EVAL score, int depth)
{
    if (m_incremental)
        return;

    //
    //  Ignore shallow depth
    //

    if (depth < 8) {
        m_prevScore = score;
        return;
    }

    //
    //  If score is dropping, request more time
    //

    if (m_prevScore > score) {
        m_softLimit  = static_cast<U32>(m_softLimit * std::min(1.0 + static_cast<double>(static_cast<double>(m_prevScore) - static_cast<double>(score)) / 80.0, 1.5));
        m_softLimit  = std::min(m_softLimit, m_hardLimit);
    }

    m_prevScore = score;
}
void Time::resetAdjustment()
{
    m_onPv  = false;
    m_prevScore = DRAW_SCORE;
}

U32 Time::getSoftLimit()
{
    return m_softLimit;
}

U32 Time::getHardLimit()
{
    return m_hardLimit;
}

U32 Time::getDepthLimit()
{
    return m_depth;
}

U32 Time::getNodesLimit()
{
    return m_nodes;
}

Time::TimeControl Time::getTimeMode()
{
    if (m_infinite)
        return TimeControl::Infinite;

    if (m_depth)
        return TimeControl::DepthLimit;

    if (m_nodes)
        return TimeControl::NodesLimit;

    return TimeControl::TimeLimit;
}

bool Time::isIncremental() {
    return m_incremental && getTimeMode() == TimeControl::TimeLimit;
}

bool Time::isOver(U32 elapsed, U64 softLimit) {
    return getTimeMode() == TimeControl::TimeLimit && (elapsed >= softLimit || (m_incremental && elapsed >= m_hardLimit));
}

void Time::setPonderMode(bool ponder)
{
    m_infinite  = ponder;
    m_depth     = 0;
    m_nodes     = 0;
}

U32 Time::getEnemyLowTimeBonus()
{
    if (!m_remainingTime || !m_remainingEnemyTime)
        return 0;

    if (m_remainingTime <= m_remainingEnemyTime)
        return 0;

    if ((m_remainingTime / m_remainingEnemyTime) > 5)
        return 0;

    U32 diff = m_remainingTime - m_remainingEnemyTime;

    return (diff / 10);
}

U32 Time::getMiddleGameTimeBonus(U32 remainingTime, U32 hardLimit)
{
    //
    //  During first 20/40 moves allocate more time
    //

    if (m_movesPlayed < 20)
        hardLimit = static_cast<U32>(hardLimit * 1.50);

    return std::min(hardLimit, remainingTime);
}

void TimeFactor::start() {
    m_prevAverage   = m_average;
    m_prevReduction = m_reduction;
    m_changes       = 0;
    m_iterations    = 0;
}

double TimeFactor::update(EVAL score, int stability, int bestMoveChanges, int bestMoveShare) {
    if (!m_iterations) {
        m_average = score;
        std::fill_n(m_scores, 4, score);
    }

    m_changes   = m_changes * s_changesDecay / 1024 + bestMoveChanges;
    m_reduction = std::clamp(s_stableBase / 100000.0 + s_stableSlope / 1000000.0 * stability, s_stableMin / 1000.0, s_stableMax / 1000.0);

    //
    //  More time when the score falls or the best move changes, less when the best move is old or took nearly all nodes
    //

    const double falling     = std::clamp(s_fallBase / 10000.0 + s_fallAverage / 100000.0 * (m_prevAverage - score) + s_fallIteration / 100000.0 * (m_scores[m_iterations % 4] - score), s_fallMin / 1000.0, s_fallMax / 1000.0);
    const double instability = s_changesBase / 1000.0 + s_changesMul / 1000.0 * m_changes;
    const double reduction   = (s_reductionBase / 1000.0 + m_prevReduction) / (s_reductionDivisor / 1000.0 * m_reduction);
    const double effort      = std::min(s_effortBase / 100000.0 - s_effortSlope / 100000000.0 * bestMoveShare, s_effortMax / 1000.0);

    m_average                    = (m_average * (1024 - s_averageWeight) + score * s_averageWeight) / 1024;
    m_scores[m_iterations++ % 4] = score;

    return falling * instability * reduction * effort;
}
