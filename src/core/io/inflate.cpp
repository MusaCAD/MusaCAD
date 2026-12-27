// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/io/inflate.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace musacad::core::io {

namespace {

// --- DEFLATE (RFC 1951), the canonical-Huffman decoder ----------------------------------

struct BitReader {
    std::string_view in;
    std::size_t pos = 0;
    std::uint32_t buf = 0;
    int count = 0;
    bool error = false;

    std::uint32_t bit() {
        if (count == 0) {
            if (pos >= in.size()) {
                error = true;
                return 0;
            }
            buf = static_cast<unsigned char>(in[pos++]);
            count = 8;
        }
        const std::uint32_t b = buf & 1u;
        buf >>= 1;
        --count;
        return b;
    }
    std::uint32_t bits(int n) {
        std::uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            v |= bit() << i;
        }
        return v;
    }
};

struct Huffman {
    std::array<std::uint16_t, 16> counts{};
    std::vector<std::uint16_t> symbols;
};

void build(Huffman& h, const std::uint8_t* lengths, std::size_t n) {
    h.counts.fill(0);
    for (std::size_t i = 0; i < n; ++i) {
        ++h.counts[lengths[i]];
    }
    h.counts[0] = 0;
    std::array<std::uint16_t, 17> offsets{};
    for (std::size_t len = 1; len < 16; ++len) {
        offsets[len + 1] = static_cast<std::uint16_t>(offsets[len] + h.counts[len]);
    }
    h.symbols.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (lengths[i] != 0) {
            h.symbols[offsets[lengths[i]]++] = static_cast<std::uint16_t>(i);
        }
    }
}

int decode(BitReader& br, const Huffman& h) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (std::size_t len = 1; len < 16; ++len) {
        code |= static_cast<int>(br.bit());
        const int n = h.counts[len];
        if (code - n < first) {
            const auto at = static_cast<std::size_t>(index + (code - first));
            return at < h.symbols.size() ? h.symbols[at] : -1;
        }
        index += n;
        first += n;
        first <<= 1;
        code <<= 1;
        if (br.error) {
            return -1;
        }
    }
    return -1;
}

constexpr std::uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,    65,    97,    129,
                                         193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                         6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool inflate_codes(BitReader& br, const Huffman& lit, const Huffman& dist, std::string& out, std::size_t most) {
    for (;;) {
        if (out.size() > most) {
            return false;
        }
        const int sym = decode(br, lit);
        if (sym < 0 || br.error) {
            return false;
        }
        if (sym < 256) {
            out.push_back(static_cast<char>(sym));
            continue;
        }
        if (sym == 256) {
            return true;
        }
        const auto li = static_cast<std::size_t>(sym - 257);
        if (li >= 29) {
            return false;
        }
        const std::size_t len = kLenBase[li] + br.bits(kLenExtra[li]);
        const int ds = decode(br, dist);
        if (ds < 0 || ds >= 30) {
            return false;
        }
        const auto di = static_cast<std::size_t>(ds);
        const std::size_t back = kDistBase[di] + br.bits(kDistExtra[di]);
        if (back == 0 || back > out.size()) {
            return false;
        }
        for (std::size_t k = 0; k < len; ++k) {
            out.push_back(out[out.size() - back]);
        }
    }
}

} // namespace

bool inflate(std::string_view in, std::string& out, std::size_t most) {
    BitReader br{in};
    out.clear();
    std::uint32_t last = 0;
    do {
        last = br.bit();
        const std::uint32_t type = br.bits(2);
        if (br.error) {
            return false;
        }
        if (type == 0) {
            br.count = 0; // to the byte boundary
            if (br.pos + 4 > in.size()) {
                return false;
            }
            const std::size_t len = static_cast<std::size_t>(static_cast<unsigned char>(in[br.pos])) |
                                    (static_cast<std::size_t>(static_cast<unsigned char>(in[br.pos + 1])) << 8);
            br.pos += 4; // LEN and its complement
            if (br.pos + len > in.size()) {
                return false;
            }
            out.append(in.substr(br.pos, len));
            br.pos += len;
        } else if (type == 1) {
            std::array<std::uint8_t, 288> l{};
            std::fill(l.begin(), l.begin() + 144, std::uint8_t{8});
            std::fill(l.begin() + 144, l.begin() + 256, std::uint8_t{9});
            std::fill(l.begin() + 256, l.begin() + 280, std::uint8_t{7});
            std::fill(l.begin() + 280, l.end(), std::uint8_t{8});
            std::array<std::uint8_t, 30> d{};
            d.fill(5);
            Huffman lit;
            Huffman dist;
            build(lit, l.data(), l.size());
            build(dist, d.data(), d.size());
            if (!inflate_codes(br, lit, dist, out, most)) {
                return false;
            }
        } else if (type == 2) {
            const std::size_t nlen = br.bits(5) + 257;
            const std::size_t ndist = br.bits(5) + 1;
            const std::size_t ncode = br.bits(4) + 4;
            static constexpr std::uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            std::array<std::uint8_t, 19> cl{};
            for (std::size_t i = 0; i < ncode; ++i) {
                cl[kOrder[i]] = static_cast<std::uint8_t>(br.bits(3));
            }
            Huffman lencode;
            build(lencode, cl.data(), cl.size());
            std::array<std::uint8_t, 320> lengths{};
            std::size_t i = 0;
            while (i < nlen + ndist) {
                const int sym = decode(br, lencode);
                if (sym < 0 || br.error) {
                    return false;
                }
                if (sym < 16) {
                    lengths[i++] = static_cast<std::uint8_t>(sym);
                    continue;
                }
                std::uint8_t value = 0;
                std::size_t repeat = 0;
                if (sym == 16) {
                    if (i == 0) {
                        return false;
                    }
                    value = lengths[i - 1];
                    repeat = 3 + br.bits(2);
                } else if (sym == 17) {
                    repeat = 3 + br.bits(3);
                } else {
                    repeat = 11 + br.bits(7);
                }
                if (i + repeat > nlen + ndist) {
                    return false;
                }
                for (std::size_t k = 0; k < repeat; ++k) {
                    lengths[i++] = value;
                }
            }
            Huffman lit;
            Huffman dist;
            build(lit, lengths.data(), nlen);
            build(dist, lengths.data() + nlen, ndist);
            if (!inflate_codes(br, lit, dist, out, most)) {
                return false;
            }
        } else {
            return false;
        }
        if (out.size() > most) {
            return false;
        }
    } while (last == 0);
    return true;
}

} // namespace musacad::core::io
