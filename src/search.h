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

#ifndef SEARCH_H
#define SEARCH_H

#include "nnue.h"
#include "position.h"
#include "thread.h"
#include "time.h"
#include "tt.h"
#include "utils.h"

#include <thread>
#include <atomic>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <vector>

//
//  A history entry that the threads of a group update at once
//

struct SharedI16
{
    std::atomic<int16_t> value{0};

    operator int16_t() const { return value.load(std::memory_order_relaxed); }
    SharedI16 & operator=(int16_t v) { value.store(v, std::memory_order_relaxed); return *this; }
};

static_assert(sizeof(SharedI16) == sizeof(int16_t) && std::atomic<int16_t>::is_always_lock_free);

//
//  Histories shared by the threads of one group of cpus
//

struct HistoryGroup
{
    explicit HistoryGroup(unsigned int threads);
    void clearHistory();

    static constexpr int s_correctionBits  = 16;
    static constexpr int s_pawnHistoryBits = 11;

    int correctionBits;
    int pawnHistoryBits;
    std::unique_ptr<SharedI16[]> correction;                          // pawn [2][n], minor [2][n], non-pawn [4][n], interleaved
    std::unique_ptr<SharedI16[][64][14][64]> continuationCorrection;  // [14]
    std::unique_ptr<SharedI16[][14][64]> pawnHistory;                 // [1 << pawnHistoryBits]
};

const int MIN_LEVEL = 0;
const int MAX_LEVEL = 20;
const int DEFAULT_LEVEL = MAX_LEVEL;
const int MEDIUM_LEVEL = MAX_LEVEL / 2;

const U8 TERMINATED_BY_USER		= 0x01;
const U8 TERMINATED_BY_LIMIT	= 0x02;
const U8 SEARCH_TERMINATED		= TERMINATED_BY_USER | TERMINATED_BY_LIMIT;

const U8 MODE_PLAY    = 0x04;
const U8 MODE_ANALYZE = 0x08;
const U8 MODE_SILENT  = 0x10;

#define isCheckMateScore(score)        ((score) <= -CHECKMATE_SCORE + 50|| \
                                        (score) >=  CHECKMATE_SCORE - 50)

#define MATED_IN_MAX (MAX_PLY - CHECKMATE_SCORE)

struct HelperSearch;

class Search
{
    friend class History;
    friend class MoveEval;
    friend class GenWorker;
#if defined(UNIT_TEST)
    friend struct HistoryTestAccess;
    friend struct TimeTestAccess;
#endif

public:
    Search();
    ~Search();
    Search(const Search&) = delete;
    Search& operator=(const Search&) = delete;

protected:
    explicit Search(bool ownHistories);

public:
    uint64_t startSearch(Time time, int depth, bool ponder, bool bench = false);
    void setInitial();
    void clearHistory();
    void clearKillers();
    void clearStacks();
    void setTime(Time time) {m_time = time;}
    void setThreadCount(unsigned int threads, bool rebuild = false);
    unsigned int getThreadsCount();
    void setSyzygyDepth(int depth);
    void setPonderHit();
    void waitForSearch() {std::unique_lock<std::mutex> lk(m_readyMutex);}
    void startPrincipalSearch(Time time, bool ponder);
    void stopPrincipalSearch();
    void isReady();
    void stopAndWait();
    void setLevel(int level);
    bool setFEN(const std::string& fen);
    bool setInitialPosition();
    bool makeMove(Move mv);
    bool isGameOver(Position & pos, std::string & result, std::string & comment, Move & bestMove, int & legalMoves);
private:
    void startWorkerThreads(Time time);
    void stopWorkerThreads();
    void pickBestThread();
    void lazySmpSearcher();
    void indicateWorkersStop();
#if defined (SYZYGY_SUPPORT)
    Move tableBaseRootSearch(EVAL & tbScore);
#endif
    HOT_FUNCTION EVAL abSearch(EVAL alpha, EVAL beta, int depth, int ply, bool isNull, bool rootNode, bool cutNode, Move skipMove = 0);
    HOT_FUNCTION EVAL qSearch(EVAL alpha, EVAL beta, int ply, int depth, bool isNull = false);
    FORCE_INLINE int extensionRequired(bool inCheck, bool onPV, int cmhistory, int fmhistory)
    {
        if (!onPV && cmhistory >= 10370 && fmhistory >= 10370)
            return 1;
        else if (inCheck)
            return 1;
        return 0;
    }
    bool ProbeHash(TEntry & hentry, U64 hash);
    Move ponderFromHash(Move best);
    HOT_FUNCTION int correctionValue(int ply) const;
    EVAL correctedStaticEval(EVAL eval, int ply) const;
    HOT_FUNCTION void updateCorrectionHistory(int ply, int bonus);
    void useHistoryGroup(HistoryGroup & group);

    FORCE_INLINE int correctionIndex(U64 key) const {
        return static_cast<int>((key * 0x9E3779B97F4A7C15ull) >> m_correctionShift);
    }

    FORCE_INLINE int pawnHistoryIndex(U64 key) const {
        return static_cast<int>((key * 0x9E3779B97F4A7C15ull) >> m_pawnHistoryShift);
    }

    FORCE_INLINE SharedI16 & pawnCorrection(COLOR side) const {
        return m_pawnCorrection[2 * correctionIndex(m_position.pawnHash()) + side];
    }

    FORCE_INLINE SharedI16 & minorCorrection(COLOR side) const {
        return m_minorCorrection[2 * correctionIndex(m_position.minorHash()) + side];
    }

    FORCE_INLINE SharedI16 & nonPawnCorrection(COLOR side, COLOR colour) const {
        return m_nonPawnCorrection[4 * correctionIndex(m_position.nonPawnHash(colour)) + 2 * side + colour];
    }

    FORCE_INLINE void prefetchCorrection() {
        const COLOR side = m_position.Side();

        prefetch(&pawnCorrection(side));
        prefetch(&minorCorrection(side));
        prefetch(&nonPawnCorrection(side, WHITE));
        prefetch(&nonPawnCorrection(side, BLACK));
    }
    void printPV(const Position& pos, int iter, int selDepth, EVAL score, U8 type, const Move* pv, int pvSize, Move mv, uint64_t sumNodes, uint64_t sumHits, uint64_t nps);
    HOT_FUNCTION bool isDraw();

    FORCE_INLINE bool checkLimits();
    void releaseHelperThreads();
    void waitUntilCompletion();
    void takePonderHit();

private:
    NODES m_nodes;
    NODES m_tbHits;
    NODES m_limitCheck;
    U32 m_t0;
    std::atomic<U8> m_flags;
    int m_depth;
    int m_syzygyDepth;
    int m_selDepth;
    MoveList m_lists[MAX_PLY];
    MoveList m_singularLists[MAX_PLY];  // excluded search runs at the parent's ply
    int m_singularPly = -1;             // every frame at that ply uses the parallel list
    int m_nmpMinPly = 0;
    Move m_pv[MAX_PLY][MAX_PLY];
    int m_pvSize[MAX_PLY];
    Move m_pvPrev[MAX_PLY][MAX_PLY];
    int m_pvSizePrev[MAX_PLY];
    Move m_killerMoves[MAX_PLY][2];
    bool m_ttPvStack[MAX_PLY];          // per-ply pv flag, carried into the transposition table
    Move m_counterTable[14][64] = {};   // refutation move of the previous [piece][to]
    int16_t m_history[2][64][64][4];
    SharedI16 (*m_pawnHistory)[14][64] = nullptr;
    int16_t * m_quietHistoryStack[MAX_PLY + 4] = {};
    int m_moveCountStack[MAX_PLY + 4] = {};   // 1-based place of the move made at a ply among its legal moves
    int m_statScoreStack[MAX_PLY + 4] = {};   // history sum of the quiet move made at a ply, as LMR reads it
    int16_t m_captureHistory[14][64][14];   // [piece][to][captured] of captures and promotions
    Move m_moveStack[MAX_PLY + 4];
    PIECE m_pieceStack[MAX_PLY + 4];
    EVAL m_evalStack[MAX_PLY + 4];      // corrected, what search works with
    EVAL m_rawEvalStack[MAX_PLY + 4];   // uncorrected, what a null move child derives its own from
    int16_t m_followTable[2][14][64][14][64];
    static constexpr int m_lmrScale = 1024;
    int m_logLMRTable[64][64];
    Time m_time, m_ponderTime;
    std::unique_ptr<SearchThread> m_principalThread;
    std::mutex m_readyMutex;
    std::unique_ptr<Evaluator> m_evaluator;

    static constexpr int m_correctionHistoryLimit = 1024;

    static constexpr int s_pawnWeight         = 9042;
    static constexpr int s_minorWeight        = 2568;
    static constexpr int s_nonPawnWhiteWeight = 6583;
    static constexpr int s_nonPawnBlackWeight = 9509;
    static constexpr int s_cont2Weight        = 10287;
    static constexpr int s_cont4Weight        = 2129;
    static constexpr int s_noPrevMoveBias     = 150033;
    static constexpr int s_correctionGrain    = 294912;

    SharedI16 * m_pawnCorrection = nullptr;
    SharedI16 * m_minorCorrection = nullptr;
    SharedI16 * m_nonPawnCorrection = nullptr;
    SharedI16 (*m_continuationCorrection)[64][14][64] = nullptr;
    int m_correctionShift = 64 - HistoryGroup::s_correctionBits;
    int m_pawnHistoryShift = 64 - HistoryGroup::s_pawnHistoryBits;
    std::vector<std::unique_ptr<HistoryGroup>> m_historyGroups;

public:
    bool m_principalSearcher;
    Position m_position;

private:
    bool getIsLazySmpWork() {return (m_lazyDepth > 0);}
    void resetLazySmpWork() {m_lazyDepth = 0;}
    unsigned int m_thc;
    std::unique_ptr<SearchThread[]> m_threads;
    HelperSearch * m_threadParams;
    std::condition_variable m_lazycv;
    std::atomic<int> m_lazyDepth;
    std::atomic<bool> m_smpThreadExit;
    std::atomic<bool> m_stopRequested;
    bool m_lazyPonder;
    static constexpr int m_lmpDepth = 8;
    static constexpr int m_lmpPruningTable[2][9] =
    {
        {  0,  3,  3,  2,  5,  9, 14, 19, 27 },
        {  0,  5,  8,  7, 11, 18, 25, 34, 45 },
    };
    static constexpr int m_cmpDepth[]        = { 1, 1           };
    static constexpr int m_cmpHistoryLimit[] = { -1985, -725    };
    static constexpr int m_fmpDepth[]        = { 1, 1           };
    static constexpr int m_fmpHistoryLimit[] = { -2216, -4845   };
    static constexpr int m_fpHistoryLimit[]  = { 10771, 5147    };
    bool m_terminateSmp;
    int m_level;
    U32 m_hitTime;
    std::atomic<bool> m_ponderHit;
    EVAL m_score;
    EVAL m_pvScore;                     // score, bound, depth and seldepth of the root search that gave m_pvPrev
    U8 m_pvType;
    int m_pvDepth;
    int m_pvSelDepth;
    Move m_best,
         m_ponder;
    NODES m_rootMoveNodes[64][64];
    int m_bestMoveChanges;
    TimeFactor m_timeFactor;
};

struct HelperSearch : Search
{
    HelperSearch() : Search(false) {}

    char m_gap[2 * 1024 * 1024];
};

#endif
