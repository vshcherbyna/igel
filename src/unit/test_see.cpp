/*
*  Igel - a UCI chess playing engine derived from GreKo 2018.01
*
*  Copyright (C) 2018-2026 Volodymyr Shcherbyna <volodymyr@shcherbyna.com>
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

#include "../bitboards.h"
#include "../moveeval.h"
#include "../moves.h"
#include "../notation.h"
#include "../search.h"
#include <gtest/gtest.h>
#include <memory>

namespace unit
{

namespace
{

//
//  After 1...Rxf8 the rook on g1 pins the knight on g5, which therefore cannot take on h7:
//  2.Qxh7 wins a pawn and mates
//

const char * PINNED_RECAPTURER = "5rk1/7p/7K/6n1/8/3Q4/2B5/6R1 w - - 0 2";

//
//  After 1...Rf8 the rook pins the bishop on f6 to its king, yet the bishop still guards g7,
//  so the king cannot take a queen there: 2.Qxg7 wins a pawn and mates
//

const char * PINNED_GUARD = "5r1k/6p1/5B2/8/6Q1/8/8/5K2 w - - 1 2";

//
//  After 1.d4+ exd3 the knight guards d4, but nothing takes back on d3
//

const char * EN_PASSANT_LOSS = "8/8/8/4k3/4p3/1N6/3P4/K7 w - - 0 1";

//
//  The bishop on f1 takes back on d3
//

const char * EN_PASSANT_RECAPTURE = "8/8/8/4k3/4p3/1N6/3P4/K4B2 w - - 0 1";

//
//  The rook on e1 pins the pawn on e4, which therefore cannot take en passant
//

const char * EN_PASSANT_PINNED = "8/8/8/4k3/4p3/1N6/3P4/K3R3 w - - 0 1";

//
//  The bishop on f1 guards d3, but nothing guards d4 against the king
//

const char * UNGUARDED_PUSH = "8/8/8/4k3/4p3/8/3P4/K4B2 w - - 0 1";

//
//  The rook on e1 pins the pawn on e4, and the knight on b4 attacks d3 but cannot take en passant
//

const char * EN_PASSANT_PAWNS_ONLY = "8/4K3/8/1B2k3/1nP1p3/1N6/3P4/4RR2 w - - 1 2";

//
//  1.d4 uncovers the bishop on c1, so cxd3 would leave the king in check
//

const char * EN_PASSANT_IN_CHECK = "8/8/8/5p2/2p2k1K/2N2p2/3P4/2B5 w - - 0 1";

//
//  After 1.d4 cxd3 the pawn on d3 shields the king from the rook, and the knight on b4 guards it
//

const char * EN_PASSANT_SHIELD = "3k4/8/8/8/1np5/8/3P4/3R3K w - - 0 1";

//
//  After 1.d4+ exd3 Qxd3 loses the queen to the rook, but the king takes back safely
//

const char * EN_PASSANT_KING = "8/8/8/4k3/4p3/rQ2K3/3P4/4R3 w - - 0 1";

//
//  The same with a knight on b4, which guards d3 against the king
//

const char * EN_PASSANT_KING_GUARDED = "8/8/8/4k3/1n2p3/rQ2K3/3P4/4R3 w - - 0 1";

std::unique_ptr<Search> searchAt(const char * fen) {
    InitBitboards();
    Position::InitHashNumbers();

    auto search = std::make_unique<Search>();
    search->clearHistory();
    search->clearKillers();
    search->clearStacks();
    EXPECT_TRUE(search->setFEN(fen));

    return search;
}

Move moveOf(Search & search, const char * move) {
    Move mv = StrToMove(move, search.m_position);
    EXPECT_TRUE(mv != 0) << "illegal move " << move;
    return mv;
}

}

TEST(StaticExchange, APinnedPieceDoesNotRecapture) {
    auto search = searchAt(PINNED_RECAPTURER);
    EXPECT_EQ(VAL_P, MoveEval::SEE(search.get(), moveOf(*search, "d3h7")));
}

TEST(StaticExchange, APinnedPieceStillGuardsTheSquareAgainstTheKing) {
    auto search = searchAt(PINNED_GUARD);
    EXPECT_EQ(VAL_P, MoveEval::SEE(search.get(), moveOf(*search, "g4g7")));
}

TEST(StaticExchange, ADoublePushCanLoseThePawnEnPassant) {
    auto search = searchAt(EN_PASSANT_LOSS);
    EXPECT_EQ(-VAL_P, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, AnEnPassantCaptureCanBeTakenBack) {
    auto search = searchAt(EN_PASSANT_RECAPTURE);
    EXPECT_EQ(0, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, APinnedPawnDoesNotTakeEnPassant) {
    auto search = searchAt(EN_PASSANT_PINNED);
    EXPECT_EQ(0, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, ADoublePushCanLoseThePawnWhereItLands) {
    auto search = searchAt(UNGUARDED_PUSH);
    EXPECT_EQ(-VAL_P, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, OnlyAPawnTakesEnPassant) {
    auto search = searchAt(EN_PASSANT_PAWNS_ONLY);
    EXPECT_EQ(0, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, AnEnPassantCaptureCannotLeaveTheKingInCheck) {
    auto search = searchAt(EN_PASSANT_IN_CHECK);
    EXPECT_EQ(0, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, AnEnPassantCaptureCanShieldTheKing) {
    auto search = searchAt(EN_PASSANT_SHIELD);
    EXPECT_EQ(-VAL_P, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, TheKingTakesBackBeforeTheQueen) {
    auto search = searchAt(EN_PASSANT_KING);
    EXPECT_EQ(0, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

TEST(StaticExchange, TheKingDoesNotTakeBackOnAGuardedSquare) {
    auto search = searchAt(EN_PASSANT_KING_GUARDED);
    EXPECT_EQ(-VAL_P, MoveEval::SEE(search.get(), moveOf(*search, "d2d4")));
}

}
