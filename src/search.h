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
#include "tune.h"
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
    void initLmrTable();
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
        if (!onPV && cmhistory >= s_histExtLimit && fmhistory >= s_histExtLimit)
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
    int m_lmrTableBase    = -1;
    int m_lmrTableDivisor = -1;
    Time m_time, m_ponderTime;
    std::unique_ptr<SearchThread> m_principalThread;
    std::mutex m_readyMutex;
    std::unique_ptr<Evaluator> m_evaluator;

    static constexpr int m_correctionHistoryLimit = 1024;

    static constexpr int s_noPrevMoveBias     = 150033;
    static constexpr int s_correctionGrain    = 294912;

    TUNABLE(s_histBonusQuad,        "HistBonusQuad",             74,     16,   192,    6.00, 0.0020);
    TUNABLE(s_histBonusBase,        "HistBonusBase",             12,    -16,   128,    4.00, 0.0020);
    TUNABLE(s_histMalusQuad,        "HistMalusQuad",             54,     16,   192,    6.00, 0.0020);
    TUNABLE(s_histMalusBase,        "HistMalusBase",              9,    -16,   128,    4.00, 0.0020);
    TUNABLE(s_captBonusScale,       "CaptBonusScale",          1024,    256,  2048,  100.00, 0.0020);
    TUNABLE(s_captMalusScale,       "CaptMalusScale",          1024,    256,  2048,  100.00, 0.0020);
    TUNABLE(s_staticHistMul,        "StaticHistMul",             18,      0,    64,    2.00, 0.0020);
    TUNABLE(s_staticHistClamp,      "StaticHistClamp",           34,      4,    96,    3.00, 0.0020);
    TUNABLE(s_pawnMalusMul,         "PawnMalusMul",             239,      0,  1024,   32.00, 0.0020);
    TUNABLE(s_histExtLimit,         "HistExtLimit",           10632,   4000, 16000,  500.00, 0.0020);

    TUNABLE(s_priorBase,            "PriorBase",               -235,   -800,   200,   40.00, 0.0020);
    TUNABLE(s_priorStatDivisor,     "PriorStatDivisor",          80,     20,   320,   10.00, 0.0020);
    TUNABLE(s_priorDepthMul,        "PriorDepthMul",             59,      0,   200,    8.00, 0.0020);
    TUNABLE(s_priorDepthMax,        "PriorDepthMax",            431,    100,  1000,   50.00, 0.0020);
    TUNABLE(s_priorMoveCount,       "PriorMoveCount",           200,      0,   600,   60.00, 0.0020);
    TUNABLE(s_priorMoveLimit,       "PriorMoveLimit",             8,      0,    40,    2.00, 0.0020);
    TUNABLE(s_priorStaticBonus,     "PriorStaticBonus",         152,      0,   500,   30.00, 0.0020);
    TUNABLE(s_priorStaticMargin,    "PriorStaticMargin",         53,      0,   250,   12.00, 0.0020);
    TUNABLE(s_priorParentBonus,     "PriorParentBonus",         153,      0,   500,   30.00, 0.0020);
    TUNABLE(s_priorParentMargin,    "PriorParentMargin",         31,    -60,   250,   12.00, 0.0020);
    TUNABLE(s_priorCmScale,         "PriorCmScale",            1024,      0,  3072,  150.00, 0.0020);
    TUNABLE(s_priorFmScale,         "PriorFmScale",            1024,      0,  3072,  150.00, 0.0020);
    TUNABLE(s_priorPawnScale,       "PriorPawnScale",          1024,      0,  6144,  300.00, 0.0020);

    TUNABLE(s_pawnOrderBase,        "PawnOrderBase",           4096,      0, 16384,  600.00, 0.0020);
    TUNABLE(s_pawnOrderGood,        "PawnOrderGood",            512,      0,  2048,   80.00, 0.0020);
    TUNABLE(s_pawnOrderBad,         "PawnOrderBad",            2048,      0,  6144,  400.00, 0.0020);
    TUNABLE(s_orderCmWeight,        "OrderCmWeight",            987,    256,  2048,   64.00, 0.0020);
    TUNABLE(s_orderFmWeight,        "OrderFmWeight",           1032,    256,  2048,   64.00, 0.0020);
    TUNABLE(s_checkOrderBonus,      "CheckOrderBonus",        16384,      0, 49152, 2000.00, 0.0020);
    TUNABLE(s_captOrderWeight,      "CaptOrderWeight",           65,      0,   192,   12.00, 0.0020);
    TUNABLE(s_seeKnight,            "SeeKnight",                310,    200,   500,   15.00, 0.0020);
    TUNABLE(s_seeBishop,            "SeeBishop",                330,    200,   500,   15.00, 0.0020);
    TUNABLE(s_seeRook,              "SeeRook",                  500,    350,   900,   30.00, 0.0020);
    TUNABLE(s_seeQueen,             "SeeQueen",                1000,    700,  1800,   60.00, 0.0020);

    TUNABLE(s_razoringMargin,       "RazoringMargin",           127,     50,   400,    9.60, 0.0020);
    TUNABLE(s_staticNmpMargin,      "StaticNmpMargin",           53,     15,   150,    4.80, 0.0020);
    TUNABLE(s_staticNmpImproving,   "StaticNmpImproving",        53,      0,   200,    8.00, 0.0020);
    TUNABLE(s_nmpBase,              "NmpBase",                 3515,   1536,  5376,  192.00, 0.0020);
    TUNABLE(s_nmpDepthMul,          "NmpDepthMul",              133,     48,   256,   12.00, 0.0020);
    TUNABLE(s_nmpEvalDivisor,       "NmpEvalDivisor",            96,     40,   300,    7.20, 0.0020);
    TUNABLE(s_nmpEvalMax,           "NmpEvalMax",                 3,      0,     8,    0.25, 0.0080);
    TUNABLE(s_probcutMargin,        "ProbcutMargin",            100,     40,   300,    9.00, 0.0020);
    TUNABLE(s_futilityBase,         "FutilityBase",              18,   -100,   300,   12.00, 0.0020);
    TUNABLE(s_futilityMargin,       "FutilityMargin",            80,     30,   250,    7.20, 0.0020);
    TUNABLE(s_futilityHistLimit,    "FutilityHistLimit",      12308,      0, 40000,  900.00, 0.0020);
    TUNABLE(s_futilityHistLimitImp, "FutilityHistLimitImp",    5432,  -4000, 30000,  600.00, 0.0020);
    TUNABLE(s_cmpLimit,             "CmpLimit",               -1158,  -6000,  2000,  250.00, 0.0020);
    TUNABLE(s_cmpLimitImp,          "CmpLimitImp",             -868,  -6000,  2000,  250.00, 0.0020);
    TUNABLE(s_fmpLimit,             "FmpLimit",               -2307,  -8000,  2000,  375.00, 0.0020);
    TUNABLE(s_fmpLimitImp,          "FmpLimitImp",            -3995, -12000,     0,  450.00, 0.0020);
    TUNABLE(s_seeQuietMargin,       "SeeQuietMargin",           -57,   -150,     0,    4.00, 0.0020);
    TUNABLE(s_seeNoisyMargin,       "SeeNoisyMargin",          -208,   -640,     0,   16.00, 0.0020);
    TUNABLE(s_singularBetaScale,    "SingularBetaScale",        141,     25,   400,   18.00, 0.0020);
    TUNABLE(s_singularDoubleMargin, "SingularDoubleMargin",      53,      0,   200,    9.00, 0.0020);
    TUNABLE(s_deeperMargin,         "DeeperMargin",              40,      0,   200,    9.00, 0.0020);
    TUNABLE(s_deeperDepthScale,     "DeeperDepthScale",         164,      0,   800,   36.00, 0.0020);
    TUNABLE(s_shallowerMargin,      "ShallowerMargin",           18,      0,    80,    3.60, 0.0020);
    TUNABLE(s_aspWindow,            "AspWindow",                  8,      2,    40,    1.20, 0.0020);
    TUNABLE(s_aspGrowthScale,       "AspGrowthScale",           479,     64,  2048,   40.00, 0.0020);

    TUNABLE(s_lmpCount1,            "LmpCount1",                  1,      0,     8,    0.25, 0.0080);
    TUNABLE(s_lmpCount2,            "LmpCount2",                  2,      0,    12,    0.25, 0.0080);
    TUNABLE(s_lmpCount1Imp,         "LmpCount1Imp",               5,      0,    16,    0.25, 0.0080);
    TUNABLE(s_lmpCount2Imp,         "LmpCount2Imp",               7,      0,    20,    0.25, 0.0080);
    TUNABLE(s_lmpScale,             "LmpScale",                1024,    512,  1792,   64.00, 0.0020);
    TUNABLE(s_lmpScaleImp,          "LmpScaleImp",             1024,    512,  1792,   96.00, 0.0020);

    TUNABLE(s_razoringDepth,        "RazoringDepth",              2,      0,     6,    0.25, 0.0080);
    TUNABLE(s_staticNmpDepth,       "StaticNmpDepth",             8,      3,    14,    0.25, 0.0080);
    TUNABLE(s_nmpMinDepth,          "NmpMinDepth",                3,      1,     7,    0.25, 0.0080);
    TUNABLE(s_probcutDepth,         "ProbcutDepth",               5,      2,    10,    0.25, 0.0080);
    TUNABLE(s_probcutReduction,     "ProbcutReduction",           4,      2,     7,    0.25, 0.0080);
    TUNABLE(s_iirDepth,             "IirDepth",                   7,      3,    12,    0.25, 0.0080);
    TUNABLE(s_iirTtDepth,           "IirTtDepth",                 4,      1,     8,    0.25, 0.0080);
    TUNABLE(s_futilityDepth,        "FutilityDepth",              8,      3,    14,    0.25, 0.0080);
    TUNABLE(s_seePruneDepth,        "SeePruneDepth",              8,      3,    14,    0.25, 0.0080);
    TUNABLE(s_contPruneDepth,       "ContPruneDepth",             3,      0,     8,    0.25, 0.0080);
    TUNABLE(s_contPruneDepthImp,    "ContPruneDepthImp",          2,      0,     8,    0.25, 0.0080);
    TUNABLE(s_singularDepth,        "SingularDepth",              8,      6,    12,    0.25, 0.0080);
    TUNABLE(s_singularTtDepth,      "SingularTtDepth",            3,      1,     5,    0.25, 0.0080);

    TUNABLE(s_lmrBase,              "LmrBase",                 1037,      0,  2000,   75.00, 0.0020);
    TUNABLE(s_lmrDivisor,           "LmrDivisor",               227,    150,   400,   10.00, 0.0020);
    TUNABLE(s_lmrCutNode,           "LmrCutNode",              1223,      0,  3072,  100.00, 0.0020);
    TUNABLE(s_lmrTtCapture,         "LmrTtCapture",            1152,      0,  3072,  100.00, 0.0020);
    TUNABLE(s_lmrPv,                "LmrPv",                   2143,      0,  4096,  150.00, 0.0020);
    TUNABLE(s_lmrTtPv,              "LmrTtPv",                  469,      0,  2048,   64.00, 0.0020);
    TUNABLE(s_lmrImproving,         "LmrImproving",             435,      0,  2048,   64.00, 0.0020);
    TUNABLE(s_lmrCheck,             "LmrCheck",                 235,  -1024,  2048,  150.00, 0.0020);
    TUNABLE(s_lmrGivesCheck,        "LmrGivesCheck",            235,  -1024,  2048,  150.00, 0.0020);
    TUNABLE(s_lmrCorrScale,         "LmrCorrScale",            1033,      0,  4096,  200.00, 0.0020);
    TUNABLE(s_lmrKiller,            "LmrKiller",                708,   -512,  3072,  100.00, 0.0020);
    TUNABLE(s_lmrCmWeight,          "LmrCmWeight",             1024,      0,  3072,  150.00, 0.0020);
    TUNABLE(s_lmrFmWeight,          "LmrFmWeight",             1024,      0,  3072,  150.00, 0.0020);
    TUNABLE(s_lmrHistScale,         "LmrHistScale",             715,      0,  2048,   50.00, 0.0020);
    TUNABLE(s_lmrHistClamp,         "LmrHistClamp",             902,    128,  3072,  120.00, 0.0020);
    TUNABLE(s_lmrEvalGapMin,        "LmrEvalGapMin",             76,      0,   256,    9.60, 0.0020);
    TUNABLE(s_lmrEvalGapMax,        "LmrEvalGapMax",            103,      0,   256,    9.60, 0.0020);
    TUNABLE(s_lmrEvalGapScale,      "LmrEvalGapScale",         1255,      0,  4096,  100.00, 0.0020);
    TUNABLE(s_lmrNoisyBase,         "LmrNoisyBase",             628,  -1024,  3072,  150.00, 0.0020);
    TUNABLE(s_lmrGoodCapture,       "LmrGoodCapture",           333,   -512,  2048,   96.00, 0.0020);
    TUNABLE(s_lmrVictimScale,       "LmrVictimScale",          1156,      0,  3072,  150.00, 0.0020);
    TUNABLE(s_lmrCaptHistScale,     "LmrCaptHistScale",        1372,      0,  4096,  150.00, 0.0020);

    TUNABLE(s_pawnWeight,           "CorrPawnWeight",          8774,      0, 32768,  425.00, 0.0020);
    TUNABLE(s_minorWeight,          "CorrMinorWeight",         2480,      0, 32768,  125.00, 0.0020);
    TUNABLE(s_nonPawnWhiteWeight,   "CorrNonPawnWhiteWeight",  6981,      0, 32768,  316.00, 0.0020);
    TUNABLE(s_nonPawnBlackWeight,   "CorrNonPawnBlackWeight",  9776,      0, 32768,  476.00, 0.0020);
    TUNABLE(s_cont2Weight,          "CorrCont2Weight",         9524,      0, 32768,  462.00, 0.0020);
    TUNABLE(s_cont4Weight,          "CorrCont4Weight",         2259,      0, 16384,  118.00, 0.0020);
    TUNABLE(s_corrBonusBestMove,    "CorrBonusBestMove",        121,     16,   512,    8.00, 0.0020);
    TUNABLE(s_corrBonusFailLow,     "CorrBonusFailLow",         129,     16,   512,    8.00, 0.0020);
    TUNABLE(s_corrBonusMax,         "CorrBonusMax",             238,     32,   900,   13.00, 0.0020);

    TUNABLE(s_deepenShare,          "TimeDeepenShare",          512,    128,  1024,   60.00, 0.0020);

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
        {  0,  1,  2,  2,  5,  9, 13, 18, 25 },
        {  0,  5,  7,  8, 13, 21, 29, 39, 51 },
    };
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
