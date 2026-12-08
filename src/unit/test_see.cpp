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

}
