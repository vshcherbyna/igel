/*
*  Igel - a UCI chess playing engine derived from GreKo 2018.01
*
*  Copyright (C) 2023 Volodymyr Shcherbyna <volodymyr@shcherbyna.com>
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

#ifndef NNUE_H
#define NNUE_H

#include <string>
#include <memory>
#include <cstdint>
#include <immintrin.h>

#include "tune.h"
#include "types.h"
#include "threats.h"

class Position;
struct Accumulator;
struct Undo;

const EVAL VAL_P = 100;
const EVAL VAL_N = 310;
const EVAL VAL_B = 330;
const EVAL VAL_R = 500;
const EVAL VAL_Q = 1000;
const EVAL VAL_K = 20000;

#define CACHE_LINE       64
#define PSQT_BUCKETS     8
#define LAYERED_NETWORKS 8
#define WEIGHTS_SCALE    16
#define PSQT_THRESHOLD   1400
#define SIMD_WIDTH       32
#define TILE_HEIGHT      256
#define NUM_REGS         16
#define NUM_PSQT_REGS    1
#define PSQT_TILE_HEIGHT 8
#define MAX_CHUNK_SIZE   32

class Transformer
{
public:
    Transformer() = default;
    ~Transformer();

    Transformer(const Transformer &) = delete;
    Transformer & operator=(const Transformer &) = delete;

    static std::shared_ptr<Transformer> read(std::istream & s);
    static std::shared_ptr<Transformer> copy(const Transformer & source);
    static std::shared_ptr<Transformer> view(const char * data, std::size_t size);

public:
    std::int32_t transform(Position & pos, std::uint8_t * outBuffer, const std::size_t bucket);
    inline void update(Position & pos, COLOR c);
    inline void incremental(Position & pos, COLOR c, Accumulator & accumulator, const Accumulator & prev_accumulator, const Undo & move, bool backward);

public:
    static constexpr int HalfDimensions   = 1024;
    static constexpr int InputDimensions  = 22528;
    static constexpr int ThreatDimensions = THREAT_DIMENSIONS;

    static constexpr std::uint32_t HalfKaHashValue = 0x7f234cb8u;
    static constexpr std::uint32_t ThreatHeader    = (((THREAT_HASH_VALUE << 1) | (THREAT_HASH_VALUE >> 31)) ^ HalfKaHashValue) ^ (HalfDimensions * 2);

    // a transformer with threats in a net file: hash, biases, threat weights, weights, threat psqts and psqts
    static constexpr std::size_t FileBytes = sizeof(std::uint32_t) + HalfDimensions * sizeof(int16_t) + std::size_t(ThreatDimensions) * HalfDimensions
                                           + std::size_t(InputDimensions) * HalfDimensions * sizeof(int16_t) + std::size_t(ThreatDimensions + InputDimensions) * PSQT_BUCKETS * sizeof(int32_t);

public:
    const int16_t * biases  = nullptr;
    const int16_t * weights = nullptr;
    const int32_t * psqts   = nullptr;

    const int8_t * threatWeights(std::size_t index) const {
        return m_threatWeights + index * m_threatStride;
    }

    const int32_t * threatPsqts(std::size_t index) const {
        return reinterpret_cast<const int32_t*>(m_threatPsqts + index * m_threatPsqtStride);
    }

    bool readsInPlace() const {
        return !m_storage;
    }

private:
    struct Storage;

    void attach(Storage * storage);

    const int8_t * m_threatWeights    = nullptr;
    const int8_t * m_threatPsqts      = nullptr;
    std::size_t    m_threatStride     = 0;
    std::size_t    m_threatPsqtStride = 0;
    Storage *      m_storage          = nullptr;
};

template <std::int32_t WeightScaleBits, std::int32_t InputDimensions> class ClippedReLU {

public:
    inline static std::uint8_t * propagate(std::int32_t * features, char * outBuffer);
    inline static std::uint8_t * propagateSqrt(std::int32_t* features, char* outBuffer);
};

template <std::int32_t OutputDimensions, std::int32_t InputDimensions> class Layer {
public:
    Layer(std::istream & s);

    static constexpr bool SparseInput = OutputDimensions == 16 && InputDimensions == 1024;

public:
    inline std::int32_t * propagate(std::uint8_t * features, char * outBuffer);

private:
    alignas(CACHE_LINE) std::int32_t biases[OutputDimensions];
    alignas(CACHE_LINE) std::int8_t  weights[OutputDimensions * InputDimensions];
};

class LayeredNetwork
{
public:
    LayeredNetwork(std::istream & s);

public:
    inline std::int32_t* propagate(std::uint8_t * features, char * outBuffer);

public:
    alignas(CACHE_LINE) Layer<16, 1024> inputLayer;
    alignas(CACHE_LINE) Layer<32, 32> hiddenLayer1;
    alignas(CACHE_LINE) Layer<1, 32> hiddenLayer2;
};

class Evaluator
{
public:
    static bool initEval();
    static bool initEval(std::istream & stream);
    static bool setEvalFile(const std::string & evalFile);
    static void replicateNet(bool rebuild);
    static void useNet();
    EVAL evaluate(Position & pos);
    HOT_FUNCTION EVAL evaluateRaw(Position & pos);
    static EVAL fromRaw(EVAL raw, int fifty);
    static EVAL bound(EVAL v);

private:
    HOT_FUNCTION int NnueEvaluate(Position & pos);

public:
    TUNABLE(s_evalMaterialScale, "EvalMaterialScale", 320,    0, 1024, 40.00, 0.0020);
    TUNABLE(s_evalFiftyScale,    "EvalFiftyScale",    208,  120,  500, 16.00, 0.0020);
    TUNABLE(s_evalPsqtBlend,     "EvalPsqtBlend",      56, -192,  320, 12.00, 0.0020);
    TUNABLE(Tempo,               "EvalTempo",          20,    0,   60,  3.00, 0.0020);
};

#endif // NNUE_H
