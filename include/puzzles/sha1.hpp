#ifndef PUZZLES_SHA1_HPP
#define PUZZLES_SHA1_HPP

#include <cstdint>

namespace puzzles {

class Sha1 {
public:
    Sha1() noexcept { init(); }

    void init() noexcept;
    void update(const void *data, int len) noexcept;
    void final(unsigned char output[20]) noexcept;

    static void hash(const void *data, int len, unsigned char output[20]) noexcept;

private:
    static void transform(std::uint32_t digest[5], const std::uint32_t block[16]) noexcept;

    std::uint32_t h_[5];
    unsigned char block_[64];
    int blkused_ = 0;
    std::uint32_t lenhi_ = 0;
    std::uint32_t lenlo_ = 0;
};

} // namespace puzzles

#endif // PUZZLES_SHA1_HPP
