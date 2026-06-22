#pragma once
#include <cstdint>
#include <cstddef>

// Fast non-cryptographic PRNG for flooding a file with random bytes.
// Hardcoded to this machine's CPU (AVX2): runs 4 xorshift128+ lanes in
// parallel so the generator never becomes the bottleneck next to disk I/O.
namespace rng {

class Generator {
public:
    Generator();

    // Fills `buffer` with `words` uint64_t values of pseudo-random data.
    void fill(uint64_t* buffer, size_t words);

private:
    // 4 lanes of xorshift128+ state: s0 lanes at [0..3], s1 lanes at [4..7].
    uint64_t state_[8];
};

} // namespace rng
