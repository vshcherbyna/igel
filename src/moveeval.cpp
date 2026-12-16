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

#include "moveeval.h"
#include "nnue.h"
#include "history.h"

#include <algorithm>
#include <cstddef>


/*static*/ bool MoveEval::isSpecialMove(const Move & mv, Search * pSearch)
{
    PIECE piece = mv.Piece();

    //
    // non pawn moves are no special
    //

    if (!(piece == PB || piece == PW))
        return false;

    //
    //  check pawn move rank, and if it is 5th or 6th treat it as a special move
    //

    int row = Row(mv.To());
    auto passerPush = piece == PB ? (row == 5 || row == 6) : (row == 1 || row == 2);

    return passerPush;
}

/*static */void MoveEval::sortMoves(Search * pSearch, MoveList & mvlist, Move hashMove, int ply)
{
    U64 threats = 0;

    for (size_t i = 0; i < mvlist.Size(); ++i)
        if (!isTacticalMove(mvlist[i].m_mv)) {
            threats = History::enemyAttacks(pSearch->m_position);
            break;
        }
    sortMoves(pSearch, mvlist, hashMove, ply, threats);
}

/*static */void MoveEval::sortMoves(Search * pSearch, MoveList & mvlist, Move hashMove, int ply, U64 threats)
{
    auto counterMove = ply >= 1 ? pSearch->m_moveStack[ply - 1] : Move{};
    auto counterPiece = ply >= 1 ? pSearch->m_pieceStack[ply - 1] : 0;
    auto counterTo = ply >= 1 ? counterMove.To() : 0;

    auto followMove = ply >= 2 ? pSearch->m_moveStack[ply - 2] : Move{};
    auto followPiece = ply >= 2 ? pSearch->m_pieceStack[ply - 2] : 0;
    auto followTo = ply >= 2 ? followMove.To() : 0;

    //
    //  Own moves four and six plies back share the follow plane, outside check
    //

    const auto inCheck = pSearch->m_position.InCheck();
    const auto follow4 = threats && !inCheck ? History::followRow(pSearch, ply, 4) : nullptr; // no threats means no quiets to score
    const auto follow6 = threats && !inCheck ? History::followRow(pSearch, ply, 6) : nullptr;

    auto mvSize = mvlist.Size();
    const auto killer0 = pSearch->m_killerMoves[ply][0];
    const auto killer1 = pSearch->m_killerMoves[ply][1];
    const auto side = pSearch->m_position.Side();
    const auto & pawnHistory = pSearch->m_pawnHistory[pSearch->pawnHistoryIndex(pSearch->m_position.pawnHash())];
    const auto & pos = pSearch->m_position;

    //
    //  Squares from which each piece type checks the enemy king
    //

    const FLD king      = pos.King(side ^ 1);
    const U64 diagonals = threats ? BishopAttacks(king, pos.BitsAll()) : 0; // no threats means no quiets to score
    const U64 lines     = threats ? RookAttacks(king, pos.BitsAll())   : 0;
    const U64 checks[]  = { 0, BB_PAWN_ATTACKS[king][side ^ 1], BB_KNIGHT_ATTACKS[king], diagonals, lines, diagonals | lines, 0 };

    for (size_t j = 0; j < mvSize; ++j) {
        Move mv = mvlist[j].m_mv;
        if (mv == hashMove) {
            mvlist[j].m_score = s_SortHash;
            mvlist.Swap(j, 0);
        }
        else if (mv.Captured() || mv.Promotion()) {
            EVAL s_piece = SORT_VALUE[mv.Piece()];
            EVAL s_captured = SORT_VALUE[mv.Captured()];
            EVAL s_promotion = SORT_VALUE[mv.Promotion()];

            mvlist[j].m_score = s_SortCapture + 10 * (s_captured + s_promotion) - s_piece + pSearch->m_captureHistory[mv.Piece()][mv.To()][mv.Captured()] * 65 / 256;

            if (mv.Captured() && !mv.Promotion()) { // add SEE score for captures if it's negative (losing captures)
                auto see = MoveEval::SEE(pSearch, mv);
                if (see < 0)
                    mvlist[j].m_score = s_SortBadCapture + see; // penalize bad captures, but still keep them above non-captures
            }
        }
        else if (mv == killer0 || mv == killer1)
            mvlist[j].m_score = s_SortKiller;
        else if (counterMove && mv == pSearch->m_counterTable[counterPiece][counterTo])
            mvlist[j].m_score = s_SortCounter;
        else {
            mvlist[j].m_score = pSearch->m_history[side][mv.From()][mv.To()][History::threatIndex(mv, threats)] + pawnHistory[mv.Piece()][mv.To()] * 932 / 1024;

            if (counterMove)
                mvlist[j].m_score += pSearch->m_followTable[0][counterPiece][counterTo][mv.Piece()][mv.To()] * 987 / 1024;

            if (followMove)
                mvlist[j].m_score += pSearch->m_followTable[1][followPiece][followTo][mv.Piece()][mv.To()] * 1032 / 1024;

            if (follow4)
                mvlist[j].m_score += follow4[mv.Piece()][mv.To()];

            if (follow6)
                mvlist[j].m_score += follow6[mv.Piece()][mv.To()] / 2;

            if ((checks[mv.Piece() / 2] & BB_SINGLE[mv.To()]) && MoveEval::SEE(pSearch, mv) >= -36)
                mvlist[j].m_score += 16384; // a check that loses no material
        }
    }
}

static inline size_t firstBestIndex(const MoveList & mvlist, size_t i)
{
    const size_t size = mvlist.Size();

#if defined(USE_AVX512) || defined(USE_AVX2)
    static_assert(sizeof(SMove) == 8 && offsetof(SMove, m_score) == 4);
    const SMove * data = &mvlist[0];
#endif

#if defined(USE_AVX512)
    const __m512i step = _mm512_set1_epi64(8);
    __m512i best = _mm512_set1_epi64(INT64_MIN);
    __m512i inv  = _mm512_sub_epi64(_mm512_set1_epi64(0xFFFFFFFFll - std::int64_t(i)), _mm512_setr_epi64(0, 1, 2, 3, 4, 5, 6, 7));

    for (size_t j = i; j < size; j += 8) {
        const __mmask8 valid = size - j >= 8 ? __mmask8(0xFF) : __mmask8((1u << (size - j)) - 1);
        const __m512i  v     = _mm512_maskz_loadu_epi64(valid, data + j);
        const __m512i  key   = _mm512_mask_blend_epi32(0x5555, v, inv);
        best = _mm512_mask_max_epi64(best, valid, best, key);
        inv  = _mm512_sub_epi64(inv, step);
    }

    return size_t(0xFFFFFFFFull - U32(_mm512_reduce_max_epi64(best)));
#elif defined(USE_AVX2)
    const __m256i lanes = _mm256_setr_epi64x(0, 1, 2, 3);
    const __m256i step  = _mm256_set1_epi64x(4);
    __m256i best = _mm256_set1_epi64x(INT64_MIN);
    __m256i inv  = _mm256_sub_epi64(_mm256_set1_epi64x(0xFFFFFFFFll - std::int64_t(i)), lanes);

    for (size_t j = i; j < size; j += 4) {
        const __m256i valid = _mm256_cmpgt_epi64(_mm256_set1_epi64x(std::int64_t(size - j)), lanes);
        const __m256i v     = _mm256_maskload_epi64(reinterpret_cast<const long long*>(data + j), valid);
        const __m256i key   = _mm256_blend_epi32(v, inv, 0x55);
        const __m256i gt    = _mm256_and_si256(valid, _mm256_cmpgt_epi64(key, best));
        best = _mm256_blendv_epi8(best, key, gt);
        inv  = _mm256_sub_epi64(inv, step);
    }

    alignas(32) std::int64_t lane[4];
    _mm256_store_si256(reinterpret_cast<__m256i*>(lane), best);

    return size_t(0xFFFFFFFFull - U32(std::max(std::max(lane[0], lane[1]), std::max(lane[2], lane[3]))));
#else
    size_t best_idx = i;
    int best_score = mvlist[i].m_score;

    // branchless selection: avoid branch misprediction in the hot inner loop
    for (size_t j = i + 1; j < size; ++j) {
        int score_j = mvlist[j].m_score;
        bool better = score_j > best_score;
        best_idx   = better ? j         : best_idx;
        best_score = better ? score_j   : best_score;
    }

    return best_idx;
#endif
}

/*static */Move MoveEval::getNextBest(MoveList & mvlist, size_t i)
{
    if (i == 0 && mvlist[0].m_score == s_SortHash)
        return mvlist[0].m_mv;

    const size_t best_idx = firstBestIndex(mvlist, i);

    // if we found a better move, do a single swap
    if (best_idx != i)
        std::swap(mvlist[i], mvlist[best_idx]);

    return mvlist[i].m_mv;
}


static bool isPinnedRecapture(const Position & pos, FLD from, FLD to, COLOR side, U64 occupied) {
    const FLD king = pos.King(side);
    const U64 ray  = BB_RAY[king][from];

    if (!ray || (ray & BB_SINGLE[to]) || !(occupied & BB_SINGLE[king]))
        return false;

    const COLOR opponent = side ^ 1;
    const auto slider    = (BB_BISHOP_ATTACKS[king] & BB_SINGLE[from]) ? BISHOP : ROOK;
    U64 pinners          = ray & occupied & (pos.Bits(slider | opponent) | pos.Bits(QUEEN | opponent));

    while (pinners) {
        const FLD sniper = PopLSB(pinners);
        if ((BB_BETWEEN[king][sniper] & occupied) == BB_SINGLE[from])
            return true;
    }

    return false;
}

/*static */EVAL MoveEval::SEE_Exchange(Search * pSearch, FLD to, COLOR side, EVAL currScore, EVAL target, U64 occ)
{
    U64 att = pSearch->m_position.GetAttacks(to, side, occ) & occ;

    if (att == 0)
        return currScore;

    FLD from = NF;
    PIECE piece;
    EVAL newTarget = SORT_VALUE[KW] + 1;

    while (att) {
        FLD f = PopLSB(att);
        piece = pSearch->m_position[f];
        if (SORT_VALUE[piece] < newTarget) {
            if (target != SORT_VALUE[KW] && isPinnedRecapture(pSearch->m_position, f, to, side, occ))
                continue; // a pinned piece cannot recapture, but it still guards the square against a king
            from = f;
            newTarget = SORT_VALUE[piece];
        }
    }

    if (from == NF)
        return currScore;

    occ ^= BB_SINGLE[from];
    EVAL score = -SEE_Exchange(pSearch, to, side ^ 1, -(currScore + target), newTarget, occ);
    return (score > currScore) ? score : currScore;
}

static EVAL SEE_DoublePush(Search * pSearch, FLD from, FLD to, COLOR side, U64 occ) {
    const Position & pos = pSearch->m_position;
    const FLD ep         = (from + to) / 2;
    const U64 king       = pos.Bits(KING | side);
    EVAL score           = -MoveEval::SEE_Exchange(pSearch, to, side ^ 1, 0, VAL_P, occ);
    U64 takers           = BB_PAWN_ATTACKS[ep][side] & pos.Bits(PAWN | (side ^ 1));

    while (takers) {
        const U64 after = occ ^ BB_SINGLE[PopLSB(takers)] ^ BB_SINGLE[ep];

        if (pos.GetAttacks(pos.King(side ^ 1), side, after) & after) // a pawn may not take if that leaves its king in check
            continue;

        if ((BB_KING_ATTACKS[ep] & king) && !(pos.GetAttacks(ep, side ^ 1, after ^ king) & after)) // the king takes back safely
            continue;

        score = std::min(score, MoveEval::SEE_Exchange(pSearch, ep, side, -VAL_P, VAL_P, after));
    }

    return score;
}

/*static */EVAL MoveEval::SEE(Search * pSearch, const Move & mv)
{
    FLD from = mv.From();
    FLD to = mv.To();
    PIECE piece = mv.Piece();
    PIECE captured = mv.Captured();
    PIECE promotion = mv.Promotion();
    COLOR side = GetColor(piece);

    EVAL score0 = SORT_VALUE[captured];
    if (promotion)
    {
        score0 += SORT_VALUE[promotion] - SORT_VALUE[PW];
        piece = promotion;
    }

    U64 occ = pSearch->m_position.BitsAll() ^ BB_SINGLE[from];

    //
    //  A double push can also be taken en passant
    //

    if ((from ^ to) == 16 && GetPieceType(piece) == PAWN)
        return SEE_DoublePush(pSearch, from, to, side, occ);

    EVAL score = -SEE_Exchange(pSearch, to, side ^ 1, -score0, SORT_VALUE[piece], occ);

    return score;
}
