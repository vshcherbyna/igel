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

#include "history.h"
#include "search.h"

#include <algorithm>

/*static */constexpr int History::s_historyMultiplier;
/*static */constexpr int History::s_historyDivisor;

/*static */U64 History::enemyAttacks(const Position & position)
{
    U64 pieces         = position.BitsAll(position.Side() ^ 1);
    const U64 occupied = position.BitsAll();
    U64 threats        = 0;

    while (pieces) {
        const FLD from = PopLSB(pieces);
        threats |= Attacks(from, occupied, position[from]);
    }

    return threats;
}

/*static */void History::updateStaticHistory(Search * pSearch, int ply)
{
    if (ply <= 0)
        return;

    const Move previous = pSearch->m_moveStack[ply - 1];
    auto * entry = pSearch->m_quietHistoryStack[ply - 1];
    const EVAL before = pSearch->m_rawEvalStack[ply - 1];
    const EVAL after = pSearch->m_rawEvalStack[ply];

    if (!previous || previous.Captured() || previous.Promotion() || !entry || !isValidEval(before) || !isValidEval(after))
        return;

    //
    // Use uncorrected evaluations so correction history does not train itself
    //

    const int bonus = std::clamp((2 * Evaluator::Tempo - before - after) * 18 / 64, -34, 34);
    *entry = static_cast<int16_t>(*entry + s_historyMultiplier * bonus - *entry * std::abs(bonus) / s_historyDivisor);
}

/*static */void History::updatePriorQuiet(Search * pSearch, int ply, int depth, int bonusScale)
{
    assert(ply >= 1 && ply < MAX_PLY);

    //
    //  Bonus goes where the quiet move's own history lives
    //

    const int  bonus = std::min(historyBonus(depth) * bonusScale / 256, 425);
    const Move prior = pSearch->m_moveStack[ply - 1];
    const auto piece = pSearch->m_pieceStack[ply - 1];
    const auto to    = prior.To();

    auto reward = [bonus](auto & entry) {
        const int value = entry; // read once, another thread may write it meanwhile
        entry = static_cast<int16_t>(value + s_historyMultiplier * bonus - value * bonus / s_historyDivisor);
    };

    if (auto * entry = pSearch->m_quietHistoryStack[ply - 1])
        reward(*entry);

    if (ply >= 2 && pSearch->m_moveStack[ply - 2])
        reward(pSearch->m_followTable[0][pSearch->m_pieceStack[ply - 2]][pSearch->m_moveStack[ply - 2].To()][piece][to]);

    if (ply >= 3 && pSearch->m_moveStack[ply - 3])
        reward(pSearch->m_followTable[1][pSearch->m_pieceStack[ply - 3]][pSearch->m_moveStack[ply - 3].To()][piece][to]);

    if (isValidEval(pSearch->m_evalStack[ply - 1])) { // the parent was not in check
        if (const auto follow4 = followRow(pSearch, ply - 1, 4))
            reward(follow4[piece][to]);

        if (const auto follow6 = followRow(pSearch, ply - 1, 6))
            reward(follow6[piece][to]);
    }

    if (GetPieceType(piece) != PAWN)
        reward(pSearch->m_pawnHistory[pSearch->pawnHistoryIndex(pSearch->m_position.pawnHash())][piece][to]);
}

/*static */int History::historyBonus(int depth) {
    return std::min(74 * depth * depth / 64 + 12, 425);
}

/*static */int History::historyMalus(int depth) {
    return std::min(54 * depth * depth / 64 + 9, 411);
}

/*static */void History::updateHistory(Search * pSearch, const MoveList & quetMoves, int ply, int depth, U64 threats, const LegalQuietMask & legalQuiets)
{
    assert(ply < MAX_PLY);

    if (ply < 2 || !quetMoves.Size())
        return;

    auto counterMove = pSearch->m_moveStack[ply - 1];
    auto counterPiece = pSearch->m_pieceStack[ply - 1];
    auto counterTo = counterMove.To();

    auto followMove = pSearch->m_moveStack[ply - 2];
    auto followPiece = pSearch->m_pieceStack[ply - 2];
    auto followTo = followMove.To();

    //
    //  Own moves four and six plies back share the follow plane, outside check
    //

    const auto inCheck = pSearch->m_position.InCheck();
    const auto follow4 = inCheck ? nullptr : followRow(pSearch, ply, 4);
    const auto follow6 = inCheck ? nullptr : followRow(pSearch, ply, 6);

    auto colour = pSearch->m_position.Side();
    auto & pawnHistory = pSearch->m_pawnHistory[pSearch->pawnHistoryIndex(pSearch->m_position.pawnHash())];

    auto s = quetMoves.Size();
    auto best = quetMoves[s - 1].m_mv;

    const int bonus = historyBonus(depth);
    const int malus = historyMalus(depth);

    for (size_t i = 0; i < s; ++i) {
        Move mv = quetMoves[i].m_mv;
        auto delta = (mv == best) ? bonus : -malus;
        auto from = mv.From();
        auto piece = mv.Piece();
        auto to = mv.To();
        const int context = threatIndex(mv, threats);
        int entry = pSearch->m_history[colour][from][to][context];
        entry += s_historyMultiplier * delta - entry * abs(delta) / s_historyDivisor;
        pSearch->m_history[colour][from][to][context] = static_cast<int16_t>(entry);

        if (legalQuiets.test(i)) {

            //
            //  a cutoff says far more about the move that cut than about the quiets tried before it
            //

            auto pawnDelta = delta;
            if (pawnDelta < 0)
                pawnDelta = pawnDelta * 239 / 1024;

            auto & pawnEntry = pawnHistory[piece][to];
            const int pawnValue = pawnEntry; // read once, another thread may write it meanwhile
            pawnEntry = static_cast<int16_t>(pawnValue + s_historyMultiplier * pawnDelta - pawnValue * std::abs(pawnDelta) / s_historyDivisor);
        }

        if (counterMove) {
            int centry = pSearch->m_followTable[0][counterPiece][counterTo][piece][to];
            centry += s_historyMultiplier * delta - centry * abs(delta) / s_historyDivisor;
            pSearch->m_followTable[0][counterPiece][counterTo][piece][to] = static_cast<int16_t>(centry);
        }

        if (followMove) {
            int fentry = pSearch->m_followTable[1][followPiece][followTo][mv.Piece()][to];
            fentry += s_historyMultiplier * delta - fentry * abs(delta) / s_historyDivisor;
            pSearch->m_followTable[1][followPiece][followTo][piece][to] = static_cast<int16_t>(fentry);
        }

        if (!legalQuiets.test(i))
            continue;

        if (follow4) {
            auto f4entry = follow4[piece][to];
            f4entry += s_historyMultiplier * delta - f4entry * abs(delta) / s_historyDivisor;
            follow4[piece][to] = static_cast<int16_t>(f4entry);
        }

        if (follow6) {
            auto f6entry = follow6[piece][to];
            f6entry += s_historyMultiplier * delta - f6entry * abs(delta) / s_historyDivisor;
            follow6[piece][to] = static_cast<int16_t>(f6entry);
        }
    }
}

/*static */void History::updateCaptureHistory(Search * pSearch, const Move * noisyMoves, size_t noisyTried, Move best, int depth)
{
    auto update = [](int16_t & entry, int delta) {
        entry = static_cast<int16_t>(entry + s_historyMultiplier * delta - entry * abs(delta) / s_historyDivisor);
    };

    const int bonus = historyBonus(depth);
    const int malus = historyMalus(depth);

    for (size_t i = 0; i < noisyTried; ++i) {
        Move mv = noisyMoves[i];
        if (mv != best)
            update(pSearch->m_captureHistory[mv.Piece()][mv.To()][mv.Captured()], -malus);
    }

    //
    //  only the first moves tried fit the list, so the one that cut is rewarded on its own
    //

    if (best)
        update(pSearch->m_captureHistory[best.Piece()][best.To()][best.Captured()], bonus);
}

/*static */void History::setKillerMove(Search * pSearch, Move mv, int ply)
{
    if (ply >= 1 && pSearch->m_moveStack[ply - 1])
        pSearch->m_counterTable[pSearch->m_pieceStack[ply - 1]][pSearch->m_moveStack[ply - 1].To()] = mv;

    if (pSearch->m_killerMoves[ply][0] != mv) {
        auto tmp = pSearch->m_killerMoves[ply][0];
        pSearch->m_killerMoves[ply][0] = mv;
        pSearch->m_killerMoves[ply][1] = tmp;
    }
}

/*static */void History::fetchHistory(Search * pSearch, Move mv, int ply, HistoryHeuristics & hh, U64 threats)
{
    assert(ply < MAX_PLY);

    auto from = mv.From();
    auto piece = mv.Piece();
    auto to = mv.To();

    auto colour = pSearch->m_position.Side();
    hh.history = pSearch->m_history[colour][from][to][threatIndex(mv, threats)];

    if (ply < 1)
        return;

    auto counterMove = pSearch->m_moveStack[ply - 1];
    auto counterPiece = pSearch->m_pieceStack[ply - 1];
    auto counterTo = counterMove.To();

    if (counterMove)
        hh.cmhistory = pSearch->m_followTable[0][counterPiece][counterTo][piece][to];

    if (ply > 1) {
        auto followMove = pSearch->m_moveStack[ply - 2];
        auto followPiece = pSearch->m_pieceStack[ply - 2];
        auto followTo = followMove.To();

        if (followMove)
            hh.fmhistory = pSearch->m_followTable[1][followPiece][followTo][mv.Piece()][to];
    }
}

/*static */History::FollowRow History::followRow(Search * pSearch, int ply, int back)
{
    if (ply < back || !pSearch->m_moveStack[ply - back])
        return nullptr;

    return pSearch->m_followTable[1][pSearch->m_pieceStack[ply - back]][pSearch->m_moveStack[ply - back].To()];
}
