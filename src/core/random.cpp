/*
 * random.c: Internal random number generator, guaranteed to work
 * the same way on all platforms. Used when generating an initial
 * game state from a random game seed; required to ensure that game
 * seeds can be exchanged between versions of a puzzle compiled for
 * different platforms.
 * 
 * The generator is based on SHA-1. This is almost certainly
 * overkill, but I had the SHA-1 code kicking around and it was
 * easier to reuse it than to do anything else!
 */

#include <assert.h>
#include <string.h>
#include <stdio.h>

#include "puzzles.h"
#include "puzzles/random.hpp"
#include "puzzles/sha1.hpp"

/* ----------------------------------------------------------------------
 * Core SHA algorithm: processes 16-word blocks into a message digest.
 */

namespace puzzles {

namespace {
constexpr std::uint32_t rol(std::uint32_t x, unsigned y) noexcept {
    return (x << y) | (x >> (32 - y));
}
} // namespace

void Sha1::transform(std::uint32_t digest[5], const std::uint32_t block[16]) noexcept
{
    std::uint32_t w[80];
    std::uint32_t a, b, c, d, e;
    int t;

    for (t = 0; t < 16; t++)
	w[t] = block[t];

    for (t = 16; t < 80; t++) {
	std::uint32_t tmp = w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16];
	w[t] = rol(tmp, 1);
    }

    a = digest[0];
    b = digest[1];
    c = digest[2];
    d = digest[3];
    e = digest[4];

    for (t = 0; t < 20; t++) {
	std::uint32_t tmp =
	    rol(a, 5) + ((b & c) | (d & ~b)) + e + w[t] + 0x5a827999;
	e = d;
	d = c;
	c = rol(b, 30);
	b = a;
	a = tmp;
    }
    for (t = 20; t < 40; t++) {
	std::uint32_t tmp = rol(a, 5) + (b ^ c ^ d) + e + w[t] + 0x6ed9eba1;
	e = d;
	d = c;
	c = rol(b, 30);
	b = a;
	a = tmp;
    }
    for (t = 40; t < 60; t++) {
	std::uint32_t tmp = rol(a,
			 5) + ((b & c) | (b & d) | (c & d)) + e + w[t] +
	    0x8f1bbcdc;
	e = d;
	d = c;
	c = rol(b, 30);
	b = a;
	a = tmp;
    }
    for (t = 60; t < 80; t++) {
	std::uint32_t tmp = rol(a, 5) + (b ^ c ^ d) + e + w[t] + 0xca62c1d6;
	e = d;
	d = c;
	c = rol(b, 30);
	b = a;
	a = tmp;
    }

    digest[0] += a;
    digest[1] += b;
    digest[2] += c;
    digest[3] += d;
    digest[4] += e;
}

void Sha1::init() noexcept
{
    h_[0] = 0x67452301;
    h_[1] = 0xefcdab89;
    h_[2] = 0x98badcfe;
    h_[3] = 0x10325476;
    h_[4] = 0xc3d2e1f0;
    blkused_ = 0;
    lenhi_ = lenlo_ = 0;
}

void Sha1::update(const void *p, int len) noexcept
{
    const unsigned char *q = static_cast<const unsigned char *>(p);
    std::uint32_t wordblock[16];
    std::uint32_t lenw = len;

    lenlo_ += lenw;
    lenhi_ += (lenlo_ < lenw);

    if (blkused_ && blkused_ + len < 64) {
	memcpy(block_ + blkused_, q, len);
	blkused_ += len;
    } else {
	while (blkused_ + len >= 64) {
	    memcpy(block_ + blkused_, q, 64 - blkused_);
	    q += 64 - blkused_;
	    len -= 64 - blkused_;
	    for (int i = 0; i < 16; i++) {
		wordblock[i] =
		    (static_cast<std::uint32_t>(block_[i * 4 + 0]) << 24) |
		    (static_cast<std::uint32_t>(block_[i * 4 + 1]) << 16) |
		    (static_cast<std::uint32_t>(block_[i * 4 + 2]) << 8) |
		    (static_cast<std::uint32_t>(block_[i * 4 + 3]) << 0);
	    }
	    transform(h_, wordblock);
	    blkused_ = 0;
	}
	memcpy(block_, q, len);
	blkused_ = len;
    }
}

void Sha1::final(unsigned char output[20]) noexcept
{
    int pad = (blkused_ >= 56) ? (56 + 64 - blkused_) : (56 - blkused_);
    unsigned char c[64];
    std::uint32_t lenhi = (lenhi_ << 3) | (lenlo_ >> (32 - 3));
    std::uint32_t lenlo = (lenlo_ << 3);

    memset(c, 0, pad);
    c[0] = 0x80;
    update(c, pad);

    c[0] = static_cast<unsigned char>((lenhi >> 24) & 0xFF);
    c[1] = static_cast<unsigned char>((lenhi >> 16) & 0xFF);
    c[2] = static_cast<unsigned char>((lenhi >> 8) & 0xFF);
    c[3] = static_cast<unsigned char>((lenhi >> 0) & 0xFF);
    c[4] = static_cast<unsigned char>((lenlo >> 24) & 0xFF);
    c[5] = static_cast<unsigned char>((lenlo >> 16) & 0xFF);
    c[6] = static_cast<unsigned char>((lenlo >> 8) & 0xFF);
    c[7] = static_cast<unsigned char>((lenlo >> 0) & 0xFF);

    update(c, 8);

    for (int i = 0; i < 5; i++) {
	output[i * 4] = static_cast<unsigned char>((h_[i] >> 24) & 0xFF);
	output[i * 4 + 1] = static_cast<unsigned char>((h_[i] >> 16) & 0xFF);
	output[i * 4 + 2] = static_cast<unsigned char>((h_[i] >> 8) & 0xFF);
	output[i * 4 + 3] = static_cast<unsigned char>((h_[i]) & 0xFF);
    }
}

void Sha1::hash(const void *p, int len, unsigned char output[20]) noexcept
{
    Sha1 s;
    s.update(p, len);
    s.final(output);
}

} // namespace puzzles

/* ----------------------------------------------------------------------
 * The random number generator.
 */

namespace puzzles {

RandomState::RandomState(const char *seed, int len) noexcept
    : seedbuf_{}, databuf_{}, pos_(0)
{
    Sha1::hash(seed, len, seedbuf_);
    Sha1::hash(seedbuf_, 20, seedbuf_ + 20);
    Sha1::hash(seedbuf_, 40, databuf_);
}

unsigned long RandomState::bits(int nbits) noexcept
{
    unsigned long ret = 0;

    for (int n = 0; n < nbits; n += 8) {
	if (pos_ >= 20) {
	    for (int i = 0; i < 20; i++) {
		if (seedbuf_[i] != 0xFF) {
		    seedbuf_[i]++;
		    break;
		} else
		    seedbuf_[i] = 0;
	    }
	    Sha1::hash(seedbuf_, 40, databuf_);
	    pos_ = 0;
	}
	ret = (ret << 8) | databuf_[pos_++];
    }

    /*
     * `(1UL << bits) - 1' is not good enough, since if bits==32 on a
     * 32-bit machine, behaviour is undefined and Intel has a nasty
     * habit of shifting left by zero instead. We'll shift by
     * bits-1 and then separately shift by one.
     */
    ret &= (1UL << (nbits-1)) * 2 - 1;
    return ret;
}

unsigned long RandomState::upto(unsigned long limit) noexcept
{
    int nbits = 0;

    while ((limit >> nbits) != 0)
	nbits++;

    nbits += 3;
    assert(nbits < 32);

    unsigned long max = 1UL << nbits;
    unsigned long divisor = max / limit;
    max = limit * divisor;

    unsigned long data;
    do {
	data = bits(nbits);
    } while (data >= max);

    return data / divisor;
}

std::string RandomState::encode() const
{
    char retbuf[256];
    int len = 0;

    for (size_t i = 0; i < lenof(seedbuf_); i++)
	len += sprintf(retbuf+len, "%02x", seedbuf_[i]);
    for (size_t i = 0; i < lenof(databuf_); i++)
	len += sprintf(retbuf+len, "%02x", databuf_[i]);
    len += sprintf(retbuf+len, "%02x", pos_);

    return std::string(retbuf, static_cast<std::size_t>(len));
}

RandomState RandomState::decode(std::string_view input) noexcept
{
    RandomState state;
    int byte = 0, digits = 0;
    size_t pos = 0;

    for (char ch : input) {
	int v = static_cast<unsigned char>(ch);

	if (v >= '0' && v <= '9')
	    v = v - '0';
	else if (v >= 'A' && v <= 'F')
	    v = v - 'A' + 10;
	else if (v >= 'a' && v <= 'f')
	    v = v - 'a' + 10;
	else
	    v = 0;

	byte = (byte << 4) | v;
	digits++;

	if (digits == 2) {
	    if (pos < lenof(state.seedbuf_))
		state.seedbuf_[pos++] = static_cast<unsigned char>(byte);
	    else if (pos < lenof(state.seedbuf_) + lenof(state.databuf_))
		state.databuf_[pos++ - lenof(state.seedbuf_)] = static_cast<unsigned char>(byte);
	    else if (pos == lenof(state.seedbuf_) + lenof(state.databuf_) &&
		     static_cast<size_t>(byte) <= lenof(state.databuf_))
		state.pos_ = byte;
	    byte = digits = 0;
	}
    }

    return state;
}

} // namespace puzzles
