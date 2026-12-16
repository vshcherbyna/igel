/*
*  Igel - a UCI chess playing engine derived from GreKo 2018.01
*
*  Copyright (C) 2019-2023 Volodymyr Shcherbyna <volodymyr@shcherbyna.com>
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

#ifndef HISTORY_H
#define HISTORY_H

#include "history.h"
#include "moves.h"
#include <bitset>

class Search;

class History
{
    History() = delete;
    ~History() = delete;

public:
    using LegalQuietMask = std::bitset<256>; // indices in the quiet MoveList
    using FollowRow      = int16_t (*)[64];  // follow plane entries [piece][to] after one earlier move
    struct HistoryHeuristics
    {
        HistoryHeuristics() : history{ 0 }, cmhistory{0}, fmhistory{0} {}
        int history;
        int cmhistory;
        int fmhistory;
    };

public:
    HOT_FUNCTION static U64 enemyAttacks(const Position & position);
    static int threatIndex(Move mv, U64 threats) {
        return 2 * bool(threats & BB_SINGLE[mv.From()]) + bool(threats & BB_SINGLE[mv.To()]);
    }
    static void updateStaticHistory(Search * pSearch, int ply);
    static void updatePriorQuiet(Search * pSearch, int ply, int depth, int bonusScale);
    HOT_FUNCTION static void updateHistory(Search * pSearch, const MoveList & quetMoves, int ply, int depth, U64 threats, const LegalQuietMask & legalQuiets);
    HOT_FUNCTION static void updateCaptureHistory(Search * pSearch, const Move * noisyMoves, size_t noisyTried, Move best, int depth);
    static void setKillerMove(Search * pSearch, Move mv, int ply);
    HOT_FUNCTION static void fetchHistory(Search * pSearch, Move mv, int ply, HistoryHeuristics & hh, U64 threats);
    static FollowRow followRow(Search * pSearch, int ply, int back);

private:
    static int historyBonus(int depth);
    static int historyMalus(int depth);

    static constexpr int s_historyMultiplier = 32;
    static constexpr int s_historyDivisor = 512;
};

#endif // HISTORY_H
