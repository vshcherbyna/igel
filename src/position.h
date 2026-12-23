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

#ifndef POSITION_H
#define POSITION_H

#include "bitboards.h"
#include "nnue.h"

#if defined(_MSC_VER)
#define FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define FORCE_INLINE inline __attribute__((always_inline))
#else
#define FORCE_INLINE inline
#endif

#define STD_POSITION "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

enum
{
    KINGSIDE = 0,
    QUEENSIDE = 1
};

// [color][flank]
const U8 CASTLINGS[2][2] =
{
    { 0x01, 0x02 },
    { 0x10, 0x20 }
};

class Move
{
public:
    static const U32 CASTLING_FLAG = 1u << 24;

    Move() : m_data(0) {}
    Move(U32 x) : m_data(x) {}

    Move(U32 from, U32 to, U32 piece) :
        m_data(from | (to << 6) | (piece << 20)) {}
    Move(U32 from, U32 to, U32 piece, U32 captured) :
        m_data(from | (to << 6) | (piece << 20) | (captured << 16)) {}
    Move(U32 from, U32 to, U32 piece, U32 captured, U32 promotion) :
        m_data(from | (to << 6) | (piece << 20) | (captured << 16) | (promotion << 12)) {}

    static Move Castling(U32 from, U32 to, U32 piece) {
        Move m;
        m.m_data = from | (to << 6) | (piece << 20) | CASTLING_FLAG;
        return m;
    }

    FLD From() const { return m_data & 0x3f; }
    FLD To() const { return (m_data >> 6) & 0x3f; }
    FLD Piece() const { return (m_data >> 20) & 0x0f; }
    FLD Captured() const { return (m_data >> 16) & 0x0f; }
    FLD Promotion() const { return (m_data >> 12) & 0x0f; }
    bool IsCastling() const { return (m_data & CASTLING_FLAG) != 0; }
    inline void reset() { m_data = 0; }
    operator U32() const { return m_data; }

private:
    U32 m_data;
};

#if !defined(PURE_HCE)
struct alignas(CACHE_LINE) Accumulator {
    std::int16_t accumulation[2][1024];
    std::int32_t psqtAccumulation[2][8];
    int score;
    bool computed_accumulation[2];
    bool computed_score;
};
#endif

struct Undo
{
    U8   m_castlings;
    FLD  m_ep;
    int  m_fifty;
    U64  m_hash;
    Move m_mv;
    signed char m_inCheck;

#if !defined(PURE_HCE)
    Accumulator accumulator;
    DirtyPiece dirtyPiece;
    DirtyThreats dirtyThreats;
#endif
    Undo* previous;

    void reset()
    {
        m_castlings = 0;
        m_ep        = 0;
        m_fifty     = 0;
        m_hash      = 0;

        m_mv.reset();
        m_inCheck = -1;

#if !defined(PURE_HCE)
        std::memset(&accumulator.accumulation,     0, sizeof(accumulator.accumulation));
        std::memset(&accumulator.psqtAccumulation, 0, sizeof(accumulator.psqtAccumulation));

        accumulator.score                        = 0;
        accumulator.computed_accumulation[WHITE] = false;
        accumulator.computed_accumulation[BLACK] = false;
        accumulator.computed_score               = false;

        dirtyPiece.dirty_num  = 0;
        dirtyPiece.pieceId[0] = PIECE_ID_ZERO;
        dirtyPiece.pieceId[1] = PIECE_ID_ZERO;

        dirtyThreats.clear();

        for (unsigned int i = 0; i < sizeof(dirtyPiece.old_piece) / sizeof(ExtPieceSquare); ++i)
            for (unsigned int j = 0; j < sizeof(dirtyPiece.old_piece[i].from) / sizeof(PieceSquare); ++j)
                dirtyPiece.old_piece[i].from[j] = PS_NONE;

        for (unsigned int i = 0; i < sizeof(dirtyPiece.new_piece) / sizeof(ExtPieceSquare); ++i)
            for (unsigned int j = 0; j < sizeof(dirtyPiece.new_piece[i].from) / sizeof(PieceSquare); ++j)
                dirtyPiece.new_piece[i].from[j] = PS_NONE;
#endif

        previous = nullptr;
    }
};

class Position
{
public:
    U64    Bits(PIECE p) const { return m_bits[p]; }
    U64    BitsAll(COLOR side) const { return m_bitsAll[side]; }
    U64    BitsAll() const { return m_bitsAll[WHITE] | m_bitsAll[BLACK]; }
    U8     Castlings() const { return m_castlings; }
    FLD    CastlingRookSq(COLOR side, U8 flank) const { return m_castlingRookSq[side][flank]; }
    HOT_FUNCTION bool   CanCastle(COLOR side, U8 flank) const;
    int    Count(PIECE p) const { return m_count[p]; }
    FLD    EP() const { return m_ep; }
    std::string FEN() const;
    int    Fifty() const { return m_fifty; }

    FORCE_INLINE U64 GetAttacks(FLD to, COLOR side, U64 occ) const {
        U64 att = 0;

        att |= BB_PAWN_ATTACKS[to][side ^ 1] & Bits(PW | side);
        att |= BB_KNIGHT_ATTACKS[to] & Bits(NW | side);
        att |= BB_KING_ATTACKS[to] & Bits(KW | side);
        att |= BishopAttacks(to, occ) & (Bits(BW | side) | Bits(QW | side));
        att |= RookAttacks(to, occ) & (Bits(RW | side) | Bits(QW | side));
        return att;
    }

    FORCE_INLINE U64 Hash() const { return m_hash ^ s_hashSide[m_side] ^ s_hashCastlings[m_castlings] ^ s_hashEP[m_ep]; }

    FORCE_INLINE U64 repetitionHash() const { return m_ep == NF || canTakeEnPassant() ? Hash() : Hash() ^ s_hashEP[m_ep] ^ s_hashEP[NF]; } // an en passant square counts only if a pawn can take there

    FORCE_INLINE U64 HashAfter(Move mv) const {
        const FLD   from      = mv.From();
        const FLD   to        = mv.To();
        const PIECE piece     = mv.Piece();
        const PIECE captured  = mv.Captured();
        const PIECE promotion = mv.Promotion();

        U64 hash = m_hash ^ s_hash[from][piece] ^ s_hash[to][promotion ? promotion : piece];

        if (captured)
            hash ^= s_hash[to == m_ep ? to + 8 - 16 * m_side : to][captured];

        const bool doublePush = (piece == PW || piece == PB) && int(to) - int(from) == -16 + 32 * m_side;
        const FLD  ep         = doublePush ? FLD(from - 8 + 16 * m_side) : FLD(NF);

        return hash ^ s_hashSide[m_side ^ 1] ^ s_hashCastlings[m_castlings & m_castlingRightsMask[from] & m_castlingRightsMask[to]] ^ s_hashEP[ep];
    }

    U64    pawnHash() const { return m_pawnHash; }
    U64    minorHash() const { return m_minorHash; }
    U64    nonPawnHash(COLOR side) const { return m_nonPawnHash[side]; }
    bool   InCheck() const {
        if (m_state->m_inCheck < 0)
            m_state->m_inCheck = IsAttacked(King(m_side), m_side ^ 1);
        return m_state->m_inCheck;
    }
    HOT_FUNCTION bool   IsAttacked(FLD f, COLOR side) const;
    FLD    King(COLOR side) const { return m_Kings[side]; }
    Move   LastMove() const { return (m_undoSize > 0)? m_undos[m_undoSize - 1].m_mv : Move(); }
    HOT_FUNCTION bool   MakeMove(Move mv);
    HOT_FUNCTION void   MakeNullMove();
    int    MatIndex(COLOR side) const { return m_matIndex[side]; }
    int    Ply() const { return m_ply; }
    void   Print() const;
    int    Repetitions() const;
    bool   isDrawByRepetition() const;
    bool   isInsufficientMaterial() const;
    void   setSearchRoot() { m_searchRoot = m_undoSize; }
    bool   SetFEN(const std::string& fen);
    void   SetInitial();
    COLOR  Side() const { return m_side; }
    Color  side_to_move() const{ return m_side; }
    HOT_FUNCTION void   UnmakeMove();
    void   UnmakeNullMove();
    bool   isInitialPosition();
    const PIECE& operator[] (FLD f) const { return m_board[f]; }
    static void  InitHashNumbers();
    bool NonPawnMaterial();
    EVAL nonPawnMaterial();
    EVAL nonPawnMaterial(COLOR side);
    Move getRandomMove();

    Undo * state() const { return m_state; }
    Undo * m_state;
#if !defined(PURE_HCE)
    const EvalList * eval_list() const;
    inline PieceId piece_id_on(Square sq) const;
    std::uint32_t getActiveIndexes(COLOR c, std::uint32_t indexes[]);
    HOT_FUNCTION std::pair<std::uint32_t, std::uint32_t> getChangedIndexes(COLOR c, const DirtyPiece & dp, std::uint32_t added[], std::uint32_t removed[]);
    inline std::uint32_t makeIndex(Square sq_k, Square sq, Piece p, COLOR c);
#endif

private:
    void Clear();
    HOT_FUNCTION void Put(FLD f, PIECE p, DirtyThreats * threats = nullptr);
    void Put(FLD f, PIECE p, PieceId & next_piece_id);
    HOT_FUNCTION void Remove(FLD f, DirtyThreats * threats = nullptr);
    void MovePiece(PIECE p, FLD from, FLD to, DirtyThreats * threats = nullptr);
    void updateCorrectionHashes(PIECE p, FLD f);
    bool canTakeEnPassant() const;

    template <bool Discovered = true>
    HOT_FUNCTION void updateThreats(PIECE p, bool placing, FLD f, DirtyThreats * threats, U64 moveMask = ~0ull) const;

    static U64 s_hash[64][14];
    static U64 s_hashSide[2];
    static U64 s_hashCastlings[256];
    static U64 s_hashEP[256];

    static const int s_matIndexDelta[14];

    U64   m_bits[14];
    U64   m_bitsAll[2];
    PIECE m_board[64];
    U8    m_castlings;
    FLD   m_castlingRookSq[2][2];
    U8    m_castlingRightsMask[64];
    int   m_count[14];
    FLD   m_ep;
    int   m_fifty;
    U64   m_hash;
    U64   m_pawnHash;
    U64   m_minorHash;
    U64   m_nonPawnHash[2];
    FLD   m_Kings[2];
    int   m_matIndex[2];
    int   m_ply;
    COLOR m_side;

    enum { MAX_UNDO = 2048 };
    Undo m_undos[MAX_UNDO];
    int m_undoSize;
    int m_searchRoot;
    bool m_initialPosition;
#if !defined(PURE_HCE)
    EvalList evalList;
#endif
};

const FLD AX[2] = { A1, A8 };
const FLD BX[2] = { B1, B8 };
const FLD CX[2] = { C1, C8 };
const FLD DX[2] = { D1, D8 };
const FLD EX[2] = { E1, E8 };
const FLD FX[2] = { F1, F8 };
const FLD GX[2] = { G1, G8 };
const FLD HX[2] = { H1, H8 };

extern const Move MOVE_O_O[2];
extern const Move MOVE_O_O_O[2];

extern bool g_uci_chess960;

const FLD FLIP[2][64] =
{
    {
        A8, B8, C8, D8, E8, F8, G8, H8,
        A7, B7, C7, D7, E7, F7, G7, H7,
        A6, B6, C6, D6, E6, F6, G6, H6,
        A5, B5, C5, D5, E5, F5, G5, H5,
        A4, B4, C4, D4, E4, F4, G4, H4,
        A3, B3, C3, D3, E3, F3, G3, H3,
        A2, B2, C2, D2, E2, F2, G2, H2,
        A1, B1, C1, D1, E1, F1, G1, H1
    },

    {
        A1, B1, C1, D1, E1, F1, G1, H1,
        A2, B2, C2, D2, E2, F2, G2, H2,
        A3, B3, C3, D3, E3, F3, G3, H3,
        A4, B4, C4, D4, E4, F4, G4, H4,
        A5, B5, C5, D5, E5, F5, G5, H5,
        A6, B6, C6, D6, E6, F6, G6, H6,
        A7, B7, C7, D7, E7, F7, G7, H7,
        A8, B8, C8, D8, E8, F8, G8, H8
    }
};

#endif
