/*
*  Igel - a UCI chess playing engine derived from GreKo 2018.01
*
*  Copyright (C) 2002-2018 Vladimir Medvedev <vrm@bk.ru> (GreKo author)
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

#include "nnue.h"
#include "moves.h"
#include "notation.h"
#include "numa.h"
#include "search.h"
#include "utils.h"
#if defined (SYZYGY_SUPPORT)
#include "fathom/tbprobe.h"
#endif
#include "history.h"
#include "moveeval.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <new>
#include <utility>

/*static */constexpr int Search::m_lmpDepth;
/*static */constexpr int Search::m_lmpPruningTable[2][9];

static int extraBits(unsigned int threads) {
    int bits = 0;

    while ((2u << bits) <= threads)
        ++bits;

    return bits;
}

HistoryGroup::HistoryGroup(unsigned int threads) :
    correctionBits(s_correctionBits + extraBits(threads)),
    pawnHistoryBits(s_pawnHistoryBits + extraBits(threads)),
    correction(new SharedI16[std::size_t(8) << correctionBits]),
    continuationCorrection(new SharedI16[14][64][14][64]),
    pawnHistory(new SharedI16[std::size_t(1) << pawnHistoryBits][14][64])
{
}

void HistoryGroup::clearHistory() {
    for (std::size_t i = 0; i < (std::size_t(8) << correctionBits); ++i)
        correction[i] = 0;

    for (int i = 0; i < 14; ++i)
        for (auto & to : continuationCorrection[i])
            for (auto & piece : to)
                for (auto & entry : piece)
                    entry = 0;

    for (std::size_t i = 0; i < (std::size_t(1) << pawnHistoryBits); ++i)
        for (auto & piece : pawnHistory[i])
            for (auto & entry : piece)
                entry = 0;
}

void Search::useHistoryGroup(HistoryGroup & group) {
    const std::size_t entries = std::size_t(1) << group.correctionBits;

    m_pawnCorrection         = group.correction.get();
    m_minorCorrection        = m_pawnCorrection + 2 * entries;
    m_nonPawnCorrection      = m_pawnCorrection + 4 * entries;
    m_continuationCorrection = group.continuationCorrection.get();
    m_correctionShift        = 64 - group.correctionBits;
    m_pawnHistory            = group.pawnHistory.get();
    m_pawnHistoryShift       = 64 - group.pawnHistoryBits;
}

Search::Search() : Search(true)
{
}

Search::Search(bool ownHistories) :
    m_nodes(0),
    m_tbHits(0),
    m_limitCheck(1023),
    m_t0(0),
    m_flags(0),
    m_depth(0),
    m_syzygyDepth(0),
    m_selDepth(0),
    m_principalSearcher(false),
    m_thc(0),
    m_threads(nullptr),
    m_threadParams(nullptr),
    m_lazyDepth(0),
    m_smpThreadExit(false),
    m_stopRequested(false),
    m_lazyPonder(false),
    m_terminateSmp(false),
    m_level(DEFAULT_LEVEL),
    m_hitTime(0),
    m_ponderHit(false),
    m_score(-CHECKMATE_SCORE),
    m_pvScore(DRAW_SCORE),
    m_pvType(HASH_EXACT),
    m_pvDepth(0),
    m_pvSelDepth(0),
    m_best(0),
    m_ponder(0)
{
    m_evaluator.reset(new Evaluator);

    if (ownHistories) {
        m_historyGroups.emplace_back(new HistoryGroup(1));
        useHistoryGroup(*m_historyGroups[0]);
    }

    memset(m_captureHistory, 0, sizeof(m_captureHistory));
    initLmrTable();
}

void Search::initLmrTable() {
    if (m_lmrTableBase == s_lmrBase && m_lmrTableDivisor == s_lmrDivisor)
        return;

    m_lmrTableBase    = s_lmrBase;
    m_lmrTableDivisor = s_lmrDivisor;
    memset(&m_logLMRTable, 0, sizeof(m_logLMRTable));

    for (int depth = 1; depth < 64; ++depth)
        for (int moves = 1; moves < 64; ++moves)
            m_logLMRTable[depth][moves] = static_cast<int>(m_lmrScale * (s_lmrBase / 1000.0 + log(depth) * log(moves) / (s_lmrDivisor / 100.0)));

    for (unsigned int i = 0; i < m_thc; ++i)
        m_threadParams[i].initLmrTable();
}

int Search::correctionValue(int ply) const {

    const auto side = m_position.Side();

    const int pawn         = pawnCorrection(side);
    const int minor        = minorCorrection(side);
    const int whiteNonPawn = nonPawnCorrection(side, WHITE);
    const int blackNonPawn = nonPawnCorrection(side, BLACK);

    int continuation = s_noPrevMoveBias;

    if (ply > 0 && m_moveStack[ply - 1]) {
        const Move previous = m_moveStack[ply - 1];
        const PIECE previousPiece = previous.Promotion() ? previous.Promotion() : previous.Piece();
        continuation = 0;

        if (ply >= 2 && m_moveStack[ply - 2]) {
            const Move context = m_moveStack[ply - 2];
            const PIECE contextPiece = context.Promotion() ? context.Promotion() : context.Piece();
            continuation += s_cont2Weight * m_continuationCorrection[contextPiece][context.To()][previousPiece][previous.To()];
        }

        if (ply >= 4 && m_moveStack[ply - 4]) {
            const Move context = m_moveStack[ply - 4];
            const PIECE contextPiece = context.Promotion() ? context.Promotion() : context.Piece();
            continuation += s_cont4Weight * m_continuationCorrection[contextPiece][context.To()][previousPiece][previous.To()];
        }
    }

    return s_pawnWeight * pawn + s_minorWeight * minor
         + s_nonPawnWhiteWeight * whiteNonPawn + s_nonPawnBlackWeight * blackNonPawn
         + continuation;
}

EVAL Search::correctedStaticEval(EVAL eval, int ply) const {
    return Evaluator::bound(eval + correctionValue(ply) / s_correctionGrain);
}

void Search::updateCorrectionHistory(int ply, int bonus)
{
    const auto side = m_position.Side();

    auto update = [](SharedI16 & entry, int adjustment) {
        adjustment = std::max(-m_correctionHistoryLimit, std::min(adjustment, m_correctionHistoryLimit));
        const int value = entry; // read once, another thread may write it meanwhile
        entry = static_cast<I16>(value + adjustment - value * std::abs(adjustment) / m_correctionHistoryLimit);
    };

    update(pawnCorrection(side), bonus);
    update(minorCorrection(side), bonus * 145 / 128);
    update(nonPawnCorrection(side, WHITE), bonus * 200 / 128);
    update(nonPawnCorrection(side, BLACK), bonus * 184 / 128);

    if (ply == 0 || !m_moveStack[ply - 1])
        return;

    const Move previous = m_moveStack[ply - 1];
    const PIECE previousPiece = previous.Promotion() ? previous.Promotion() : previous.Piece();

    if (ply >= 2 && m_moveStack[ply - 2]) {
        const Move context = m_moveStack[ply - 2];
        const PIECE contextPiece = context.Promotion() ? context.Promotion() : context.Piece();
        update(m_continuationCorrection[contextPiece][context.To()][previousPiece][previous.To()], bonus * 135 / 128);
    }

    if (ply >= 4 && m_moveStack[ply - 4]) {
        const Move context = m_moveStack[ply - 4];
        const PIECE contextPiece = context.Promotion() ? context.Promotion() : context.Piece();
        update(m_continuationCorrection[contextPiece][context.To()][previousPiece][previous.To()], bonus * 65 / 128);
    }
}

Search::~Search()
{
    releaseHelperThreads();
}

bool Search::checkLimits()
{
    if (m_flags & SEARCH_TERMINATED)
        return true;

    if (m_smpThreadExit) {
        m_flags |= TERMINATED_BY_LIMIT;
        return true;
    }

    if (m_time.getTimeMode() == Time::TimeControl::NodesLimit) {
        if (m_nodes >= m_time.getNodesLimit())
            m_flags |= TERMINATED_BY_LIMIT;

        return (m_flags & SEARCH_TERMINATED);
    }

    ++m_limitCheck;

    if (!(m_limitCheck &= 1023)) {

        takePonderHit();
        U32 dt = GetProcTime() - m_t0;
        if (m_flags & MODE_PLAY) {
            if (m_time.getTimeMode() == Time::TimeControl::TimeLimit && dt >= m_time.getHardLimit())
                m_flags |= TERMINATED_BY_LIMIT;
        }
    }

    return (m_flags & SEARCH_TERMINATED);
}

bool Search::isDraw()
{
    if (m_position.isDrawByRepetition() || (m_position.Fifty() >= 100))
        return true;

    if (m_position.isInsufficientMaterial())
        return true;

    return false;
}

EVAL Search::abSearch(EVAL alpha, EVAL beta, int depth, int ply, bool isNull, bool rootNode, bool cutNode, Move skipMove/*= 0*/)
{
    //
    //   qsearch
    //

    if (depth <= 0 && m_level > MEDIUM_LEVEL)
        return qSearch(alpha, beta, ply, 0, isNull);

    //
    //  an excluded-move search asks a different question about the same position, so it gets its own key
    //

    const U64 skipKey = skipMove ? 0x9E3779B97F4A7C15ull * static_cast<U64>(static_cast<U32>(skipMove)) : 0;
    const U64 hash = m_position.Hash() ^ skipKey;
    TTable::instance().prefetchEntry(hash);

    ++m_nodes;
    m_pvSize[ply]  = 0;
    m_selDepth     = std::max(ply, m_selDepth);

    if (!rootNode) {

        if (checkLimits())
            return DRAW_SCORE;

        if ((ply > MAX_PLY - 2) || isDraw())
            return ((ply > MAX_PLY - 2) && !m_position.InCheck()) ? m_evaluator->evaluate(m_position) : DRAW_SCORE;

        //
        // mate distance pruning
        //

        auto rAlpha = alpha > -CHECKMATE_SCORE + ply ? alpha : -CHECKMATE_SCORE + ply;
        auto rBeta = beta < CHECKMATE_SCORE - ply - 1 ? beta : CHECKMATE_SCORE - ply - 1;

        if (rAlpha >= rBeta)
            return rAlpha;
    }

    //
    //   probe hash
    //

    Move hashMove{};
    TEntry hEntry{};

    EVAL ttScore = 0;
    auto onPV    = (beta - alpha > 1);
    auto ttHit   = ProbeHash(hEntry, hash);

    if (ttHit) {
        ttScore = scoreFromTT(hEntry.score, ply);

        //
        //  a stored score is only usable if it is one: an eval-only entry carries NO_SCORE,
        //  and a read racing another thread's write can pair this bound with a stale value
        //

        if (isValidScore(ttScore) && hEntry.depth >= depth && (depth == 0 || !onPV)) {
            if (!onPV && (m_position.Fifty() < 90) && (hEntry.type == HASH_EXACT
                || (hEntry.type == HASH_BETA && ttScore >= beta)
                || (hEntry.type == HASH_ALPHA && ttScore <= alpha)))
                return ttScore;
        }

        hashMove = hEntry.move;
    }

    //
    //  a node keeps the pv flag of the entry it transposes into; an excluded-move search asks
    //  about the same node, so it inherits the flag rather than recomputing it
    //

    const auto ttPv = skipMove ? m_ttPvStack[ply] : (onPV || (ttHit && hEntry.pv));
    m_ttPvStack[ply] = ttPv;

    //
    //  tablebase probe
    //

#if defined (SYZYGY_SUPPORT)
    if (!rootNode && TB_LARGEST && depth >= 2 && !m_position.Fifty() && !m_position.Castlings()) {
        auto pieces = countBits(m_position.BitsAll());

        if ((pieces < TB_LARGEST) || (pieces == TB_LARGEST && depth >= m_syzygyDepth)) {
            EVAL score;
            U8 type;
            FLD ep = m_position.EP();

            //
            //  different board representation
            //

            if (ep == NF)
                ep = 0;
            else
                ep = abs(int(ep) - 63);

            auto probe = tb_probe_wdl(m_position.BitsAll(WHITE), m_position.BitsAll(BLACK),
                m_position.Bits(KW) | m_position.Bits(KB),
                m_position.Bits(QW) | m_position.Bits(QB),
                m_position.Bits(RW) | m_position.Bits(RB),
                m_position.Bits(BW) | m_position.Bits(BB),
                m_position.Bits(NW) | m_position.Bits(NB),
                m_position.Bits(PW) | m_position.Bits(PB),
                0,
                0,
                ep,
                m_position.Side() == WHITE);

            if (probe != TB_RESULT_FAILED) {
                m_tbHits++;
                switch (probe)
                {
                case TB_WIN:
                    score = TBBASE_SCORE - MAX_PLY - ply;
                    type = HASH_BETA;
                    break;
                case TB_LOSS:
                    score = -TBBASE_SCORE + MAX_PLY + ply;
                    type = HASH_ALPHA;
                    break;
                default:
                    score = 0;
                    type = HASH_EXACT;
                    break;
                }

                //
                //  store tbprobe result with a depth bonus instead of MAX_PLY: wdl ignores the halfmove clock, so the entry must stay refutable by deeper searches
                //

                if ((type == HASH_EXACT) || (type == HASH_ALPHA ? (score <= alpha) : (score >= beta))) {
                    TTable::instance().record(0, score, NO_SCORE, std::min(depth + 6, MAX_PLY - 1), ply, type, ttPv, hash);
                    return score;
                }
            }
        }
    }
#endif

    auto inCheck = m_position.InCheck();

    EVAL staticEval;
    EVAL rawEval = NO_SCORE;
    EVAL ttEval  = NO_SCORE;

    //
    //  The correction belongs to this position and this side, so it is applied once on the way out
    //

    if (inCheck)
        staticEval = rawEval = -CHECKMATE_SCORE + ply;
    else if (skipMove) {
        staticEval = m_evalStack[ply];                              // same position as the parent
        rawEval    = m_rawEvalStack[ply];
    }
    else {
        if (ttHit && isValidEval(hEntry.eval))
            rawEval = Evaluator::fromRaw(ttEval = hEntry.eval, m_position.Fifty());
        else if (isNull)
            rawEval = Evaluator::bound(-m_rawEvalStack[ply - 1] + 2 * Evaluator::Tempo);
        else {
            ttEval  = m_evaluator->evaluateRaw(m_position);
            rawEval = Evaluator::fromRaw(ttEval, m_position.Fifty());

            if (!ttHit || !isValidEval(hEntry.eval))
                TTable::instance().record(0, NO_SCORE, ttEval, DEPTH_UNSEARCHED, ply, HASH_NONE, ttPv, hash);
        }

        staticEval = correctedStaticEval(rawEval, ply);
    }

    EVAL bestScore   = staticEval;

    m_evalStack[ply]    = staticEval;
    m_rawEvalStack[ply] = rawEval;

    if (!rootNode && !skipMove && !inCheck && !isNull)
        History::updateStaticHistory(this, ply);

    if (ttHit && !inCheck && isValidScore(ttScore)) {
        if ((hEntry.type == HASH_BETA && ttScore > staticEval) ||
            (hEntry.type == HASH_ALPHA && ttScore < staticEval) ||
            (hEntry.type == HASH_EXACT))
            bestScore = ttScore;
    }

    auto improving = ply >= 2 && staticEval > m_evalStack[ply - 2];

    //
    //  apply prunning when we are not in check and not on PV
    //

    if (!inCheck && !onPV) {

        //
        //   razoring
        //

        if (depth <= s_razoringDepth && staticEval + s_razoringMargin < alpha)
            return qSearch(alpha, beta, ply, 0);

        //
        //  static null move pruning
        //

        if (depth <= s_staticNmpDepth && bestScore - std::max(s_staticNmpMargin * depth - s_staticNmpImproving * improving, 0) >= beta)
            return bestScore;

        //
        //   null move
        //

        if (!isNull && depth >= s_nmpMinDepth && ply >= m_nmpMinPly && bestScore >= beta && (!(ttHit && hEntry.type == HASH_BETA && isValidScore(ttScore)) || ttScore >= beta) && m_position.NonPawnMaterial()) {
            int R = (s_nmpBase + s_nmpDepthMul * depth) / 768 + std::min(int(s_nmpEvalMax), (bestScore - beta) / s_nmpEvalDivisor);

            const auto savedMove  = m_moveStack[ply];
            const auto savedPiece = m_pieceStack[ply];

            m_moveStack[ply]  = Move{};
            m_pieceStack[ply] = 0;

            m_position.MakeNullMove();
            TTable::instance().prefetchEntry(m_position.Hash());
            prefetchCorrection();
            EVAL nullScore = -abSearch(-beta, -beta + 1, depth - R, ply + 1, true, false, !cutNode);
            m_position.UnmakeNullMove();

            m_moveStack[ply]  = savedMove;
            m_pieceStack[ply] = savedPiece;

            if (nullScore >= beta) {
                if (m_nmpMinPly || depth < 16)
                    return isCheckMateScore(nullScore) ? beta : nullScore;

                m_nmpMinPly = ply + 3 * (depth - R) / 4;
                const EVAL verifiedScore = abSearch(beta - 1, beta, depth - R, ply, false, false, false, skipMove);
                m_nmpMinPly = 0;

                if (verifiedScore >= beta)
                    return isCheckMateScore(nullScore) ? beta : nullScore;
            }
        }

        //
        //  probcut
        //

        auto betaCut = beta + s_probcutMargin;

        if (depth >= std::max<int>(s_probcutDepth, s_probcutReduction + 1) && !(ttHit && hEntry.depth >= (depth - s_probcutReduction) && isValidScore(ttScore) && ttScore < betaCut)) {
            MoveList captureMoves;

            GenCapturesAndPromotions(m_position, captureMoves);
            MoveEval::sortMoves(this, captureMoves, hashMove, ply);

            auto captureMovesSize = captureMoves.Size();
            for (size_t i = 0; i < captureMovesSize; ++i) {
                const Move captureMove = MoveEval::getNextBest(captureMoves, i);

                if (skipMove == captureMove)
                    continue;

                if (MoveEval::SEE(this, captureMove) < betaCut - staticEval)
                    continue;

                TTable::instance().prefetchEntry(m_position.HashAfter(captureMove));

                if (m_position.MakeMove(captureMove)) {

                    const auto savedProbcutMove  = m_moveStack[ply];
                    const auto savedProbcutPiece = m_pieceStack[ply];

                    auto score = -qSearch(-betaCut, -betaCut + 1, ply, 0);

                    m_moveStack[ply]  = captureMove;
                    m_pieceStack[ply] = captureMove.Piece();

                    if (score >= betaCut)
                        score = -abSearch(-betaCut, -betaCut + 1, depth - s_probcutReduction, ply + 1, false, false, !cutNode);

                    m_position.UnmakeMove();

                    m_moveStack[ply]  = savedProbcutMove;
                    m_pieceStack[ply] = savedProbcutPiece;

                    //
                    //  the capture and its reduced search make a lower bound one ply deeper, worth keeping
                    //

                    if (score >= betaCut) {
                        TTable::instance().record(captureMove, score, ttEval, depth - s_probcutReduction + 1, ply, HASH_BETA, ttPv, hash);
                        return score;
                    }
                }
            }
        }
    }

    //
    //  IID
    //

    if (depth >= s_iirDepth && (onPV || cutNode) && (!hashMove || hEntry.depth + s_iirTtDepth < depth))
        --depth;

    auto legalMoves = 0;
    bestScore = -CHECKMATE_SCORE + ply;
    U8 type = HASH_ALPHA;
    Move bestMove = hashMove;

    const auto ttCapture = hashMove && hashMove.Captured();
    const int correctionReduction = inCheck ? 0 : std::min(m_lmrScale, std::abs(staticEval - rawEval) * s_lmrCorrScale / 256);

    auto & mvlist = ply == m_singularPly ? m_singularLists[ply] : m_lists[ply];

    if (inCheck)
        GenMovesInCheck(m_position, mvlist);
    else
        GenAllMoves(m_position, mvlist);

    const auto historyThreats = History::enemyAttacks(m_position);
    MoveEval::sortMoves(this, mvlist, hashMove, ply, historyThreats);

    auto mvSize = mvlist.Size();

    MoveList quietMoves;
    History::LegalQuietMask legalQuiets;
    Move noisyMoves[32];
    size_t noisyTried = 0;
    m_killerMoves[ply + 1][0] = m_killerMoves[ply + 1][1] = 0;
    auto quietsTried = 0;
    auto skipQuiets = false;

    for (size_t i = 0; i < mvSize; ++i) {

        Move mv = MoveEval::getNextBest(mvlist, i);

        if (mv == skipMove)
            continue;

        TTable::instance().prefetchEntry(m_position.HashAfter(mv));

        auto quietMove = !MoveEval::isTacticalMove(mv);
        History::HistoryHeuristics history{};

        const auto canExtendOnHistory = quietMove && !rootNode && bestScore > MATED_IN_MAX;

        if (!rootNode && bestScore > MATED_IN_MAX) {

            if (quietMove) {
                if (skipQuiets) {
                    bool tacticalMoveLeft = false;
                    for (size_t j = i + 1; j < mvSize; ++j) {
                        const Move tailMove = mvlist[j].m_mv;
                        if (tailMove != skipMove && MoveEval::isTacticalMove(tailMove)) {
                            tacticalMoveLeft = true;
                            break;
                        }
                    }

                    if (!tacticalMoveLeft)
                        break;

                    continue;
                }

                History::fetchHistory(this, mv, ply, history, historyThreats);

                const int contDepth = improving ? int(s_contPruneDepthImp) : int(s_contPruneDepth);

                if (depth <= contDepth && history.cmhistory < (improving ? int(s_cmpLimitImp) : int(s_cmpLimit)))
                    continue;

                if (depth <= contDepth && history.fmhistory < (improving ? int(s_fmpLimitImp) : int(s_fmpLimit)))
                    continue;

                auto futilityMargin = staticEval + s_futilityBase + s_futilityMargin * depth;

                if (!inCheck
                    && futilityMargin <= alpha
                    && depth <= s_futilityDepth
                    && history.history + history.cmhistory + history.fmhistory < (improving ? int(s_futilityHistLimitImp) : int(s_futilityHistLimit)))
                    skipQuiets = true;

                if (depth <= m_lmpDepth) {
                    const int lmpScale = improving ? int(s_lmpScaleImp) : int(s_lmpScale);
                    int       lmpCount = m_lmpPruningTable[improving][std::max(depth, 0)] * lmpScale / 1024;

                    if (depth == 1)
                        lmpCount = improving ? int(s_lmpCount1Imp) : int(s_lmpCount1);
                    else if (depth == 2)
                        lmpCount = improving ? int(s_lmpCount2Imp) : int(s_lmpCount2);

                    if (quietsTried >= lmpCount)
                        skipQuiets = true;
                }
            }

            if (depth <= s_seePruneDepth && !inCheck) {

                int seeMargin[2];

                seeMargin[0] = s_seeNoisyMargin * depth * depth / 16;
                seeMargin[1] = s_seeQuietMargin * depth;

                const auto sortScore = mvlist[i].m_score;
                const EVAL see = MoveEval::seeCached(mv, sortScore) ? MoveEval::cachedSee(sortScore) : MoveEval::SEE(this, mv);

                if (see < seeMargin[quietMove])
                    continue;
            }
        }
        else if (quietMove)
            History::fetchHistory(this, mv, ply, history, historyThreats); // root and first moves use it for LMR only

        int newDepth  = depth - 1;
        int extension = 0;

        //
        //  singular extensions
        //

        if (depth >= s_singularDepth && !skipMove && hashMove == mv && !rootNode && isValidScore(ttScore) && !isDecisiveScore(ttScore) && (hEntry.type == HASH_BETA || hEntry.type == HASH_EXACT) && hEntry.depth >= depth - s_singularTtDepth) {
            auto betaCut = ttScore - depth * s_singularBetaScale / 100;
            const auto savedSingularPly = m_singularPly;
            m_singularPly = ply;
            auto score = abSearch(betaCut - 1, betaCut, depth / 2, ply, false, false, cutNode, mv);
            m_singularPly = savedSingularPly;

            if (score < betaCut) {
                extension = 1;
                if (!onPV && score < betaCut - s_singularDoubleMargin)
                    extension = 2;
            }
            else if (betaCut >= beta)
                return betaCut;
            else if (ttHit && ttScore >= beta)
                extension = -2; // negative extension
        }

        if (quietMove) {
            ++quietsTried;
            quietMoves.Add(mv);
        }

        if (m_position.MakeMove(mv)) {
            ++legalMoves;

            if (quietMove)
                legalQuiets.set(quietMoves.Size() - 1);

            if (!quietMove && noisyTried < sizeof(noisyMoves) / sizeof(Move))
                noisyMoves[noisyTried++] = mv;

            TTable::instance().prefetchEntry(m_position.Hash());
            prefetchCorrection();

            m_moveStack[ply]      = mv;
            m_pieceStack[ply]     = mv.Piece();

            m_moveCountStack[ply] = legalMoves;
            m_statScoreStack[ply] = quietMove ? history.history + history.cmhistory + history.fmhistory : 0;

            //
            // Save the parent's entry
            //

            m_quietHistoryStack[ply] = quietMove ? &m_history[m_position.Side() ^ 1][mv.From()][mv.To()][History::threatIndex(mv, historyThreats)] : nullptr;

            //
            //   extensions
            //

            newDepth += extensionRequired(m_position.InCheck(), onPV, canExtendOnHistory ? history.cmhistory : 0, canExtendOnHistory ? history.fmhistory : 0) + extension;

            //
            //   adaptive lmr
            //

            int reduction = 0;

            if (depth >= 3 && newDepth > 1 && !mv.Promotion() && legalMoves > 1 + 2 * rootNode) {
                reduction = m_logLMRTable[std::min(depth, 63)][std::min(legalMoves, 63)];

                reduction += s_lmrCutNode * cutNode + s_lmrTtCapture * ttCapture;

                if (onPV)
                    reduction -= s_lmrPv;
                else if (ttPv)
                    reduction -= s_lmrTtPv;

                reduction -= improving * s_lmrImproving;
                reduction -= inCheck ? int(s_lmrCheck) : m_position.InCheck() ? int(s_lmrGivesCheck) : 0;
                reduction -= correctionReduction;

                if (quietMove) {
                    reduction -= s_lmrKiller * (mv == m_killerMoves[ply][0] || mv == m_killerMoves[ply][1]);
                    reduction -= std::clamp((history.history + history.cmhistory * s_lmrCmWeight / 1024 + history.fmhistory * s_lmrFmWeight / 1024) * s_lmrHistScale / 5000, -int(s_lmrHistClamp), int(s_lmrHistClamp));

                    if (!inCheck && !isDecisiveScore(alpha))
                        reduction += std::clamp(alpha - staticEval, -int(s_lmrEvalGapMin), int(s_lmrEvalGapMax)) * s_lmrEvalGapScale / 256;
                }
                else {
                    const auto goodCapture = MoveEval::seeCached(mv, mvlist[i].m_score) && !MoveEval::cachedSeeNegative(mvlist[i].m_score);
                    reduction -= s_lmrNoisyBase + goodCapture * s_lmrGoodCapture;
                    reduction -= std::min(MoveEval::SORT_VALUE[mv.Captured()], 1000) * s_lmrVictimScale / 1000;
                    reduction -= m_captureHistory[mv.Piece()][mv.To()][mv.Captured()] * s_lmrCaptHistScale / 16384;
                }

                //
                // Never turn LMR into an extension or reduce straight into qsearch.
                //

                reduction = std::clamp(reduction / m_lmrScale, 0, newDepth - 1);
            }

            const NODES nodesBeforeMove = m_nodes;
            EVAL e;

            if (reduction) {
                const int reducedDepth = newDepth - reduction;
                e = -abSearch(-alpha - 1, -alpha, reducedDepth, ply + 1, false, false, true);

                if (e > alpha && !(m_flags & SEARCH_TERMINATED)) {

                    //
                    // A clear improvement earns another ply
                    // 

                    if (!rootNode && !isDecisiveScore(e) && !isDecisiveScore(bestScore) && !isDecisiveScore(alpha)) {
                        if (e > bestScore + s_deeperMargin + newDepth * s_deeperDepthScale / 100 && newDepth < depth && ply + newDepth + 1 < MAX_PLY)
                            ++newDepth;
                        else if (e < bestScore + s_shallowerMargin)
                            --newDepth;
                    }

                    if (newDepth > reducedDepth)
                        e = -abSearch(-alpha - 1, -alpha, newDepth, ply + 1, false, false, !cutNode);
                }
            }
            else if (!onPV || legalMoves > 1)
                e = -abSearch(-alpha - 1, -alpha, newDepth, ply + 1, false, false, !cutNode);

            if (!(m_flags & SEARCH_TERMINATED) && onPV && (legalMoves == 1 || e > alpha))
                e = -abSearch(-beta, -alpha, newDepth, ply + 1, false, false, false);

            m_position.UnmakeMove();

            if (rootNode)
                m_rootMoveNodes[mv.From()][mv.To()] += m_nodes - nodesBeforeMove;

            if (m_flags & SEARCH_TERMINATED)
                return DRAW_SCORE;

            if (e > bestScore) {
                bestScore = e;
                if (e > alpha) {
                    alpha = e;
                    bestMove = mv;
                    type = HASH_EXACT;

                    if (rootNode && legalMoves > 1)
                        ++m_bestMoveChanges;

                    m_pv[ply][0] = mv;
                    memcpy(m_pv[ply] + 1, m_pv[ply + 1], m_pvSize[ply + 1] * sizeof(Move));
                    m_pvSize[ply] = 1 + m_pvSize[ply + 1];

                    if (alpha >= beta) {
                        type = HASH_BETA;
                        if (quietMove) {
                            History::updateHistory(this, quietMoves, ply, depth, historyThreats, legalQuiets);
                            History::setKillerMove(this, mv, ply);
                        }
                        History::updateCaptureHistory(this, noisyMoves, noisyTried, quietMove ? Move{} : mv, depth);
                        break;
                    }
                }
            }
        }
    }

    TTable::instance().prefetchEntry(hash);

    if (legalMoves == 0) {
        if (inCheck || skipMove)
            bestScore = -CHECKMATE_SCORE + ply;
        else
            bestScore = DRAW_SCORE;
    }

    assert((m_position.Fifty() >= 100) == false); // we must cut off at the begining of a node search for draws

    //
    //  No move beat alpha, so the opponent's quiet move that led here refuted all of ours: credit it
    //

    if (type == HASH_ALPHA && legalMoves && !skipMove && ply >= 1 && !(m_flags & SEARCH_TERMINATED)) {
        const Move prior = m_moveStack[ply - 1];

        if (prior && !prior.Captured() && !prior.Promotion()) {
            int bonusScale = s_priorBase - m_statScoreStack[ply - 1] / s_priorStatDivisor + std::min(s_priorDepthMul * depth, int(s_priorDepthMax));
            bonusScale += s_priorMoveCount * (m_moveCountStack[ply - 1] > s_priorMoveLimit);
            bonusScale += s_priorStaticBonus * (!inCheck && bestScore <= staticEval - s_priorStaticMargin);
            bonusScale += s_priorParentBonus * (!isCheckMateScore(m_evalStack[ply - 1]) && bestScore <= -m_evalStack[ply - 1] - s_priorParentMargin);

            if (bonusScale > 0)
                History::updatePriorQuiet(this, ply, depth, bonusScale);
        }
    }

    TTable::instance().record(bestMove, bestScore, ttEval, depth, ply, type, ttPv, hash);

    const auto hasBestMove = type != HASH_ALPHA;

    if (legalMoves && !inCheck && !(hasBestMove && bestMove.Captured()) && (bestScore > staticEval) == hasBestMove) {
        const I64 gain  = static_cast<I64>(bestScore - staticEval) * std::max(depth, 1) * (hasBestMove ? int(s_corrBonusBestMove) : int(s_corrBonusFailLow)) / 1024;
        const int bonus = static_cast<int>(std::clamp<I64>(gain, -int(s_corrBonusMax), int(s_corrBonusMax)));
        updateCorrectionHistory(ply, 1105 * bonus / 1024);
    }

    return bestScore;
}

EVAL Search::qSearch(EVAL alpha, EVAL beta, int ply, int depth, bool isNull/* = false*/)
{
    ++m_nodes;
    m_pvSize[ply]   = 0;
    m_selDepth      = std::max(ply, m_selDepth);

    if (checkLimits())
        return DRAW_SCORE;

    const U64 hash = m_position.Hash();
    TTable::instance().prefetchEntry(hash);

    if ((ply > MAX_PLY - 2) || isDraw())
        return ((ply > MAX_PLY - 2) && !m_position.InCheck()) ? m_evaluator->evaluate(m_position) : DRAW_SCORE;

    Move hashMove{};
    TEntry hEntry{};
    EVAL ttScore;

    auto inCheck = m_position.InCheck();
    auto tteDepth = inCheck || depth >= 0 ? 0 : -1;
    auto ttHit = ProbeHash(hEntry, hash);

    if (ttHit) {
        ttScore = scoreFromTT(hEntry.score, ply);

        if (isValidScore(ttScore) && hEntry.depth >= tteDepth) {
            auto onPV = (beta - alpha > 1);

            if (!onPV && (m_position.Fifty() < 90) && (hEntry.type == HASH_EXACT
                || (hEntry.type == HASH_BETA && ttScore >= beta)
                || (hEntry.type == HASH_ALPHA && ttScore <= alpha)))
                return ttScore;
        }

        hashMove = hEntry.move;
    }

    const auto pvHit = ttHit && hEntry.pv;

    EVAL bestScore;
    EVAL ttEval = NO_SCORE;

    if (inCheck)
    {
        bestScore = -CHECKMATE_SCORE + ply;
    }
    else
    {
        EVAL rawEval;

        if (ttHit && isValidEval(hEntry.eval))
            rawEval = Evaluator::fromRaw(ttEval = hEntry.eval, m_position.Fifty());
        else if (isNull)
            rawEval = Evaluator::bound(-m_rawEvalStack[ply - 1] + 2 * Evaluator::Tempo);
        else {
            ttEval  = m_evaluator->evaluateRaw(m_position);
            rawEval = Evaluator::fromRaw(ttEval, m_position.Fifty());
        }

        bestScore = correctedStaticEval(rawEval, ply);

        if (ttHit && isValidScore(ttScore)) {
            if ((hEntry.type == HASH_BETA && ttScore > bestScore)  ||
                (hEntry.type == HASH_ALPHA && ttScore < bestScore) ||
                (hEntry.type == HASH_EXACT))
                bestScore = ttScore;
        }

        if (bestScore >= beta) {
            if (!ttHit)
                TTable::instance().record(0, bestScore, ttEval, -5, ply, HASH_BETA, pvHit, hash);
            else if (ttEval != NO_SCORE && !isValidEval(hEntry.eval))
                TTable::instance().record(0, NO_SCORE, ttEval, DEPTH_UNSEARCHED, ply, HASH_NONE, pvHit, hash);

            return bestScore;
        }

        if (alpha < bestScore)
            alpha = bestScore;
    }

    auto & mvlist = ply == m_singularPly ? m_singularLists[ply] : m_lists[ply];

    if (inCheck)
        GenMovesInCheck(m_position, mvlist);
    else
        GenCapturesAndPromotions(m_position, mvlist);

    MoveEval::sortMoves(this, mvlist, hashMove, ply);
    auto mvSize = mvlist.Size();
    Move bestMove = hashMove;
    U8 type = HASH_ALPHA;

    //
    //  quiescence lists are short and their children are leaves mostly, so every child's
    //  table line is requested up front and arrives while its elder siblings are searched
    //

    for (size_t i = 0; i < mvSize; ++i)
        TTable::instance().prefetchEntry(m_position.HashAfter(mvlist[i].m_mv));

    for (size_t i = 0; i < mvSize; ++i) {
        Move mv = MoveEval::getNextBest(mvlist, i);

        const auto sortScore = mvlist[i].m_score;

        if (!inCheck) {
            if (MoveEval::seeCached(mv, sortScore)) {
                // Losing captures are sorted by exact SEE below every
                // non-losing capture, so the remaining suffix is also losing.
                if (MoveEval::cachedSeeNegative(sortScore))
                    break;
            }
            else if (MoveEval::SEE(this, mv) < 0)
                continue;
        }

        if (m_position.MakeMove(mv)) {

            prefetchCorrection();

            m_moveStack[ply]  = mv;
            m_pieceStack[ply] = mv.Piece();

            auto e = -qSearch(-beta, -alpha, ply + 1, depth - 1);
            m_position.UnmakeMove();

            if (m_flags & SEARCH_TERMINATED)
                return DRAW_SCORE;

            if (e > bestScore) {
                bestScore = e;
                if (e > alpha) {
                    alpha = e;
                    bestMove = mv;
                    type = HASH_EXACT;
                }
            }

            if (alpha >= beta) {
                type = HASH_BETA;
                break;
            }
        }
    }

    TTable::instance().record(bestMove, bestScore, ttEval, tteDepth, ply, type, pvHit, hash);
    return bestScore;
}

void Search::setInitial()
{
    m_position.SetInitial();

    for (unsigned int i = 0; i < m_thc; ++i)
        m_threadParams[i].m_position.SetInitial();
}

void Search::clearHistory()
{
    memset(m_history, 0, sizeof(m_history));
    memset(m_quietHistoryStack, 0, sizeof(m_quietHistoryStack));
    memset(m_captureHistory, 0, sizeof(m_captureHistory));

    for (auto & group : m_historyGroups)
        if (group)
            group->clearHistory();

    for (unsigned int i = 0; i < m_thc; ++i) {
        memset(m_threadParams[i].m_history, 0, sizeof(m_history));
        memset(m_threadParams[i].m_quietHistoryStack, 0, sizeof(m_quietHistoryStack));
        memset(m_threadParams[i].m_captureHistory, 0, sizeof(m_captureHistory));
    }
}

void Search::clearKillers()
{
    memset(m_killerMoves, 0, sizeof(m_killerMoves));
    memset(m_counterTable, 0, sizeof(m_counterTable));

    for (unsigned int i = 0; i < m_thc; ++i) {
        memset(m_threadParams[i].m_killerMoves, 0, sizeof(m_killerMoves));
        memset(m_threadParams[i].m_counterTable, 0, sizeof(m_counterTable));
    }
}

void Search::clearStacks()
{
    memset(m_quietHistoryStack, 0, sizeof(m_quietHistoryStack));
    for (unsigned int j = 0; j < sizeof(m_moveStack) / sizeof(Move); ++j)
        m_moveStack[j].reset();

    memset(m_pieceStack, 0, sizeof(m_pieceStack));
    memset(m_followTable, 0, sizeof(m_followTable));
    memset(m_evalStack, 0, sizeof(m_evalStack));
    memset(m_rawEvalStack, 0, sizeof(m_rawEvalStack));
    memset(m_pvSize, 0, sizeof(m_pvSize));
    memset(m_ttPvStack, 0, sizeof(m_ttPvStack));
    m_timeFactor = TimeFactor();

    for (unsigned int i = 0; i < m_thc; ++i) {

        memset(m_threadParams[i].m_quietHistoryStack, 0, sizeof(m_quietHistoryStack));
        for (unsigned int j = 0; j < sizeof(m_threadParams[i].m_moveStack) / sizeof(Move); ++j)
            m_threadParams[i].m_moveStack[j].reset();

        memset(m_threadParams[i].m_pieceStack, 0, sizeof(m_pieceStack));
        memset(m_threadParams[i].m_followTable, 0, sizeof(m_followTable));
        memset(m_threadParams[i].m_evalStack, 0, sizeof(m_evalStack));
        memset(m_threadParams[i].m_rawEvalStack, 0, sizeof(m_rawEvalStack));
        memset(m_threadParams[i].m_pvSize, 0, sizeof(m_threadParams[i].m_pvSize));
        memset(m_threadParams[i].m_ttPvStack, 0, sizeof(m_ttPvStack));
    }
}


bool Search::isGameOver(Position & pos, std::string & result, std::string & comment, Move & bestMove, int & legalMoves)
{
    MoveList mvlist;
    GenAllMoves(pos, mvlist);
    legalMoves = 0;
    auto mvSize = mvlist.Size();
    Move mv{};
    Move lastLegal{};

    for (size_t i = 0; i < mvSize; ++i) {
        mv = mvlist[i].m_mv;
        if (pos.MakeMove(mv)) {
            ++legalMoves;
            lastLegal = mv;
            bestMove  = lastLegal;
            pos.UnmakeMove();

            if (legalMoves > 1)
                break;
        }
    }

    if (legalMoves == 1) {
        bestMove = lastLegal;
    }
    else if (legalMoves == 0) {
        if (pos.InCheck())
        {
            if (pos.Side() == WHITE) {
                result = "0-1";
                comment = "{Black mates}";
            }
            else
            {
                result = "1-0";
                comment = "{White mates}";
            }
        }
        else
        {
            result = "1/2-1/2";
            comment = "{Stalemate}";
        }

        return true;
    }

    if (pos.isInsufficientMaterial()) {
        result = "1/2-1/2";
        comment = "{Insufficient material}";
        return true;
    }

    if (pos.Fifty() >= 100) {
        result = "1/2-1/2";
        comment = "{Fifty moves rule}";
        return true;
    }

    if (pos.Repetitions() >= 3) {
        result = "1/2-1/2";
        comment = "{Threefold repetition}";
        return true;
    }

    return false;
}

void Search::printPV(const Position& pos, int iter, int selDepth, EVAL score, U8 type, const Move* pv, int pvSize, Move mv, uint64_t sumNodes, uint64_t sumHits, uint64_t nps)
{
    auto dt = GetProcTime() - m_t0;

    std::cout << "info depth " << iter << " seldepth " << selDepth;

    if (abs(score) >= (CHECKMATE_SCORE - MAX_PLY))
        std::cout << " score mate" << ((score >= 0) ? " " : " -") << ((CHECKMATE_SCORE - abs(score)) / 2) + 1;
    else
        std::cout << " score cp " << score;

    if (type == HASH_BETA)
        std::cout << " lowerbound";
    else if (type == HASH_ALPHA)
        std::cout << " upperbound";

    std::cout << " time " << dt;
    std::cout << " nodes " << sumNodes;
    std::cout << " tbhits " << sumHits;

    if (nps)
        std::cout << " nps " << nps;

    std::cout << " pv";

    if (pvSize > 0) {
        for (int i = 0; i < pvSize; ++i)
            std::cout << " " << MoveToStrLong(pv[i]);
    }
    else
        std::cout << " " << MoveToStrLong(mv);

    std::cout << std::endl;
}

bool Search::ProbeHash(TEntry & hentry, U64 hash)
{
    return TTable::instance().retrieve(hash, hentry);
}

//
//  The reply the transposition table holds for the position after the best move, if it is legal there
//

Move Search::ponderFromHash(Move best) {
    Move ponder{};

    if (!m_position.MakeMove(best))
        return ponder;

    TEntry hentry;

    if (!isDraw() && ProbeHash(hentry, m_position.Hash()) && hentry.move) {
        MoveList mvlist;
        GenAllMoves(m_position, mvlist);

        for (size_t i = 0; i < mvlist.Size(); ++i) {
            if (mvlist[i].m_mv == hentry.move && m_position.MakeMove(hentry.move)) {
                m_position.UnmakeMove();
                ponder = hentry.move;
                break;
            }
        }
    }

    m_position.UnmakeMove();

    return ponder;
}

#if defined (SYZYGY_SUPPORT)
Move Search::tableBaseRootSearch(EVAL & tbScore)
{
    if (!TB_LARGEST || countBits(m_position.BitsAll()) > TB_LARGEST)
        return 0;

    FLD epSquare = m_position.EP();

    if (epSquare == NF)
        epSquare = 0;
    else
        epSquare = static_cast<FLD>(abs(int(epSquare) - 63));

    auto result =
        tb_probe_root(m_position.BitsAll(WHITE), m_position.BitsAll(BLACK),
            m_position.Bits(KW) | m_position.Bits(KB),
            m_position.Bits(QW) | m_position.Bits(QB),
            m_position.Bits(RW) | m_position.Bits(RB),
            m_position.Bits(BW) | m_position.Bits(BB),
            m_position.Bits(NW) | m_position.Bits(NB),
            m_position.Bits(PW) | m_position.Bits(PB),
            m_position.Fifty(),
            m_position.Castlings(),
            epSquare,
            m_position.Side() == WHITE, nullptr);

    //
    //  Validate result of a probe, if uncertain, return 0 and fallback to igel's main search at root
    //

    if (result == TB_RESULT_FAILED || result == TB_RESULT_CHECKMATE || result == TB_RESULT_STALEMATE)
        return 0;

    EVAL wdlScore;

    switch (TB_GET_WDL(result)) {
    case TB_WIN:
        wdlScore = TBBASE_SCORE - MAX_PLY;
        break;
    case TB_LOSS:
        wdlScore = -TBBASE_SCORE + MAX_PLY;
        break;
    default:
        wdlScore = DRAW_SCORE;
        break;
    }

    //
    // Different board representation
    //

    auto to = abs(int(TB_GET_TO(result)) - 63);
    auto from = abs(int(TB_GET_FROM(result)) - 63);
    auto promoted = TB_GET_PROMOTES(result);
    auto ep = TB_GET_EP(result);

    Move tableBaseMove;

    PIECE piece = m_position[from];
    PIECE capture = ep ? static_cast<PIECE>(piece ^ 1) : m_position[to];

    if (ep)
        tableBaseMove = Move(from, to, piece, capture);
    else if (!promoted)
        tableBaseMove = Move(from, to, piece, capture);
    else {
        switch (promoted)
        {
        case TB_PROMOTES_QUEEN:
            tableBaseMove = Move(from, to, m_position[from], capture, QW | m_position.Side());
            break;
        case TB_PROMOTES_ROOK:
            tableBaseMove = Move(from, to, m_position[from], capture, RW | m_position.Side());
            break;
        case TB_PROMOTES_BISHOP:
            tableBaseMove = Move(from, to, m_position[from], capture, BW | m_position.Side());
            break;
        case TB_PROMOTES_KNIGHT:
            tableBaseMove = Move(from, to, m_position[from], capture, NW | m_position.Side());
            break;
        default:
            assert(false);
            break;
        }
    }

    //
    //  Sanity check, make sure move generated by tablebase probe is a valid one
    //

    MoveList moves;
    if (m_position.InCheck())
        GenMovesInCheck(m_position, moves);
    else
        GenAllMoves(m_position, moves);

    auto mvSize = moves.Size();
    for (size_t i = 0; i < mvSize; ++i) {
        if (moves[i].m_mv == tableBaseMove) {
            tbScore = wdlScore;
            return tableBaseMove;
        }
    }

    assert(false);
    return 0;
}
#endif

void Search::startWorkerThreads(Time time)
{
    for (unsigned int i = 0; i < m_thc; ++i) {
        m_threadParams[i].m_readyMutex.lock();

        m_threadParams[i].m_nodes = 0;
        m_threadParams[i].m_selDepth = 0;
        m_threadParams[i].m_tbHits = 0;
        m_threadParams[i].setTime(time);
        m_threadParams[i].setLevel(m_level);
        m_threadParams[i].m_t0 = m_t0;
        m_threadParams[i].m_flags = m_flags.load();
        m_threadParams[i].m_smpThreadExit = false;

        m_threadParams[i].m_lazyDepth = 1;
        m_threadParams[i].m_readyMutex.unlock();

        m_threadParams[i].m_lazycv.notify_one();
    }
}

void Search::indicateWorkersStop()
{
    for (unsigned int i = 0; i < m_thc; ++i) {
        m_threadParams[i].m_smpThreadExit = true;
        m_threadParams[i].m_flags |= TERMINATED_BY_LIMIT;
    }
}

void Search::stopWorkerThreads()
{
    indicateWorkersStop();

    for (unsigned int i = 0; i < m_thc; ++i) {
        while (m_threadParams[i].m_lazyDepth)
            ;
    }
}

void Search::waitUntilCompletion()
{
    if (!m_principalSearcher)
        return;

    while ((m_flags & MODE_ANALYZE) && (m_flags & SEARCH_TERMINATED) == 0)
        takePonderHit(); // we must wait explicitely for stop command or a ponderhit

    takePonderHit(); // the stop may have come right after a ponderhit
}

void Search::stopAndWait() {
    m_stopRequested = true;

    while (m_lazyDepth) {
        indicateWorkersStop();
        m_flags |= TERMINATED_BY_USER;
        std::this_thread::yield();
    }

    std::unique_lock<std::mutex> lk(m_readyMutex);
    m_stopRequested = false;
}

void Search::isReady()
{
    indicateWorkersStop();
    m_flags |= TERMINATED_BY_USER;
    std::unique_lock<std::mutex> lk(m_readyMutex);
    std::cout << "readyok" << std::endl;
}

void Search::stopPrincipalSearch()
{
    m_stopRequested = true;
    m_flags |= TERMINATED_BY_USER;
}

void Search::startPrincipalSearch(Time time, bool ponder)
{
    m_principalSearcher = true;

    m_readyMutex.lock();
    setTime(time);
    m_stopRequested = false;
    m_ponderHit = false;
    m_lazyDepth = 1;
    m_lazyPonder = ponder;
    m_readyMutex.unlock();
    m_lazycv.notify_one();

    if (!m_principalThread)
        m_principalThread.reset(new SearchThread(&Search::lazySmpSearcher, this));
}

uint64_t Search::startSearch(Time time, int depth, bool ponderSearch, bool bench)
{
#if defined(NUMA_BINDING)
    Evaluator::useNet();
#endif

    m_nodes = 0;
    m_selDepth = 0;
    m_tbHits = 0;
    m_limitCheck = 1023;
    m_bestMoveChanges = 0;
    memset(m_rootMoveNodes, 0, sizeof(m_rootMoveNodes));

    m_position.setSearchRoot();

    m_t0 = GetProcTime();
    m_time = time;
    m_ponderTime = time;
    if (bench) {
        m_flags = MODE_SILENT | MODE_PLAY;
    }
    else {
        if (m_principalSearcher) {
            if (ponderSearch)
                m_time.setPonderMode(true);

            m_flags = (m_time.getTimeMode() == Time::TimeControl::Infinite ? MODE_ANALYZE : MODE_PLAY);
        }
        else
            m_time.setPonderMode(true); // always run smp threads in analyze mode
    }

    if (m_stopRequested)
        m_flags |= TERMINATED_BY_USER;

    memset(m_pvPrev, 0, sizeof(m_pvPrev));
    memset(m_pvSizePrev, 0, sizeof(m_pvSizePrev));
    memset(&m_pv, 0, sizeof(m_pv));
    m_time.resetAdjustment();

    m_ponder = 0;
    m_best   = 0;

    auto printBestMove = [](Search * pthis, Position & pos, Move m, Move p) {

        if (m)
            std::cout << "bestmove " << MoveToStrLong(m);

        if (p)
            std::cout << " ponder " << MoveToStrLong(p);

        std::cout << std::endl;
    };

    if (m_principalSearcher) {

        //
        //  Check if game is over
        //

        std::string result, comment;
        int legalMoves = 0;
        Move onlyMove {};
        if (isGameOver(m_position, result, comment, onlyMove, legalMoves)) {
            waitUntilCompletion();
            std::cout << result << " " << comment << std::endl << std::endl;
            printBestMove(this, m_position, onlyMove, m_ponder);
            return 0;
        }

#if defined (SYZYGY_SUPPORT)
        //
        //  Probe tablebases/tt at root
        //

        EVAL tbScore = DRAW_SCORE;
        auto bestTb = tableBaseRootSearch(tbScore);

        if (bestTb) {
            waitUntilCompletion();

            //
            //  Update statistics even when playing tb moves
            //

            ++m_nodes;
            ++m_tbHits;

            if (!(m_flags & MODE_SILENT)) {
                auto dt = GetProcTime() - m_t0;
                printPV(m_position, 1, 1, tbScore, HASH_EXACT, m_pv[0], 0, bestTb, m_nodes, m_tbHits, dt ? 1000 * m_nodes / dt : 1000 * m_nodes);
            }

            printBestMove(this, m_position, bestTb, m_ponder);
            return 1;
        }
#endif

        m_best = onlyMove; // set best move to first legal move in case we are low on time
    }

    //
    //  Perform search for a best move
    //

    m_score      = DRAW_SCORE;
    m_pvScore    = DRAW_SCORE;
    m_pvType     = HASH_EXACT;
    m_pvDepth    = 0;
    m_pvSelDepth = 0;
    auto maxDepth = m_level == MAX_LEVEL ? MAX_PLY : ((MAX_PLY * m_level) / MAX_LEVEL);

    //
    //  Start worker threads if Threads option is configured
    //

    if (m_thc)
        startWorkerThreads(time);

    uint64_t sumNodes = 0;
    uint64_t sumHits = 0;
    uint64_t nps = 0;

    Move prevBest{};
    int  bestMoveStability = 0;
    int  lateIterations    = 0;
    auto deepen            = true;

    auto timeFactor = m_timeFactor;
    timeFactor.start();

    for (m_depth = depth; m_depth < maxDepth; m_depth += deepen) {

        //
        //  Make a search
        //

        EVAL aspiration = m_depth >= 4 ? int(s_aspWindow) : CHECKMATE_SCORE;

        EVAL alpha = std::max(m_score - aspiration, -CHECKMATE_SCORE);
        EVAL beta  = std::min(m_score + aspiration, CHECKMATE_SCORE);

        while (aspiration <= CHECKMATE_SCORE) {
            auto score = abSearch(alpha, beta, m_depth, 0, false, true, false);

            if (m_flags & SEARCH_TERMINATED)
                break;

            m_score = score;

            if (m_pvSize[0] && m_pv[0][0]) {
                m_best = m_pv[0][0];

                memcpy(m_pvPrev, m_pv, sizeof(m_pv));
                memcpy(m_pvSizePrev, m_pvSize, sizeof(m_pvSize));

                m_ponder = (m_pvSize[0] > 1 && m_pv[0][1]) ? m_pv[0][1] : Move{};

                m_pvScore    = score;
                m_pvType     = score <= alpha ? HASH_ALPHA : (score >= beta ? HASH_BETA : HASH_EXACT);
                m_pvDepth    = m_depth;
                m_pvSelDepth = m_selDepth;
            }

            aspiration += 2 + aspiration * s_aspGrowthScale / 1024;
            if (m_score <= alpha)
            {
                beta = (alpha + beta) / 2;
                alpha = std::max(m_score - aspiration, -CHECKMATE_SCORE);
            }
            else if (m_score >= beta)
                beta = std::min(m_score + aspiration, CHECKMATE_SCORE);
            else
                break;
        }

        if (m_flags & SEARCH_TERMINATED)
            break;

        //
        //  Track how many consecutive iterations kept the same best move
        //

        if (m_best && m_best == prevBest)
            ++bestMoveStability;
        else {
            prevBest = m_best;
            bestMoveStability = 0;
        }

        //
        //  Update node statistic from all workers
        //

        if (m_principalSearcher) {
            sumNodes = m_nodes;
            sumHits = m_tbHits;
            for (unsigned int i = 0; i < m_thc; ++i) {
                sumNodes += m_threadParams[i].m_nodes;
                sumHits += m_threadParams[i].m_tbHits;
            }
            m_time.adjust(m_score, m_depth);
        }

        if (!(m_flags & MODE_SILENT) && m_principalSearcher)
            printPV(m_position, m_pvDepth, m_pvSelDepth, m_pvScore, m_pvType, m_pvPrev[0], m_pvSizePrev[0], m_best, sumNodes, sumHits, nps);

        //
        //  Check time limits
        //

        takePonderHit();
        auto dt = GetProcTime() - m_t0;

        if (dt > 1000)
            nps = 1000 * sumNodes / dt;

        const auto useNodeShare = m_depth >= 8 && m_best;
        int bestMoveShare = 0;

        if (useNodeShare) {
            const NODES bestMoveNodes = m_rootMoveNodes[m_best.From()][m_best.To()];
            bestMoveShare = static_cast<int>(1000 * bestMoveNodes / std::max<NODES>(m_nodes, 1));
        }

        const auto incremental = m_time.isIncremental();
        const auto factor      = timeFactor.update(m_score, bestMoveStability, m_bestMoveChanges, bestMoveShare);
        U64 softLimit          = m_time.getSoftLimit();
        m_bestMoveChanges      = 0;

        if (incremental)
            softLimit = static_cast<U64>(std::ceil(softLimit * factor));
        else {
            softLimit = softLimit * (130 - 5 * std::min(bestMoveStability, 10)) / 100;

            if (useNodeShare)
                softLimit = softLimit * std::clamp(2650 - 2 * bestMoveShare, 500, 1600) / 1000;
        }

        if (m_time.isOver(dt, softLimit)) {
            m_flags |= TERMINATED_BY_LIMIT;
            break;
        }

        if (m_time.getTimeMode() == Time::TimeControl::DepthLimit && m_depth >= static_cast<int>(m_time.getDepthLimit())) {
            m_flags |= TERMINATED_BY_LIMIT;
            break;
        }

        //
        //  Past half of the time only every fourth iteration goes deeper
        //

        deepen = !incremental || dt * U64(1024) <= softLimit * s_deepenShare || ++lateIterations % 4 == 0;
    }

    //
    //  The last iteration stopped unfinished, so collect the nodes searched up to the stop
    //

    auto sumUp = [&]() {
        sumNodes = m_nodes;
        sumHits  = m_tbHits;

        for (unsigned int i = 0; i < m_thc; ++i) {
            sumNodes += m_threadParams[i].m_nodes;
            sumHits  += m_threadParams[i].m_tbHits;
        }

        const auto dt = GetProcTime() - m_t0;
        nps = dt ? 1000 * sumNodes / dt : 0;
    };

    //
    //  Stop worker threads if necessary
    //

    pickBestThread();

    //
    //  Take the move to ponder on from the transposition table when the pv ends at the best move
    //

    if (!(m_flags & MODE_SILENT) && m_principalSearcher && m_best && !m_ponder && m_pvSizePrev[0] <= 1) {
        m_ponder = ponderFromHash(m_best);

        if (m_ponder) {
            m_pvPrev[0][0]  = m_best;
            m_pvPrev[0][1]  = m_ponder;
            m_pvSizePrev[0] = 2;
        }
    }

    //
    //  Report the played move with its pv, and the score, bound, depth and seldepth of the root search that gave that pv
    //

    if (m_thc) {
        sumUp();
        printPV(m_position, m_pvDepth, m_pvSelDepth, m_pvScore, m_pvType, m_pvPrev[0], m_pvSizePrev[0], m_best, sumNodes, sumHits, nps);
    }

    //
    //  In case we are pondering, wait until stop/ponderhit is issued
    //

    waitUntilCompletion();

    //
    //  Only a move played on the clock counts for the time of the next one
    //

    if (m_time.isIncremental()) {
        m_timeFactor     = timeFactor;
        Time::instance() = m_time;
    }

    if (!(m_flags & MODE_SILENT) && m_principalSearcher) {
        if (!m_thc) {
            sumUp();
            printPV(m_position, m_pvDepth, m_pvSelDepth, m_pvScore, m_pvType, m_pvPrev[0], m_pvSizePrev[0], m_best, sumNodes, sumHits, nps);
        }
        printBestMove(this, m_position, m_best, m_ponder);
    }

    return m_nodes;
}

//
//  Stop the worker threads, then play the voted move with the pv and the record of its most authoritative voter
//

void Search::pickBestThread() {
    if (m_thc) {
        stopWorkerThreads();

        //
        //  Pickup the best thread based on eval/depth
        //

        typedef struct tagStat {
            tagStat(Move p, EVAL s, int d, int sd, const Move* pv_, int pvSize_, EVAL pvScore_, U8 pvType_, int pvDepth_, int pvSelDepth_) {
                ponder = p;
                score = s;
                depth = d;
                selDepth = sd;
                pvScore = pvScore_;
                pvType = pvType_;
                pvDepth = pvDepth_;
                pvSelDepth = pvSelDepth_;
                pvSize = pvSize_;
                memcpy(pv, pv_, pvSize * sizeof(Move));
            }
            tagStat() {
                ponder = 0;
                score = 0;
                depth = 0;
                selDepth = 0;
                pvScore = 0;
                pvType = HASH_EXACT;
                pvDepth = 0;
                pvSelDepth = 0;
                pvSize = 0;
            }
            Move ponder;
            EVAL score;
            int depth;
            int selDepth;
            EVAL pvScore;
            U8 pvType;
            int pvDepth;
            int pvSelDepth;
            Move pv[MAX_PLY];
            int  pvSize;
        }Stat;

        auto isWinScore  = [](EVAL score) { return score >=   TBBASE_SCORE - 2 * MAX_PLY;  };
        auto isLossScore = [](EVAL score) { return score <= -(TBBASE_SCORE - 2 * MAX_PLY); };

        //
        //  A proven win outranks any search depth, otherwise the deeper searcher is the better witness
        //

        auto moreAuthoritative = [isWinScore](const Stat & a, const Stat & b) {
            if (isWinScore(a.score) || isWinScore(b.score))
                return a.score > b.score;
            if (a.depth != b.depth)
                return a.depth > b.depth;
            return a.score > b.score;
        };

        //
        //  Calculate worst score yet, considering only the threads which completed an iteration and can vote
        //

        auto worst = m_best ? m_score : CHECKMATE_SCORE;

        for (unsigned int i = 0; i < m_thc; ++i) {
            if (m_threadParams[i].m_best)
                worst = std::min(worst, m_threadParams[i].m_score);
        }

        auto voteWeight = [worst](EVAL score, int depth) {
            return (static_cast<int64_t>(score) - static_cast<int64_t>(worst) + 20) * static_cast<int64_t>(depth);
        };

        //
        //  Calculate the voting map; each voted move keeps the stats of its most authoritative voter
        //

        std::map<Move, std::pair<int64_t, Stat>> votes;

        if (m_best)
            votes[m_best] = std::make_pair(voteWeight(m_score, m_depth), Stat{ m_ponder, m_score, m_depth, m_selDepth, m_pvPrev[0], m_pvSizePrev[0], m_pvScore, m_pvType, m_pvDepth, m_pvSelDepth });

        for (unsigned int i = 0; i < m_thc; ++i) {
            auto & worker = m_threadParams[i];

            if (!worker.m_best)
                continue; // a worker without a completed iteration gets no vote

            auto & vote = votes[worker.m_best];
            vote.first += voteWeight(worker.m_score, worker.m_depth);

            Stat workerStat{ worker.m_ponder, worker.m_score, worker.m_depth, worker.m_selDepth, worker.m_pvPrev[0], worker.m_pvSizePrev[0], worker.m_pvScore, worker.m_pvType, worker.m_pvDepth, worker.m_pvSelDepth };

            if (moreAuthoritative(workerStat, vote.second))
                vote.second = workerStat;
        }

        //
        //  Democracy in action: pick-up the most voted best move, except that votes never overrule a proven win
        //

        const Stat * best = nullptr;
        int64_t bestVotes = 0;

        if (m_best) {
            best      = &votes[m_best].second;
            bestVotes = votes[m_best].first;
        }

        for (const auto & vote : votes) {
            auto candVotes    = vote.second.first;
            const auto & cand = vote.second.second;

            bool takeover;

            if (!best)
                takeover = true;
            else if (isWinScore(best->score))
                takeover = cand.score > best->score; // only a shorter mate or a faster tablebase win displaces a proven win
            else if (isWinScore(cand.score))
                takeover = true;                     // a proven win always displaces an unproven move
            else if (isLossScore(best->score))
                takeover = cand.score > best->score; // escape a proven loss if possible, otherwise prefer the longest defence
            else
                takeover = !isLossScore(cand.score) && candVotes > bestVotes;

            if (takeover) {
                bestVotes = candVotes;
                best      = &cand;
                m_best    = vote.first;
            }
        }

        if (best) {
            m_ponder   = best->ponder;
            m_score    = best->score;
            m_depth    = best->depth;
            m_selDepth = best->selDepth;
            m_pvSizePrev[0] = best->pvSize;
            memcpy(m_pvPrev[0], best->pv, best->pvSize * sizeof(Move));

            m_pvScore    = best->pvScore;
            m_pvType     = best->pvType;
            m_pvDepth    = best->pvDepth;
            m_pvSelDepth = best->pvSelDepth;
        }
    }
}

void Search::setPonderHit()
{
    m_hitTime   = GetProcTime();
    m_ponderHit = true;
}

//
//  Turn a ponder search into a timed one, from the moment of the ponderhit
//

void Search::takePonderHit() {
    if (!m_ponderHit)
        return;

    m_ponderHit = false;
    m_t0        = m_hitTime;
    m_time      = m_ponderTime;
    m_flags    |= MODE_PLAY;
    m_flags    &= static_cast<U8>(~MODE_ANALYZE);
}

void Search::setSyzygyDepth(int depth)
{
    m_syzygyDepth = depth;
}

void Search::setLevel(int level)
{
    m_level = level;
}

void Search::setThreadCount(unsigned int threads, bool rebuild)
{
    if (threads == m_thc && !rebuild)
        return;

    releaseHelperThreads();

    Numa::planThreads(threads + 1);
    Evaluator::replicateNet(rebuild);

    //
    //  The threads of a group of cpus share histories, first written by a thread of that group
    //

    std::vector<unsigned int> members(Numa::boundNodes(), 0);

    for (unsigned int thread = 0; thread <= threads; ++thread)
        ++members[Numa::nodeOfThread(thread)];

    m_historyGroups.clear();
    m_historyGroups.resize(members.size());

    for (unsigned int node = 0; node < members.size(); ++node)
        if (members[node])
            Numa::runOnNode(node, [this, node, &members]() {
                m_historyGroups[node].reset(new HistoryGroup(members[node]));
            });

    useHistoryGroup(*m_historyGroups[Numa::nodeOfThread(0)]);

    m_thc = threads;
    m_threads.reset(new SearchThread[threads]);
    m_threadParams = static_cast<HelperSearch *>(::operator new(threads * sizeof(HelperSearch), std::align_val_t(alignof(HelperSearch))));

    const auto build = [this](unsigned int i) {
        static void * (* volatile const zero)(void *, int, std::size_t) = std::memset;
        zero(&m_threadParams[i], 0, sizeof(Search));
        new (&m_threadParams[i]) HelperSearch;
        m_threadParams[i].useHistoryGroup(*m_historyGroups[Numa::nodeOfThread(i + 1)]);
    };

    //
    //  With nothing to bind, helpers are built here. A thread that starts out working gets moved away from the
    //  others, and an engine spread over two L3 caches loses NPS when other engines run beside it
    //

    if (!Numa::threadsBound()) {
        for (unsigned int i = 0; i < m_thc; ++i)
            build(i);

        for (unsigned int i = 0; i < m_thc; ++i)
            m_threads[i] = SearchThread(&Search::lazySmpSearcher, static_cast<Search *>(&m_threadParams[i]));

        return;
    }

    //
    //  A page lands on the NUMA node of the thread that first writes to it
    //

    std::atomic<unsigned int> ready{0};

    for (unsigned int node = 0; node < Numa::boundNodes(); ++node)
        Numa::runOnNode(node, [this, node, &ready, &build]() {
            for (unsigned int i = 0; i < m_thc; ++i) {
                if (Numa::nodeOfThread(i + 1) != node)
                    continue;

                m_threads[i] = SearchThread([this, i, node, &ready, &build]() {
                    Numa::bindThisThread(node);
                    build(i);

                    ++ready;

                    m_threadParams[i].lazySmpSearcher();
                });
            }
        });

    while (ready < m_thc)
        std::this_thread::yield();
}

unsigned int Search::getThreadsCount()
{
    return m_thc + 1;
}

void Search::lazySmpSearcher()
{
    while (!m_terminateSmp)
    {
        bool ponder;

        {
            std::unique_lock<std::mutex> lk(m_readyMutex);
            m_lazycv.wait(lk, std::bind(&Search::getIsLazySmpWork, this));

            if (m_terminateSmp)
                return;

            m_depth = m_lazyDepth;
            ponder = m_lazyPonder;

            if (m_principalSearcher)
                Numa::bindThisThread(Numa::nodeOfThread(0));

            startSearch(m_time, m_depth, ponder);
            resetLazySmpWork();
        }
    }
}

void Search::releaseHelperThreads()
{
    for (unsigned int i = 0; i < m_thc; ++i)
    {
        if (m_threads[i].joinable()) {
            m_threadParams[i].m_terminateSmp = true;
            {
                std::unique_lock<std::mutex> lk(m_threadParams[i].m_readyMutex);
                m_threadParams[i].m_lazyDepth = 1;
            }
            m_threadParams[i].m_lazycv.notify_one();
            m_threads[i].join();
        }
    }

    for (unsigned int i = 0; i < m_thc; ++i)
        m_threadParams[i].~HelperSearch();

    ::operator delete(m_threadParams, std::align_val_t(alignof(HelperSearch)));
    m_threadParams = nullptr;
}

bool Search::setFEN(const std::string& fen)
{
    for (unsigned int i = 0; i < m_thc; ++i)
        m_threadParams[i].m_position.SetFEN(fen);

    return m_position.SetFEN(fen);
}

bool Search::setInitialPosition()
{
    for (unsigned int i = 0; i < m_thc; ++i)
        m_threadParams[i].m_position.SetInitial();

    m_position.SetInitial();

    return true;
}

bool Search::makeMove(Move mv)
{
    for (unsigned int i = 0; i < m_thc; ++i)
        m_threadParams[i].m_position.MakeMove(mv);

    return m_position.MakeMove(mv);
}
