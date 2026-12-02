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
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <vector>

namespace unit
{

namespace
{

bool insufficientMaterialFromFen(const char* fen) {
    auto pos = std::make_unique<Position>();
    EXPECT_TRUE(pos->SetFEN(fen));
    return pos->isInsufficientMaterial();
}

bool playMoves(Position & pos, std::initializer_list<const char *> moves) {
    for (auto text : moves) {
        Move mv = StrToMove(text, pos);

        if (!mv || !pos.MakeMove(mv))
            return false;
    }

    return true;
}

std::vector<Move> legalMoves(Position & pos) {
    MoveList mvlist;
    GenAllMoves(pos, mvlist);

    std::vector<Move> legal;

    for (size_t i = 0; i < mvlist.Size(); ++i) {
        if (pos.MakeMove(mvlist[i].m_mv)) {
            pos.UnmakeMove();
            legal.push_back(mvlist[i].m_mv);
        }
    }

    return legal;
}

//
//  What canDrawByRepetition predicts, found the slow way: play every legal move and ask isDrawByRepetition
//

bool someMoveRepeats(Position & pos) {
    for (auto mv : legalMoves(pos)) {
        pos.MakeMove(mv);
        const bool repeats = pos.isDrawByRepetition();
        pos.UnmakeMove();

        if (repeats)
            return true;
    }

    return false;
}

bool isQuietPieceMove(Move mv) {
    return !mv.Captured() && !mv.Promotion() && mv.Piece() > PB;
}

}

TEST(UpcomingRepetition, MoveBackInsideTheTree) {
    InitBitboards();
    Position::InitHashNumbers();

    auto pos = std::make_unique<Position>();
    ASSERT_TRUE(pos->SetFEN("4k1n1/8/8/8/8/8/8/4K1N1 w - - 0 1"));
    ASSERT_TRUE(playMoves(*pos, { "e1d1", "e8d8" }));
    EXPECT_FALSE(pos->canDrawByRepetition());

    ASSERT_TRUE(playMoves(*pos, { "g1f3", "g8f6", "f3g1" }));
    EXPECT_TRUE(pos->canDrawByRepetition());
    EXPECT_TRUE(someMoveRepeats(*pos));

    ASSERT_TRUE(playMoves(*pos, { "f6g8" }));
    EXPECT_TRUE(pos->isDrawByRepetition());
}

TEST(UpcomingRepetition, RootPositionNeedsThirdOccurrence) {
    InitBitboards();
    Position::InitHashNumbers();

    auto pos = std::make_unique<Position>();
    ASSERT_TRUE(pos->SetFEN("4k1n1/8/8/8/8/8/8/4K1N1 w - - 0 1"));
    ASSERT_TRUE(playMoves(*pos, { "e1d1", "e8d8" }));
    pos->setSearchRoot();

    ASSERT_TRUE(playMoves(*pos, { "g1f3", "g8f6", "f3g1" }));
    EXPECT_FALSE(pos->canDrawByRepetition());
    EXPECT_FALSE(someMoveRepeats(*pos));

    ASSERT_TRUE(playMoves(*pos, { "f6g8" }));
    pos->setSearchRoot();

    ASSERT_TRUE(playMoves(*pos, { "g1f3", "g8f6", "f3g1" }));
    EXPECT_TRUE(pos->canDrawByRepetition());
    EXPECT_TRUE(someMoveRepeats(*pos));
}

TEST(UpcomingRepetition, BlockedSliderCannotMoveBack) {
    InitBitboards();
    Position::InitHashNumbers();

    //
    //  The rook walks a1-b1-b8-a8 while the black king walks round a square: Ra8-a1 would repeat the position
    //  after Ke1, unless the pawn on a5 stands in the way
    //

    auto blocked = std::make_unique<Position>();
    ASSERT_TRUE(blocked->SetFEN("8/8/7k/p7/8/8/8/R2K4 w - - 0 1"));
    ASSERT_TRUE(playMoves(*blocked, { "d1e1", "h6h5", "a1b1", "h5g5", "b1b8", "g5g6", "b8a8", "g6h6" }));
    EXPECT_FALSE(blocked->canDrawByRepetition());
    EXPECT_FALSE(someMoveRepeats(*blocked));

    auto open = std::make_unique<Position>();
    ASSERT_TRUE(open->SetFEN("8/8/7k/8/8/8/8/R2K4 w - - 0 1"));
    ASSERT_TRUE(playMoves(*open, { "d1e1", "h6h5", "a1b1", "h5g5", "b1b8", "g5g6", "b8a8", "g6h6" }));
    EXPECT_TRUE(open->canDrawByRepetition());
    EXPECT_TRUE(someMoveRepeats(*open));
}

TEST(UpcomingRepetition, NullMoveHidesEarlierPositions) {
    InitBitboards();
    Position::InitHashNumbers();

    //
    //  Kd1-e1 recreates the position after Ke1 once the white king has walked e1-e2-d1 and the black king h8-g8-h8,
    //  but black passed last
    //

    auto lastMoveNull = std::make_unique<Position>();
    ASSERT_TRUE(lastMoveNull->SetFEN("7k/8/8/8/8/8/8/3K4 w - - 0 1"));
    ASSERT_TRUE(playMoves(*lastMoveNull, { "d1e1", "h8g8", "e1e2", "g8h8", "e2d1" }));
    lastMoveNull->MakeNullMove();
    EXPECT_FALSE(lastMoveNull->canDrawByRepetition());
    EXPECT_FALSE(someMoveRepeats(*lastMoveNull));

    //
    //  Nf3-g1 recreates the position after Ke1 once the black king has walked h8-g8-g7-h8, but white passed after Kg8
    //

    auto earlierNull = std::make_unique<Position>();
    ASSERT_TRUE(earlierNull->SetFEN("7k/8/8/8/8/8/8/3K2N1 w - - 0 1"));
    ASSERT_TRUE(playMoves(*earlierNull, { "d1e1", "h8g8" }));
    earlierNull->MakeNullMove();
    ASSERT_TRUE(playMoves(*earlierNull, { "g8g7", "g1f3", "g7h8" }));
    EXPECT_FALSE(earlierNull->canDrawByRepetition());
    EXPECT_FALSE(someMoveRepeats(*earlierNull));
}

TEST(UpcomingRepetition, AgreesWithPlayingEveryMove) {
    InitBitboards();
    Position::InitHashNumbers();

    const char * fens[] = {
        "4k1n1/8/8/8/8/8/8/4K1N1 w - - 0 1",
        "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
        "2r3k1/1q3pp1/p3pn1p/1p6/3P4/P1Q1BN2/1P3PPP/2R3K1 w - - 7 25",
        "8/5k2/3b4/8/2B5/8/3K4/8 b - - 40 70",
    };

    std::uint64_t seed = 2026;

    auto random = [&seed](size_t n) {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<size_t>((seed >> 33) % n);
    };

    auto pos = std::make_unique<Position>();
    int checks = 0;
    int repetitions = 0;

    for (auto fen : fens) {
        for (int game = 0; game < 25; ++game) {

            ASSERT_TRUE(pos->SetFEN(fen));

            const size_t rootPly = random(30);
            std::vector<Move> played;

            for (size_t ply = 0; ply < 120; ++ply) {

                if (ply == rootPly)
                    pos->setSearchRoot();

                const bool expected = someMoveRepeats(*pos);
                ASSERT_EQ(expected, pos->canDrawByRepetition()) << fen << " game " << game << " ply " << ply << " " << pos->FEN();

                ++checks;
                repetitions += expected ? 1 : 0;

                auto legal = legalMoves(*pos);

                if (legal.empty())
                    break;

                //
                //  Steer the walk toward repetitions: half the time move back the piece moved two plies ago
                //

                Move next{};

                if (played.size() >= 2 && random(2) == 0) {
                    const Move own = played[played.size() - 2];

                    for (auto mv : legal) {
                        if (isQuietPieceMove(mv) && mv.From() == own.To() && mv.To() == own.From() && mv.Piece() == own.Piece())
                            next = mv;
                    }
                }

                if (!next) {
                    std::vector<Move> quiet;

                    for (auto mv : legal) {
                        if (isQuietPieceMove(mv))
                            quiet.push_back(mv);
                    }

                    const auto & pool = (!quiet.empty() && random(4) != 0) ? quiet : legal;
                    next = pool[random(pool.size())];
                }

                ASSERT_TRUE(pos->MakeMove(next));
                played.push_back(next);
            }
        }
    }

    EXPECT_GT(checks, 5000);
    EXPECT_GT(repetitions, 200);
}

TEST(InsufficientMaterial, DeadPositions) {
    InitBitboards();
    Position::InitHashNumbers();

    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/8/8/8/8/8/K7 w - - 0 1"));
    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/8/8/2B5/8/8/K7 w - - 0 1"));
    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/8/8/3N4/8/8/K7 w - - 0 1"));
    EXPECT_TRUE(insufficientMaterialFromFen("7k/8/2b5/8/8/5B2/8/K7 w - - 0 1"));
}

TEST(InsufficientMaterial, PotentialMatingMaterial) {
    InitBitboards();
    Position::InitHashNumbers();

    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/8/8/3NN3/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/8/8/3BN3/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("6nk/8/8/8/3N4/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("6nk/8/8/8/2B5/8/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/1b6/8/8/5B2/8/K7 w - - 0 1"));
    EXPECT_FALSE(insufficientMaterialFromFen("7k/8/8/8/3P4/8/8/K7 w - - 0 1"));
}

TEST(GameOver, MatePrecedesMaterialDraw) {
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

}
