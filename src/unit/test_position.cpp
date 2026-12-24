/*
*  Igel - a UCI chess playing engine derived from GreKo 2018.01
*
*  Copyright (C) 2018-2026 Volodymyr Shcherbyna <volodymyr@shcherbyna.com>
*
*  Igel is free software: you can redistribute it and/or modify
*  it under the terms of the GNU General Public License as published by
*  the Free Software Foundation, either version 3 of the License, or
*  (at your option) any later version.
*/

#include "../bitboards.h"
#include "../moves.h"
#include "../notation.h"
#include "../position.h"
#include "../search.h"
#include <gtest/gtest.h>
#include <memory>

namespace unit
{

namespace
{

bool insufficientMaterialFromFen(const char* fen)
{
    auto pos = std::make_unique<Position>();
    EXPECT_TRUE(pos->SetFEN(fen));
    return pos->isInsufficientMaterial();
}

//
//  Pushes a pawn two squares, then repeats the position after the push twice
//

int repetitionsOfAPush(const char* fen, const char* push) {
    InitBitboards();
    Position::InitHashNumbers();

    auto pos = std::make_unique<Position>();
    EXPECT_TRUE(pos->SetFEN(fen));

    for (const auto move : { push, "a8b8", "b1a1", "b8a8", "a1b1", "a8b8", "b1a1", "b8a8", "a1b1" })
        EXPECT_TRUE(pos->MakeMove(StrToMove(move, *pos)));

    pos->setSearchRoot();
    EXPECT_EQ(pos->Repetitions() >= 3, pos->isDrawByRepetition());

    return pos->Repetitions();
}

//
//  Makes a null move after h2h3 and tells if the given moves then lead to a draw by repetition
//

bool repeatsAfterANullMove(std::initializer_list<const char*> moves) {
    InitBitboards();
    Position::InitHashNumbers();

    auto pos = std::make_unique<Position>();
    EXPECT_TRUE(pos->SetFEN("r5k1/8/8/8/8/8/7P/4K3 w - - 0 1"));

    pos->setSearchRoot();
    EXPECT_TRUE(pos->MakeMove(StrToMove("h2h3", *pos)));
    pos->MakeNullMove();

    for (const auto move : moves)
        EXPECT_TRUE(pos->MakeMove(StrToMove(move, *pos)));

    return pos->isDrawByRepetition();
}

}

TEST(InsufficientMaterial, DeadPositions)
{
    InitBitboards();
    Position::InitHashNumbers();

    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/8/8/8/8/8/K7 w - - 0 1"));
    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/8/8/2B5/8/8/K7 w - - 0 1"));
    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/8/8/3N4/8/8/K7 w - - 0 1"));
    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/2b5/8/8/5B2/8/K7 w - - 0 1"));
}

TEST(InsufficientMaterial, PotentialMatingMaterial)
{
    InitBitboards();
    Position::InitHashNumbers();

    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/8/8/3NN3/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/8/8/3BN3/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("6nk/8/8/8/3N4/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("6nk/8/8/8/2B5/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/1b6/8/8/5B2/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/8/8/3P4/8/8/K7 w - - 0 1"));
}

TEST(GameOver, MatePrecedesMaterialDraw)
{
    InitBitboards();
    Position::InitHashNumbers();

    auto pos = std::make_unique<Position>();
    ASSERT_TRUE(pos->SetFEN("8/8/8/8/8/8/nBK5/k7 b - - 0 1"));
    auto search = std::make_unique<Search>();
    std::string result;
    std::string comment;
    Move bestMove{};
    int legalMoves = 0;

    EXPECT_TRUE(search->isGameOver(*pos, result, comment, bestMove, legalMoves));
    EXPECT_EQ(0, legalMoves);
    EXPECT_EQ("1-0", result);
    EXPECT_EQ("{White mates}", comment);
}

TEST(Repetition, ADoublePushThatNoPawnCanTakeCounts) {
    EXPECT_EQ(3, repetitionsOfAPush("r6r/8/8/6n1/8/2k5/7P/1K6 w - - 0 1", "h2h4"));
}

TEST(Repetition, ADoublePushThatAPawnCanTakeDoesNotCount) {
    EXPECT_EQ(2, repetitionsOfAPush("r6r/8/8/6n1/6p1/2k5/7P/1K6 w - - 0 1", "h2h4"));
}

TEST(Repetition, ADoublePushThatOnlyAPinnedPawnAttacksCounts) {
    EXPECT_EQ(3, repetitionsOfAPush("r5k1/8/8/8/6p1/8/7P/1K4R1 w - - 0 1", "h2h4"));
    EXPECT_EQ(3, repetitionsOfAPush("r7/8/8/8/k2p3R/8/4P3/1K6 w - - 0 1", "e2e4"));
}

TEST(Repetition, APositionFromBeforeANullMoveDoesNotCount) {
    EXPECT_FALSE(repeatsAfterANullMove({ "e1f1", "a8b8", "f1f2", "b8a8", "f2e1" }));
}

TEST(Repetition, APositionSinceANullMoveCounts) {
    EXPECT_TRUE(repeatsAfterANullMove({ "e1f1", "a8b8", "f1e1", "b8a8" }));
}

}
