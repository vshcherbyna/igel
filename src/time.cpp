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
//  Reads the number after a keyword
//

static U32 readNumber(const std::vector<std::string> & cmdline, size_t & i) {
    if (i + 1 >= cmdline.size())
        return 0;

    char * end        = nullptr;
    const auto text   = cmdline[i + 1].c_str();
    const auto number = std::strtoll(text, &end, 10);

    if (end != text)
        ++i;

    return static_cast<U32>(std::clamp<long long>(number, 0, INT32_MAX));
}

//
//  Plans more on a longer clock, where a move uses less of its plan
//

static double timeScale(double time) {
    return 0.3297 * std::log10(time) - 0.3729;
}

//
//  For the test only: the ceiling on the game scale in percent, 0 for the rules of 3.9.16
//

int Time::ceiling = 0;

Time::Time() : m_gameScale(0), m_overhead(6), m_clockLeft(0), m_ply(0), m_clockScale(1)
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

    m_infinite      = false;
    m_dynamic       = false;
    m_movetime      = 0;
    m_increment     = 0;
    m_moves         = 0;
    m_depth         = 0;
    m_nodes         = 0;
    m_remainingTime = 0;

    resetAdjustment();
}

void Time::onNewGame()
{
    m_gameScale = 0;
    m_overhead  = 6;
    m_moves     = 0;
}

void Time::onMove(U32 elapsed) {
    m_clockLeft -= elapsed;
}

bool Time::parseTime(const std::vector<std::string> & cmdline, bool whiteSide, int ply)
{
    const auto lastMoves = m_moves;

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
            if (i + 1 >= limit)
                return false;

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
            m_moves = readNumber(cmdline, i);
        else if ((cmdline[i] == "wtime" && whiteSide) || (cmdline[i] == "btime" && !whiteSide))
            m_remainingTime = readNumber(cmdline, i);
        else if ((cmdline[i] == "winc" && whiteSide) || (cmdline[i] == "binc" && !whiteSide))
            m_increment = readNumber(cmdline, i);
    }

    //
    //  The overhead of a move is what the last one cost, up to 6 ms, and falls by a quarter at most
    //

    if (m_moves && m_moves + 1 == lastMoves && ply == m_ply + 2LL)
        m_overhead = std::clamp(m_clockLeft - m_remainingTime, 0.75 * m_overhead, 6.0);

    m_clockLeft = m_remainingTime + m_increment;
    m_ply       = ply;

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
    else if (m_increment || m_moves)
        m_remainingTime /= 2;

    if (m_moves && getTimeMode() == TimeControl::TimeLimit)
        setCyclicLimits(ply);
    else if (m_increment && getTimeMode() == TimeControl::TimeLimit) {

        //
        //  For the test only: plan as if the game had started with 30 minutes
        //

        if (m_gameScale <= 0)
            m_clockScale = 1800000.0 / std::max(1U, m_remainingTime);

        m_remainingTime = static_cast<U32>(std::min(m_remainingTime * m_clockScale + 0.5, double(UINT32_MAX)));
        m_increment     = static_cast<U32>(std::min(m_increment * m_clockScale + 0.5, double(UINT32_MAX)));

        setIncrementLimits(ply);

        m_softLimit = static_cast<U32>(m_softLimit / m_clockScale + 0.5);
        m_hardLimit = static_cast<U32>(m_hardLimit / m_clockScale + 0.5);
    }
    else {
        m_hardLimit = m_remainingTime / 13;
        m_softLimit = m_hardLimit / 6;
    }

    return true;
}

void Time::setIncrementLimits(int ply) {

    //
    //  Share out the clock and the increments of up to 47 more moves, less 6 ms of overhead for each
    //

    const double clock    = m_remainingTime;
    const int    moves    = clock < 1000 ? static_cast<int>(clock * 0.047) : 47;
    const double timeLeft = std::max(1.0, clock + m_increment * (moves - 1.0) - 6.0 * (moves + 2));

    if (m_gameScale <= 0) {
        m_gameScale = timeScale(timeLeft);

        //
        //  Spend less if the increment is small
        //

        if (clock > 250.0 * m_increment)
            m_gameScale = std::min(m_gameScale, ceiling ? ceiling / 100.0 : 1.0);
    }

    //
    //  The share of a move grows with the ply, and with a ceiling also with the clock up to a minute
    //

    const double logClock = std::log10(std::clamp(clock, 1.0, ceiling ? 60000.0 : 1e9) / 1000);
    const double growth   = std::min(0.0038279 + 0.00041055 * logClock, 0.004905);
    const double share    = std::min(0.010744 + std::pow(ply + 6.88818, 0.46338) * growth, 0.2745 * clock / timeLeft);
    const double room     = std::min(std::max(3.3744 + 3.0608 * logClock, 3.1441) + ply / 12.352, 7.532);
    const double soft     = std::max(1.0, std::min(share * std::max(m_gameScale, 0.1) * timeLeft, 0.65 * clock));

    m_dynamic   = true;
    m_softLimit = static_cast<U32>(soft + 0.5);
    m_hardLimit = static_cast<U32>(std::max(soft, std::min(0.7307 * clock - 6, room * soft)) + 0.5);
}

void Time::setCyclicLimits(int ply) {

    //
    //  Share out the clock and the increments of up to 47 moves to go, less the overhead of each
    //

    const double clock    = m_remainingTime;
    const int    moves    = std::min<U32>(m_moves, 47);
    const double timeLeft = std::max(1.0, clock + m_increment * (moves - 1.0) - m_overhead * (moves + 2));

    //
    //  The share of a move grows with the ply, and with the clock up to a minute
    //

    const double logClock = std::log10(std::clamp(clock, 1.0, 60000.0) / 1000);
    const double growth   = 0.0038279 + 0.00041055 * logClock;
    const double part     = 0.010744 + std::pow(ply + 6.88818, 0.46338) * growth;

    //
    //  At least an equal part of the moves to go, scaled as for 47 moves with as much time each
    //

    const double share = std::max(part, 1.0 / moves);
    const double scale = timeScale(timeLeft * 47 / moves);
    const double soft  = std::max(1.0, std::min(share * std::max(scale, 0.1) * timeLeft, 0.65 * clock));

    //
    //  Leave a part of the clock for each of the other moves to go
    //

    const double hard = 7.532 * soft * (clock / (clock + 6.532 * soft));

    m_dynamic   = true;
    m_softLimit = static_cast<U32>(soft + 0.5);
    m_hardLimit = static_cast<U32>(std::max(soft, std::min(0.7307 * clock - 6, hard)) + 0.5);
}

void Time::adjust(EVAL score, int depth)
{
    if (m_dynamic)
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

bool Time::isDynamic() {
    return m_dynamic && getTimeMode() == TimeControl::TimeLimit;
}

bool Time::isOver(U32 elapsed, U64 softLimit) {
    return getTimeMode() == TimeControl::TimeLimit && (elapsed >= softLimit || (m_dynamic && elapsed >= m_hardLimit));
}

void Time::setPonderMode(bool ponder)
{
    m_infinite  = ponder;
    m_depth     = 0;
    m_nodes     = 0;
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

    m_changes   = m_changes * 417 / 1024 + bestMoveChanges;
    m_reduction = std::clamp(0.20141 + 0.082815 * stability, 0.592, 1.446);

    //
    //  More time when the score falls or the best move changes, less when the best move is old or took nearly all nodes
    //

    const double falling     = std::clamp(0.2836 + 0.02174 * (m_prevAverage - score) + 0.01587 * (m_scores[m_iterations % 4] - score), 0.586, 2.072);
    const double instability = 1.145 + 2.357 * m_changes;
    const double reduction   = (1.184 + m_prevReduction) / (2.294 * m_reduction);
    const double effort      = std::min(1.51098 - 0.00082309 * bestMoveShare, 0.868);

    m_average                    = (m_average * 426 + score * 598) / 1024;
    m_scores[m_iterations++ % 4] = score;

    return falling * instability * reduction * effort;
}
