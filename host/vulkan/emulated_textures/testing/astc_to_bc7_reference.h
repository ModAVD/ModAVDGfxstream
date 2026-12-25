// Copyright (C) 2026 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#pragma once

// MAS local (ModAVD/ModAVD#254): the BC7 encoder of shaders/astc_to_bc7.comp in C++, for the unit
// tests, which can't run the SPIR-V. Same steps, names and float32 arithmetic; what is a clustered
// operation there is a loop over the 16 texels here. Keep the two the same. GLSL's round() may
// round .5 either way, this one rounds to even like most GPUs.
// Also a plain BC7 decoder, written from the format specification and not from the shader. It
// shares the two tables with the encoder. bc7_split_vectors.h is there to notice if they are wrong.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gfxstream {
namespace host {
namespace vk {
namespace bc7 {

using Vec4 = std::array<float, 4>;
using UVec4 = std::array<uint32_t, 4>;
using Texels = std::array<UVec4, 16>;  // texel (x, y) is number 4 * y + x
using Block = std::array<uint32_t, 4>;
using Mask = std::array<bool, 4>;

// "Partition table for 2-subset BPTC" of the specification: bit n is the subset of texel n.
constexpr uint32_t kSubsets[64] = {
    0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80, 0xc800, 0xffec, 0xfe80,
    0xe800, 0xffe8, 0xff00, 0xfff0, 0xf000, 0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310,
    0x3100, 0x8cce, 0x088c, 0x3110, 0x6666, 0x366c, 0x17e8, 0x0ff0, 0x718e, 0x399c, 0xaaaa,
    0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a, 0x73ce, 0x13c8, 0x324c, 0x3bdc,
    0x6996, 0xc33c, 0x9966, 0x0660, 0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6,
    0x639c, 0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22};
// "BPTC anchor index values for the second subset of two-subset partitioning".
constexpr uint32_t kSecondAnchor[64] = {
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2,  8, 2, 2, 8,
    8,  15, 2,  8,  2,  2,  8,  8,  2,  2,  15, 15, 6,  8,  2,  8,  15, 15, 2, 8, 2, 2,
    2,  15, 15, 6,  6,  2,  6,  8,  15, 15, 2,  2,  15, 15, 15, 15, 15, 2,  2, 15};

struct Encoding {
    uint32_t mode = 0;
    uint32_t error = 0;
    UVec4 endpoint0{}, endpoint1{}, maxIndex{};
    std::array<UVec4, 16> index{};
};

struct Bounds {
    UVec4 minTexel, maxTexel;
};

inline float dot(const Vec4& a, const Vec4& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}

using Mat4 = std::array<Vec4, 4>;

inline Mat4 getCovariance(const std::array<Vec4, 16>& diff) {
    Mat4 cov{};
    for (const Vec4& d : diff)
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) cov[i][k] += d[i] * d[k];
    return cov;
}

inline Vec4 getPrincipalAxis(Mat4 cov) {
    const float trace = cov[0][0] + cov[1][1] + cov[2][2] + cov[3][3];
    if (trace == 0.0f) return {};
    for (Vec4& column : cov)
        for (float& v : column) v /= trace;
    for (int n = 0; n < 4; ++n) {
        Mat4 square{};
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k)
                for (int j = 0; j < 4; ++j) square[i][k] += cov[j][k] * cov[i][j];
        cov = square;
    }
    int largest = 0;
    for (int i = 1; i < 4; ++i)
        if (cov[i][i] > cov[largest][largest]) largest = i;
    Vec4 axis = cov[largest];
    const float length = std::sqrt(dot(axis, axis));
    for (float& v : axis) v /= length;
    return axis;
}

inline std::array<float, 16> getPosition(const std::array<Vec4, 16>& diff, const Vec4& axis) {
    std::array<float, 16> projection;
    for (int t = 0; t < 16; ++t) projection[t] = dot(diff[t], axis);
    const auto [first, last] = std::minmax_element(projection.begin(), projection.end());
    const float start = *first, length = std::max(*last - *first, 1.0f / 256.0f);
    for (float& p : projection) p = (p - start) / length;
    return projection;
}

inline uint32_t expandBits(uint32_t value, uint32_t numBits) {
    return value << (8 - numBits) | value >> (2 * numBits - 8);
}

inline uint32_t quantize(float endpoint, uint32_t numBits) {
    const float maxValue = static_cast<float>((1u << numBits) - 1);
    return expandBits(static_cast<uint32_t>(std::nearbyint(endpoint * maxValue / 255.0f)), numBits);
}

inline uint32_t quantizeWithPBit(float endpoint, uint32_t numBits, uint32_t pBit) {
    const float maxHighBits = static_cast<float>((1u << (numBits - 1)) - 1);
    const float highBits =
        (endpoint * static_cast<float>((1u << numBits) - 1) / 255.0f - static_cast<float>(pBit)) *
        0.5f;
    const float rounded = std::clamp(std::nearbyint(highBits), 0.0f, maxHighBits);
    return expandBits(static_cast<uint32_t>(rounded) << 1 | pBit, numBits);
}

inline void quantizeEndpoints(const Bounds& bounds, const Mask& isOnAxis, const Vec4& endpoint0,
                              const Vec4& endpoint1, Encoding* e) {
    if (e->mode == 4 || e->mode == 5) {
        for (int c = 0; c < 4; ++c) {
            const uint32_t numBits = (e->mode == 4 ? 5 : 7) + (isOnAxis[c] ? 0 : 1);
            e->endpoint0[c] = quantize(endpoint0[c], numBits);
            e->endpoint1[c] = quantize(endpoint1[c], numBits);
        }
        return;
    }
    const uint32_t numBits = e->mode == 6 ? 8 : (e->mode == 1 ? 7 : 6);
    const Vec4 endpoints[2] = {endpoint0, endpoint1};
    UVec4 rounded[2][2];  // by endpoint and p-bit
    float error[2][2] = {};
    for (int i = 0; i < 2; ++i) {
        for (uint32_t pBit = 0; pBit < 2; ++pBit) {
            Vec4 d;
            for (int c = 0; c < 4; ++c) {
                rounded[i][pBit][c] =
                    e->mode == 1 && c == 3 ? 255 : quantizeWithPBit(endpoints[i][c], numBits, pBit);
                d[c] = static_cast<float>(rounded[i][pBit][c]) - endpoints[i][c];
            }
            error[i][pBit] = dot(d, d);
        }
    }
    if (e->mode == 1) {
        for (int pBit = 0; pBit < 2; ++pBit) error[0][pBit] = error[1][pBit] += error[0][pBit];
    }
    for (int i = 0; i < 2; ++i) {
        bool isOdd = error[i][1] < error[i][0];
        if (e->mode == 6 && bounds.minTexel[3] == 255) isOdd = true;
        if (bounds.maxTexel[3] == 0) isOdd = false;
        (i ? e->endpoint1 : e->endpoint0) = rounded[i][isOdd];
    }
}

inline Encoding encode(const Texels& texels, const Bounds& bounds, uint32_t mode,
                       const UVec4& maxIndex, const std::array<bool, 16>& isInSubset,
                       const Vec4& mean, const Mask& isOnAxis,
                       const std::array<Vec4, 16>& position) {
    Vec4 a{}, b{}, c{}, sum0{}, sum1{};
    for (int t = 0; t < 16; ++t) {
        if (!isInSubset[t]) continue;
        for (int k = 0; k < 4; ++k) {
            const float steps = static_cast<float>(maxIndex[k]);
            const float weight1 = std::nearbyint(position[t][k] * steps) / steps;
            const float weight0 = 1.0f - weight1;
            const float diff = static_cast<float>(texels[t][k]) - mean[k];
            a[k] += weight0 * weight0;
            b[k] += weight0 * weight1;
            c[k] += weight1 * weight1;
            sum0[k] += weight0 * diff;
            sum1[k] += weight1 * diff;
        }
    }
    Vec4 endpoint0, endpoint1;
    for (int k = 0; k < 4; ++k) {
        const float determinant = std::max(a[k] * c[k] - b[k] * b[k], 1.0f / 256.0f);
        endpoint0[k] =
            std::clamp(mean[k] + (c[k] * sum0[k] - b[k] * sum1[k]) / determinant, 0.0f, 255.0f);
        endpoint1[k] =
            std::clamp(mean[k] + (a[k] * sum1[k] - b[k] * sum0[k]) / determinant, 0.0f, 255.0f);
    }

    Encoding result;
    result.mode = mode;
    result.maxIndex = maxIndex;
    quantizeEndpoints(bounds, isOnAxis, endpoint0, endpoint1, &result);

    for (int t = 0; t < 16; ++t) {
        Vec4 projection, lengthSquared;
        float axisProjection = 0.0f, axisLength = 0.0f;
        for (int k = 0; k < 4; ++k) {
            const float start = static_cast<float>(result.endpoint0[k]);
            const float line = static_cast<float>(result.endpoint1[k]) - start;
            projection[k] = (static_cast<float>(texels[t][k]) - start) * line;
            lengthSquared[k] = line * line;
            if (isOnAxis[k]) {
                axisProjection += projection[k];
                axisLength += lengthSquared[k];
            }
        }
        for (int k = 0; k < 4; ++k) {
            const float p = isOnAxis[k] ? axisProjection / std::max(axisLength, 1.0f)
                                        : projection[k] / std::max(lengthSquared[k], 1.0f);
            const uint32_t index = static_cast<uint32_t>(
                std::nearbyint(std::clamp(p, 0.0f, 1.0f) * static_cast<float>(maxIndex[k])));
            result.index[t][k] = index;
            const uint32_t weight = (index * 64 + maxIndex[k] / 2) / maxIndex[k];
            const uint32_t decoded =
                (result.endpoint0[k] * (64 - weight) + result.endpoint1[k] * weight + 32) >> 6;
            const int error = static_cast<int>(decoded) - static_cast<int>(texels[t][k]);
            if (isInSubset[t]) result.error += static_cast<uint32_t>(error * error);
        }
    }
    return result;
}

inline Encoding encodeSolidBlock(const UVec4& texel) {
    Encoding result;
    result.mode = 5;
    result.maxIndex.fill(3);
    result.index.fill({1, 1, 1, 0});
    for (int c = 0; c < 3; ++c) {
        const bool isMirrored = texel[c] > 127;
        const uint32_t color = isMirrored ? 255 - texel[c] : texel[c];
        result.endpoint0[c] = isMirrored ? 255 - color : color;
        result.endpoint1[c] = isMirrored ? 254 - color : color + 1;
    }
    result.endpoint0[3] = result.endpoint1[3] = texel[3];
    return result;
}

inline float getOffAxisVariance(float count, const Vec4& sum, const Mat4& products) {
    float trace = 0.0f, squares = 0.0f;
    for (int i = 0; i < 4; ++i) {
        for (int k = 0; k < 4; ++k) {
            const float cov = products[i][k] - sum[i] * sum[k] / count;
            squares += cov * cov;
            if (i == k) trace += cov;
        }
    }
    return trace - std::sqrt(squares);
}

inline uint32_t findBestSplit(const std::array<Vec4, 16>& diff) {
    const Mat4 all = getCovariance(diff);
    uint32_t best = 0;
    float smallest = 1e30f;
    for (uint32_t splitId = 0; splitId < 64; ++splitId) {
        Vec4 sum{}, otherSum{};
        Mat4 products{}, otherProducts{};
        float count = 0.0f;
        for (int t = 0; t < 16; ++t) {
            if (!(kSubsets[splitId] >> t & 1)) continue;
            count += 1.0f;
            for (int i = 0; i < 4; ++i) {
                sum[i] += diff[t][i];
                for (int k = 0; k < 4; ++k) products[i][k] += diff[t][i] * diff[t][k];
            }
        }
        for (int i = 0; i < 4; ++i) {
            otherSum[i] = -sum[i];
            for (int k = 0; k < 4; ++k) otherProducts[i][k] = all[i][k] - products[i][k];
        }
        const float variance = getOffAxisVariance(count, sum, products) +
                               getOffAxisVariance(16.0f - count, otherSum, otherProducts);
        if (variance < smallest) {
            smallest = variance;
            best = splitId;
        }
    }
    return best;
}

inline Encoding encodeSubset(const Texels& texels, const Bounds& bounds, uint32_t mode,
                             const std::array<bool, 16>& isInSubset) {
    float count = 0.0f;
    Vec4 mean{};
    for (int t = 0; t < 16; ++t) {
        if (!isInSubset[t]) continue;
        count += 1.0f;
        for (int k = 0; k < 4; ++k) mean[k] += static_cast<float>(texels[t][k]);
    }
    for (float& m : mean) m /= count;
    std::array<Vec4, 16> diff{};
    for (int t = 0; t < 16; ++t)
        for (int k = 0; k < 4; ++k)
            if (isInSubset[t]) diff[t][k] = static_cast<float>(texels[t][k]) - mean[k];
    const auto axisPosition = getPosition(diff, getPrincipalAxis(getCovariance(diff)));
    std::array<Vec4, 16> position;
    for (int t = 0; t < 16; ++t) position[t].fill(axisPosition[t]);
    UVec4 maxIndex;
    maxIndex.fill(mode == 1 ? 7 : 3);
    return encode(texels, bounds, mode, maxIndex, isInSubset, mean, {true, true, true, true},
                  position);
}

inline void clearTopBitOfAnchor(Encoding* e, uint32_t anchor) {
    for (int k = 0; k < 4; ++k) {
        if (e->index[anchor][k] <= e->maxIndex[k] / 2) continue;
        std::swap(e->endpoint0[k], e->endpoint1[k]);
        for (UVec4& index : e->index) index[k] = e->maxIndex[k] - index[k];
    }
}

struct BitWriter {
    Block block{};
    uint32_t offset = 0;
    void put(uint32_t numBits, uint32_t value) {
        for (uint32_t i = 0; i < numBits; ++i, ++offset)
            block[offset / 32] |= (value >> i & 1) << (offset % 32);
    }
};

inline Block packTwoLines(const Encoding& e, uint32_t ownChannel) {
    uint32_t channels[4] = {0, 1, 2, ownChannel};
    if (ownChannel < 3) channels[ownChannel] = 3;
    const uint32_t colorBits = e.mode == 4 ? 5 : 7;
    const bool isColorFiner = e.maxIndex[channels[0]] == 7;
    BitWriter bits;
    bits.put(e.mode + 1, 1u << e.mode);
    bits.put(2, (ownChannel + 1) % 4);
    if (e.mode == 4) bits.put(1, isColorFiner);
    for (int i = 0; i < 4; ++i) {
        const uint32_t numBits = i < 3 ? colorBits : colorBits + 1;
        bits.put(numBits, e.endpoint0[channels[i]] >> (8 - numBits));
        bits.put(numBits, e.endpoint1[channels[i]] >> (8 - numBits));
    }
    const uint32_t first = isColorFiner ? ownChannel : channels[0];
    const uint32_t second = isColorFiner ? channels[0] : ownChannel;
    for (int t = 0; t < 16; ++t) bits.put(t ? 2 : 1, e.index[t][first]);
    const uint32_t secondBits = e.mode == 4 ? 3 : 2;
    for (int t = 0; t < 16; ++t) bits.put(t ? secondBits : secondBits - 1, e.index[t][second]);
    return bits.block;
}

inline Block packWithPBits(const Encoding e[2], uint32_t splitId) {
    const uint32_t mode = e[0].mode;
    const int numSubsets = mode == 6 ? 1 : 2;
    const uint32_t endpointBits = mode == 6 ? 7 : (mode == 1 ? 6 : 5);
    const uint32_t indexBits = mode == 6 ? 4 : (mode == 1 ? 3 : 2);
    BitWriter bits;
    bits.put(mode + 1, 1u << mode);
    if (numSubsets == 2) bits.put(6, splitId);
    for (int c = 0; c < (mode == 1 ? 3 : 4); ++c) {
        for (int i = 0; i < numSubsets; ++i) {
            bits.put(endpointBits, e[i].endpoint0[c] >> (8 - endpointBits));
            bits.put(endpointBits, e[i].endpoint1[c] >> (8 - endpointBits));
        }
    }
    for (int i = 0; i < numSubsets; ++i) {
        bits.put(1, e[i].endpoint0[0] >> (7 - endpointBits));
        if (mode != 1) bits.put(1, e[i].endpoint1[0] >> (7 - endpointBits));
    }
    for (uint32_t t = 0; t < 16; ++t) {
        const uint32_t subset = numSubsets == 2 ? kSubsets[splitId] >> t & 1 : 0;
        const bool isAnchor = t == 0 || (numSubsets == 2 && t == kSecondAnchor[splitId]);
        bits.put(isAnchor ? indexBits - 1 : indexBits, e[subset].index[t][0]);
    }
    return bits.block;
}

// Encodes a block. `error` gets the squared error that the encoder expects.
inline Block encodeBlock(const Texels& texels, uint32_t* error = nullptr) {
    Bounds bounds{texels[0], texels[0]};
    UVec4 sum{};
    for (const UVec4& texel : texels) {
        for (int k = 0; k < 4; ++k) {
            bounds.minTexel[k] = std::min(bounds.minTexel[k], texel[k]);
            bounds.maxTexel[k] = std::max(bounds.maxTexel[k], texel[k]);
            sum[k] += texel[k];
        }
    }
    if (error) *error = 0;
    if (bounds.minTexel == bounds.maxTexel) return packTwoLines(encodeSolidBlock(texels[0]), 3);

    Vec4 mean;
    for (int k = 0; k < 4; ++k) mean[k] = static_cast<float>(sum[k]) / 16.0f;
    std::array<Vec4, 16> diff;
    for (int t = 0; t < 16; ++t)
        for (int k = 0; k < 4; ++k) diff[t][k] = static_cast<float>(texels[t][k]) - mean[k];
    const Mat4 cov = getCovariance(diff);

    std::array<bool, 16> all;
    all.fill(true);
    const Mask allChannels = {true, true, true, true};
    std::array<Vec4, 16> position;
    const auto linePosition = getPosition(diff, getPrincipalAxis(cov));
    for (int t = 0; t < 16; ++t) position[t].fill(linePosition[t]);
    Encoding best[2];
    best[0] = encode(texels, bounds, 6, {15, 15, 15, 15}, all, mean, allChannels, position);

    uint32_t ownChannel = 0;
    float bestScore = -1.0f, axisVariance = 0.0f;
    Vec4 axis{};
    for (uint32_t candidate = 0; candidate < 4; ++candidate) {
        Mat4 lineCov = cov;
        for (uint32_t i = 0; i < 4; ++i)
            for (uint32_t k = 0; k < 4; ++k)
                if (i == candidate || k == candidate) lineCov[i][k] = 0.0f;
        const Vec4 lineAxis = getPrincipalAxis(lineCov);
        Vec4 product;
        for (int i = 0; i < 4; ++i) product[i] = dot(lineCov[i], lineAxis);
        const float variance = dot(lineAxis, product);
        if (variance + cov[candidate][candidate] > bestScore) {
            bestScore = variance + cov[candidate][candidate];
            axisVariance = variance;
            axis = lineAxis;
            ownChannel = candidate;
        }
    }
    Mask isOnAxis = allChannels;
    isOnAxis[ownChannel] = false;
    const auto axisPosition = getPosition(diff, axis);
    for (int t = 0; t < 16; ++t) {
        position[t].fill(axisPosition[t]);
        const uint32_t first = bounds.minTexel[ownChannel], last = bounds.maxTexel[ownChannel];
        position[t][ownChannel] = static_cast<float>(texels[t][ownChannel] - first) /
                                  std::max(static_cast<float>(last - first), 1.0f);
    }
    Encoding other = encode(texels, bounds, 5, {3, 3, 3, 3}, all, mean, isOnAxis, position);
    if (other.error < best[0].error) best[0] = other;

    uint32_t splitId = 0;
    uint32_t bestError = best[0].error;
    if (bestError > 4 * 4 * 16) {
        const bool isAxisFiner = axisVariance > cov[ownChannel][ownChannel];
        UVec4 maxIndex;
        for (int k = 0; k < 4; ++k) maxIndex[k] = isOnAxis[k] == isAxisFiner ? 7 : 3;
        other = encode(texels, bounds, 4, maxIndex, all, mean, isOnAxis, position);
        if (other.error < best[0].error) best[0] = other;

        splitId = findBestSplit(diff);
        const uint32_t mode = bounds.minTexel[3] == 255 ? 1 : 7;
        std::array<bool, 16> isFirst, isSecond;
        for (int t = 0; t < 16; ++t) {
            isSecond[t] = kSubsets[splitId] >> t & 1;
            isFirst[t] = !isSecond[t];
        }
        const Encoding first = encodeSubset(texels, bounds, mode, isFirst);
        Encoding second = encodeSubset(texels, bounds, mode, isSecond);
        bestError = best[0].error;
        if (first.error + second.error < bestError) {
            clearTopBitOfAnchor(&second, kSecondAnchor[splitId]);
            bestError = first.error + second.error;
            best[0] = first;
            best[1] = second;
        }
    }
    if (error) *error = bestError;
    clearTopBitOfAnchor(&best[0], 0);
    const bool hasTwoLines = best[0].mode == 4 || best[0].mode == 5;
    return hasTwoLines ? packTwoLines(best[0], ownChannel) : packWithPBits(best, splitId);
}

// Decodes a block of the modes that the shader uses: 1, 4, 5, 6 and 7. Returns the mode, or -1 for
// any other one.
inline int decodeBlock(const Block& block, Texels* texels) {
    uint32_t offset = 0;
    auto get = [&](uint32_t numBits) {
        uint32_t value = 0;
        for (uint32_t i = 0; i < numBits; ++i, ++offset)
            value |= (block[offset / 32] >> (offset % 32) & 1) << i;
        return value;
    };
    int mode = 0;
    while (mode < 8 && !get(1)) ++mode;
    struct ModeInfo {
        int mode, numSubsets, partitionBits, rotationBits, indexSelectionBits, colorBits, alphaBits,
            pBitsPerSubset, indexBits, secondIndexBits;
    };
    constexpr ModeInfo kModes[] = {{1, 2, 6, 0, 0, 6, 0, 1, 3, 0},
                                   {4, 1, 0, 2, 1, 5, 6, 0, 2, 3},
                                   {5, 1, 0, 2, 0, 7, 8, 0, 2, 2},
                                   {6, 1, 0, 0, 0, 7, 7, 2, 4, 0},
                                   {7, 2, 6, 0, 0, 5, 5, 2, 2, 0}};
    const auto* info = std::find_if(std::begin(kModes), std::end(kModes),
                                    [&](const ModeInfo& m) { return m.mode == mode; });
    if (info == std::end(kModes)) return -1;

    const uint32_t partition = get(info->partitionBits);
    const uint32_t rotation = get(info->rotationBits);
    const uint32_t indexSelection = get(info->indexSelectionBits);
    const int numEndpoints = 2 * info->numSubsets;
    uint32_t endpoints[4][4];
    for (int c = 0; c < 4; ++c)
        for (int e = 0; e < numEndpoints; ++e)
            endpoints[e][c] = get(c < 3 ? info->colorBits : info->alphaBits);
    uint32_t pBits[4] = {};
    for (int i = 0; i < info->pBitsPerSubset * info->numSubsets; ++i) pBits[i] = get(1);
    for (int e = 0; e < numEndpoints; ++e) {
        for (int c = 0; c < 4; ++c) {
            uint32_t numBits = c < 3 ? info->colorBits : info->alphaBits;
            uint32_t& value = endpoints[e][c];
            if (numBits == 0) {
                value = 255;
                continue;
            }
            if (info->pBitsPerSubset) {
                value = value << 1 | pBits[info->pBitsPerSubset == 2 ? e : e / 2];
                ++numBits;
            }
            value <<= 8 - numBits;
            value |= value >> numBits;
        }
    }

    const uint32_t subsets = info->numSubsets == 2 ? kSubsets[partition] : 0;
    const int secondAnchor = info->numSubsets == 2 ? int(kSecondAnchor[partition]) : 0;
    uint32_t indices[2][16];
    for (int t = 0; t < 16; ++t)
        indices[0][t] = get(info->indexBits - (t == 0 || t == secondAnchor ? 1 : 0));
    for (int t = 0; t < 16; ++t)
        indices[1][t] = info->secondIndexBits ? get(info->secondIndexBits - (t == 0 ? 1 : 0)) : 0;
    if (offset != 128) return -1;

    constexpr uint32_t kWeights2[] = {0, 21, 43, 64};
    constexpr uint32_t kWeights3[] = {0, 9, 18, 27, 37, 46, 55, 64};
    constexpr uint32_t kWeights4[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    auto weightOf = [&](int numBits, uint32_t index) {
        return numBits == 2 ? kWeights2[index] : numBits == 3 ? kWeights3[index] : kWeights4[index];
    };
    for (int t = 0; t < 16; ++t) {
        uint32_t colorWeight = weightOf(info->indexBits, indices[0][t]);
        uint32_t alphaWeight = colorWeight;
        if (info->secondIndexBits) alphaWeight = weightOf(info->secondIndexBits, indices[1][t]);
        if (indexSelection) std::swap(colorWeight, alphaWeight);
        const uint32_t (*e)[4] = endpoints + 2 * (subsets >> t & 1);
        UVec4& out = (*texels)[t];
        for (int c = 0; c < 4; ++c) {
            const uint32_t w = c < 3 ? colorWeight : alphaWeight;
            out[c] = ((64 - w) * e[0][c] + w * e[1][c] + 32) >> 6;
        }
        if (rotation) std::swap(out[3], out[rotation - 1]);
    }
    return mode;
}

}  // namespace bc7
}  // namespace vk
}  // namespace host
}  // namespace gfxstream
