#include "rng.hpp"

#include <chrono>
#include <random>
#include <immintrin.h>

namespace rng {
namespace {

// Scalar xorshift128+ (Vigna), used only for the few trailing words that
// don't divide evenly into the AVX2 lane width (4 uint64_t per step).
inline uint64_t scalar_next(uint64_t& s0, uint64_t& s1) {
    uint64_t x = s0;
    const uint64_t y = s1;
    s0 = y;
    x ^= x << 23;
    s1 = x ^ y ^ (x >> 17) ^ (y >> 26);
    return s1 + y;
}

// 4 independent xorshift128+ lanes advanced in lockstep on AVX2. state[0..3]
// holds each lane's s0, state[4..7] holds each lane's s1.
void fill_avx2(uint64_t* state, uint64_t* buffer, size_t words) {
    __m256i v_s0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&state[0]));
    __m256i v_s1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&state[4]));

    size_t i = 0;
    for (; i + 4 <= words; i += 4) {
        __m256i x = v_s0;
        __m256i y = v_s1;
        v_s0 = y;
        x = _mm256_xor_si256(x, _mm256_slli_epi64(x, 23));
        __m256i t = _mm256_xor_si256(x, y);
        __m256i shifts = _mm256_xor_si256(_mm256_srli_epi64(x, 17), _mm256_srli_epi64(y, 26));
        v_s1 = _mm256_xor_si256(t, shifts);
        __m256i result = _mm256_add_epi64(v_s1, y);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(&buffer[i]), result);
    }

    _mm256_storeu_si256(reinterpret_cast<__m256i*>(&state[0]), v_s0);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(&state[4]), v_s1);
}

} // namespace

Generator::Generator() {
    std::random_device rd;
    std::seed_seq seed{rd(), rd(), rd(), rd(),
                        static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count())};
    uint32_t words[8];
    seed.generate(words, words + 8);
    for (int lane = 0; lane < 4; ++lane) {
        uint64_t s0 = (static_cast<uint64_t>(words[lane]) << 32) ^ (lane * 0x9E3779B97F4A7C15ull + 1);
        uint64_t s1 = (static_cast<uint64_t>(words[4 + lane]) << 32) ^ (lane * 0xBF58476D1CE4E5B9ull + 1);
        state_[lane] = s0 | 1;     // s0 lanes
        state_[4 + lane] = s1 | 1; // s1 lanes
    }
}

void Generator::fill(uint64_t* buffer, size_t words) {
    size_t vec_words = words - (words % 4);
    fill_avx2(state_, buffer, vec_words);
    if (vec_words < words) {
        // Lane 0 (state_[0], state_[4]) carries the tail so the stream
        // stays consistent with what fill_avx2 just advanced.
        for (size_t i = vec_words; i < words; ++i) {
            buffer[i] = scalar_next(state_[0], state_[4]);
        }
    }
}

} // namespace rng
