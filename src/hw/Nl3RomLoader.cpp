#include "hw/Nl3RomLoader.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace nl3 {

namespace {

inline uint16_t readBE16(const uint8_t* p) {
    return static_cast<uint16_t>((uint16_t(p[0]) << 8) | p[1]);
}
inline uint32_t readBE32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8)  |  uint32_t(p[3]);
}
inline uint16_t readLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (uint16_t(p[1]) << 8));
}
inline uint32_t readLE32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint32_t onesComplementByteSum(const uint8_t* data, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; ++i) sum += data[i];
    return ~sum;
}

// Minimal canonical Huffman decoder for RFC 1951 DEFLATE
struct HuffTable {
    static constexpr int MAX_BITS = 15;
    std::array<int, MAX_BITS + 1> count{};
    std::vector<int> symbols;

    bool build(const int* lengths, int numSymbols) {
        count.fill(0);
        for (int i = 0; i < numSymbols; ++i) {
            if (lengths[i] < 0 || lengths[i] > MAX_BITS) return false;
            count[lengths[i]]++;
        }
        if (count[0] == numSymbols) {
            symbols.clear();
            return true;
        }
        std::array<int, MAX_BITS + 1> offs{};
        int left = 1;
        for (int len = 1; len <= MAX_BITS; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        offs[1] = 0;
        for (int len = 1; len < MAX_BITS; ++len) {
            offs[len + 1] = offs[len] + count[len];
        }
        symbols.assign(offs[MAX_BITS] + count[MAX_BITS], 0);
        for (int sym = 0; sym < numSymbols; ++sym) {
            if (lengths[sym] != 0) {
                symbols[offs[lengths[sym]]++] = sym;
            }
        }
        return true;
    }
};

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    bool ensure(int n) {
        while (bitCount < n) {
            if (pos >= size) return false;
            bitBuf |= uint32_t(data[pos++]) << bitCount;
            bitCount += 8;
        }
        return true;
    }

    int readBits(int n) {
        if (n == 0) return 0;
        if (!ensure(n)) return -1;
        int val = int(bitBuf & ((1u << n) - 1u));
        bitBuf >>= n;
        bitCount -= n;
        return val;
    }

    void alignByte() {
        bitBuf = 0;
        bitCount = 0;
    }

    int decode(const HuffTable& h) {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= HuffTable::MAX_BITS; ++len) {
            int b = readBits(1);
            if (b < 0) return -1;
            code |= b;
            int cnt = h.count[len];
            if (code - cnt < first) {
                return h.symbols[size_t(index + (code - first))];
            }
            index += cnt;
            first = (first + cnt) << 1;
            code <<= 1;
        }
        return -1;
    }
};

bool parseInnerOsImage(const uint8_t* buf, size_t len, Nl3RomImage& out) {
    if (len < 44) return false;
    uint16_t verWord = readBE16(buf + 0);
    uint16_t numSec  = readBE16(buf + 2);
    if (numSec < 2 || numSec > 16) return false;
    if (4 + size_t(numSec) * 20 > len) return false;

    bool foundCode = false;
    bool foundDsp  = false;

    for (uint16_t i = 0; i < numSec; ++i) {
        const uint8_t* ent = buf + 4 + i * 20;
        uint32_t off   = readBE32(ent + 4);
        uint32_t slen  = readBE32(ent + 8);
        uint32_t load  = readBE32(ent + 12);
        uint32_t csum  = readBE32(ent + 16);
        if (size_t(off) + size_t(slen) > len) return false;

        uint32_t calc = onesComplementByteSum(buf + off, slen);
        if (calc != csum) {
            out.statusMessage = "Checksum mismatch in OS section";
            return false;
        }

        if (std::memcmp(ent, "CODE", 4) == 0) {
            out.codeLoadAddr = load;
            out.code.assign(buf + off, buf + off + slen);
            foundCode = true;
        } else if (std::memcmp(ent, "DSP\0", 4) == 0) {
            out.dspLoadAddr = load;
            out.dsp.assign(buf + off, buf + off + slen);
            foundDsp = true;
        }
    }

    if (!foundCode || !foundDsp) return false;
    if (out.versionMajor == 0 && out.versionMinor == 0 && verWord > 0) {
        out.versionMajor = static_cast<uint8_t>(verWord / 100);
        out.versionMinor = static_cast<uint8_t>(verWord % 100);
    }
    out.valid = true;
    out.statusMessage = "Lead 3 OS v" + std::to_string(out.versionMajor) + "." +
                        (out.versionMinor < 10 ? "0" : "") + std::to_string(out.versionMinor) +
                        " verified (MC68331 + 6x DSP56362)";
    return true;
}

bool parseOsUpdateContainer(const uint8_t* p, size_t maxLen, Nl3RomImage& out) {
    static constexpr uint8_t kMagic[] = {
        0x43, 0x6C, 0x61, 0x76, 0x69, 0x61, ' ', 'O', 'S', ' ',
        'u', 'p', 'd', 'a', 't', 'e', ' ', 'f', 'i', 'l', 'e', ' ', 'V', '1', '.', '0', 0x00
    };
    constexpr size_t kMagicLen = sizeof(kMagic);
    static constexpr const char kModel[] = "Lead3";
    constexpr size_t kModelLen = sizeof(kModel); // includes NUL

    if (maxLen < kMagicLen + kModelLen + 8 + 4) return false;
    if (std::memcmp(p, kMagic, kMagicLen) != 0) return false;
    if (std::memcmp(p + kMagicLen, kModel, kModelLen) != 0) return false;

    const size_t hdrPos = kMagicLen + kModelLen;
    out.versionMajor = p[hdrPos + 0];
    out.versionMinor = p[hdrPos + 1];
    uint32_t bodySize = readLE32(p + hdrPos + 4);
    if (hdrPos + 8 + size_t(bodySize) > maxLen || bodySize < 16) return false;

    const uint8_t* body = p + hdrPos + 8;
    uint16_t numBlocks = readBE16(body + 2);
    if (numBlocks == 0 || numBlocks > 32) return false;
    if (4 + size_t(numBlocks) * 12 > bodySize) return false;

    std::vector<uint8_t> full;
    full.reserve(0x40000);
    for (uint16_t i = 0; i < numBlocks; ++i) {
        const uint8_t* blk = body + 4 + i * 12;
        uint32_t boff   = readBE32(blk + 0);
        uint32_t uncomp = readBE32(blk + 4);
        uint32_t comp   = readBE32(blk + 8);
        if (size_t(boff) + size_t(comp) > bodySize) return false;

        std::vector<uint8_t> chunk;
        if (!Nl3RomLoader::decompressLzo1x(body + boff, comp, chunk, uncomp)) {
            out.statusMessage = "LZO1X decompression failed on block " + std::to_string(i);
            return false;
        }
        if (chunk.size() != uncomp) {
            out.statusMessage = "LZO1X block size mismatch";
            return false;
        }
        full.insert(full.end(), chunk.begin(), chunk.end());
    }

    return parseInnerOsImage(full.data(), full.size(), out);
}

bool tryLoadFromZipBuffer(const uint8_t* data, size_t size,
                          const std::string& label, Nl3RomImage& out) {
    if (size < 22) return false;
    // Locate End of Central Directory (PK\x05\x06)
    size_t searchStart = (size > 65557) ? (size - 65557) : 0;
    size_t eocd = size;
    for (size_t i = size - 22; ; --i) {
        if (data[i] == 0x50 && data[i + 1] == 0x4B &&
            data[i + 2] == 0x05 && data[i + 3] == 0x06) {
            eocd = i;
            break;
        }
        if (i == searchStart) break;
    }
    if (eocd == size) return false;

    uint16_t numEntries = readLE16(data + eocd + 10);
    uint32_t cdOffset   = readLE32(data + eocd + 16);
    if (cdOffset >= size) return false;

    size_t pos = cdOffset;
    for (uint16_t e = 0; e < numEntries && pos + 46 <= size; ++e) {
        if (readLE32(data + pos) != 0x02014B50u) break;
        uint16_t method    = readLE16(data + pos + 10);
        uint32_t compSize  = readLE32(data + pos + 20);
        uint32_t uncompSz  = readLE32(data + pos + 24);
        uint16_t nameLen   = readLE16(data + pos + 28);
        uint16_t extraLen  = readLE16(data + pos + 30);
        uint16_t cmtLen    = readLE16(data + pos + 32);
        uint32_t locOff    = readLE32(data + pos + 42);
        pos += 46 + nameLen + extraLen + cmtLen;

        if (uncompSz < 0x10000 || uncompSz > 16 * 1024 * 1024) continue;
        if (locOff + 30 > size || readLE32(data + locOff) != 0x04034B50u) continue;
        uint16_t lNameLen  = readLE16(data + locOff + 26);
        uint16_t lExtraLen = readLE16(data + locOff + 28);
        size_t dataOff = size_t(locOff) + 30 + lNameLen + lExtraLen;
        if (dataOff + compSize > size) continue;

        std::vector<uint8_t> extracted;
        if (method == 0) {
            extracted.assign(data + dataOff, data + dataOff + compSize);
        } else if (method == 8) {
            if (!Nl3RomLoader::inflateRaw(data + dataOff, compSize, extracted, uncompSz)) {
                continue;
            }
        } else {
            continue;
        }

        if (Nl3RomLoader::loadFromMemory(extracted.data(), extracted.size(), label, out)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool Nl3RomLoader::decompressLzo1x(const uint8_t* src, size_t srcLen,
                                   std::vector<uint8_t>& out, size_t expectedLen) {
    out.clear();
    if (expectedLen > 0) out.reserve(expectedLen);
    if (srcLen < 3) return false;

    size_t ip = 0;
    auto copyMatch = [&](size_t dist, size_t mlen) -> bool {
        if (dist == 0 || dist > out.size()) return false;
        size_t mpos = out.size() - dist;
        for (size_t i = 0; i < mlen; ++i) {
            out.push_back(out[mpos + i]);
        }
        return true;
    };

    bool gotoMatch = false;
    uint32_t t = 0;

    if (src[ip] > 17) {
        t = uint32_t(src[ip++]) - 17u;
        if (ip + t >= srcLen) return false;
        out.insert(out.end(), src + ip, src + ip + t);
        ip += t;
        if (t < 4) {
            t = src[ip++];
            gotoMatch = true;
        } else {
            t = src[ip++];
            if (t < 16) {
                if (ip >= srcLen) return false;
                size_t dist = 1 + 0x0800 + (t >> 2) + (size_t(src[ip++]) << 2);
                if (!copyMatch(dist, 3)) return false;
                t = src[ip - 2] & 3u;
                if (t != 0) {
                    if (ip + t >= srcLen) return false;
                    out.insert(out.end(), src + ip, src + ip + t);
                    ip += t;
                    t = src[ip++];
                    gotoMatch = true;
                }
            } else {
                gotoMatch = true;
            }
        }
    }

    while (ip < srcLen) {
        if (!gotoMatch) {
            t = src[ip++];
            if (t < 16) {
                if (t == 0) {
                    while (ip < srcLen && src[ip] == 0) {
                        t += 255;
                        ++ip;
                    }
                    if (ip >= srcLen) return false;
                    t += 15u + src[ip++];
                }
                size_t litLen = size_t(t) + 3;
                if (ip + litLen >= srcLen) return false;
                out.insert(out.end(), src + ip, src + ip + litLen);
                ip += litLen;
                t = src[ip++];
                if (t < 16) {
                    if (ip >= srcLen) return false;
                    size_t dist = 1 + 0x0800 + (t >> 2) + (size_t(src[ip++]) << 2);
                    if (!copyMatch(dist, 3)) return false;
                    t = src[ip - 2] & 3u;
                    if (t == 0) continue;
                    if (ip + t >= srcLen) return false;
                    out.insert(out.end(), src + ip, src + ip + t);
                    ip += t;
                    t = src[ip++];
                }
            }
        }
        gotoMatch = false;

        for (;;) {
            if (t >= 64) {
                if (ip >= srcLen) return false;
                size_t dist = 1 + ((t >> 2) & 7u) + (size_t(src[ip++]) << 3);
                size_t mlen = (t >> 5) + 1;
                if (!copyMatch(dist, mlen)) return false;
            } else if (t >= 32) {
                size_t mlen = t & 31u;
                if (mlen == 0) {
                    while (ip < srcLen && src[ip] == 0) {
                        mlen += 255;
                        ++ip;
                    }
                    if (ip >= srcLen) return false;
                    mlen += 31u + src[ip++];
                }
                if (ip + 2 > srcLen) return false;
                size_t dist = 1 + (size_t(src[ip]) >> 2) + (size_t(src[ip + 1]) << 6);
                ip += 2;
                if (!copyMatch(dist, mlen + 2)) return false;
            } else if (t >= 16) {
                size_t dist = (size_t(t & 8u) << 11);
                size_t mlen = t & 7u;
                if (mlen == 0) {
                    while (ip < srcLen && src[ip] == 0) {
                        mlen += 255;
                        ++ip;
                    }
                    if (ip >= srcLen) return false;
                    mlen += 7u + src[ip++];
                }
                if (ip + 2 > srcLen) return false;
                dist += (size_t(src[ip]) >> 2) + (size_t(src[ip + 1]) << 6);
                ip += 2;
                if (dist == 0) {
                    return true; // LZO1X EOF marker (11 00 00)
                }
                dist += 0x4000;
                if (!copyMatch(dist, mlen + 2)) return false;
            } else {
                if (ip >= srcLen) return false;
                size_t dist = 1 + (t >> 2) + (size_t(src[ip++]) << 2);
                if (!copyMatch(dist, 2)) return false;
            }

            t = src[ip - 2] & 3u;
            if (t == 0) break;
            if (ip + t >= srcLen) return false;
            out.insert(out.end(), src + ip, src + ip + t);
            ip += t;
            t = src[ip++];
        }
    }
    return false;
}

bool Nl3RomLoader::inflateRaw(const uint8_t* src, size_t srcLen,
                              std::vector<uint8_t>& out, size_t expectedLen) {
    static constexpr int kLenBase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
        35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int kLenExt[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
        3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int kDistBase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
        257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int kDistExt[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
        7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int kCodeOrder[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    out.clear();
    if (expectedLen > 0) out.reserve(expectedLen);

    BitReader br{src, srcLen, 0, 0, 0};

    int bfinal = 0;
    do {
        bfinal = br.readBits(1);
        int btype = br.readBits(2);
        if (bfinal < 0 || btype < 0) return false;

        if (btype == 0) {
            br.alignByte();
            if (br.pos + 4 > br.size) return false;
            uint16_t len  = readLE16(br.data + br.pos);
            uint16_t nlen = readLE16(br.data + br.pos + 2);
            br.pos += 4;
            if ((len ^ 0xFFFFu) != nlen) return false;
            if (br.pos + len > br.size) return false;
            out.insert(out.end(), br.data + br.pos, br.data + br.pos + len);
            br.pos += len;
        } else if (btype == 1 || btype == 2) {
            HuffTable litLenHuff, distHuff;
            if (btype == 1) {
                int ll[288], dl[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                if (!litLenHuff.build(ll, 288) || !distHuff.build(dl, 32)) return false;
            } else {
                int hlit  = br.readBits(5) + 257;
                int hdist = br.readBits(5) + 1;
                int hclen = br.readBits(4) + 4;
                if (hlit > 286 || hdist > 30 || hclen > 19) return false;

                int cl[19] = {};
                for (int i = 0; i < hclen; ++i) {
                    int v = br.readBits(3);
                    if (v < 0) return false;
                    cl[kCodeOrder[i]] = v;
                }
                HuffTable codeHuff;
                if (!codeHuff.build(cl, 19)) return false;

                std::vector<int> lengths(size_t(hlit + hdist), 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    int sym = br.decode(codeHuff);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lengths[size_t(idx++)] = sym;
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        int rep = br.readBits(2) + 3;
                        if (rep < 3 || idx + rep > hlit + hdist) return false;
                        int prev = lengths[size_t(idx - 1)];
                        for (int r = 0; r < rep; ++r) lengths[size_t(idx++)] = prev;
                    } else if (sym == 17) {
                        int rep = br.readBits(3) + 3;
                        if (rep < 3 || idx + rep > hlit + hdist) return false;
                        idx += rep;
                    } else if (sym == 18) {
                        int rep = br.readBits(7) + 11;
                        if (rep < 11 || idx + rep > hlit + hdist) return false;
                        idx += rep;
                    } else {
                        return false;
                    }
                }
                if (!litLenHuff.build(lengths.data(), hlit)) return false;
                if (!distHuff.build(lengths.data() + hlit, hdist)) return false;
            }

            for (;;) {
                int sym = br.decode(litLenHuff);
                if (sym < 0) return false;
                if (sym < 256) {
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return false;
                    int ext = br.readBits(kLenExt[lidx]);
                    if (ext < 0) return false;
                    int matchLen = kLenBase[lidx] + ext;

                    int dsym = br.decode(distHuff);
                    if (dsym < 0 || dsym >= 30) return false;
                    int dext = br.readBits(kDistExt[dsym]);
                    if (dext < 0) return false;
                    size_t dist = size_t(kDistBase[dsym] + dext);
                    if (dist == 0 || dist > out.size()) return false;
                    size_t mpos = out.size() - dist;
                    for (int k = 0; k < matchLen; ++k) {
                        out.push_back(out[mpos + size_t(k)]);
                    }
                }
            }
        } else {
            return false;
        }
    } while (!bfinal);

    return true;
}

bool Nl3RomLoader::loadFromMemory(const uint8_t* data, size_t size,
                                  const std::string& sourceLabel, Nl3RomImage& out) {
    out = Nl3RomImage{};
    out.sourcePath = sourceLabel;
    if (!data || size < 64) {
        out.statusMessage = "File too small to be a Lead 3 OS image";
        return false;
    }

    // 1. ZIP archive?
    if (data[0] == 0x50 && data[1] == 0x4B && data[2] == 0x03 && data[3] == 0x04) {
        if (tryLoadFromZipBuffer(data, size, sourceLabel, out)) return true;
    }

    // 2. Direct OS update container or Windows PE updater containing it
    static constexpr uint8_t kMarker[] = {
        0x43, 0x6C, 0x61, 0x76, 0x69, 0x61, ' ', 'O', 'S', ' ',
        'u', 'p', 'd', 'a', 't', 'e', ' ', 'f', 'i', 'l', 'e', ' ', 'V', '1', '.', '0', 0x00,
        'L', 'e', 'a', 'd', '3', 0x00
    };
    constexpr size_t kMarkerLen = sizeof(kMarker);
    for (size_t i = 0; i + kMarkerLen < size; ++i) {
        if (data[i] == 0x43 && std::memcmp(data + i, kMarker, kMarkerLen) == 0) {
            if (parseOsUpdateContainer(data + i, size - i, out)) {
                return true;
            }
        }
    }

    // 3. Already-decompressed inner OS image (DSP + CODE)
    if (parseInnerOsImage(data, size, out)) {
        return true;
    }

    if (out.statusMessage.empty()) {
        out.statusMessage = "Not a recognized Lead 3 OS image (.zip, Update .exe, or .bin)";
    }
    return false;
}

bool Nl3RomLoader::loadFromFile(const std::string& path, Nl3RomImage& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        out = Nl3RomImage{};
        out.statusMessage = "Unable to open ROM file: " + path;
        return false;
    }
    auto sz = f.tellg();
    if (sz <= 0 || sz > 32 * 1024 * 1024) {
        out = Nl3RomImage{};
        out.statusMessage = "Invalid ROM file size";
        return false;
    }
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(buf.data()), sz)) {
        out = Nl3RomImage{};
        out.statusMessage = "Failed reading ROM file";
        return false;
    }
    return loadFromMemory(buf.data(), buf.size(), path, out);
}

std::string Nl3RomLoader::findDefaultRomPath() {
    namespace fs = std::filesystem;
    std::vector<fs::path> searchDirs;

    if (const char* up = std::getenv("USERPROFILE")) {
        fs::path home(up);
        searchDirs.push_back(home / "Documents" / "OpenAM-NL3-HW" / "ROMs");
        searchDirs.push_back(home / "Documents" / "OpenNL3" / "ROMs");
        searchDirs.push_back(home / "Downloads");
    }
    if (const char* h = std::getenv("HOME")) {
        fs::path home(h);
        searchDirs.push_back(home / "Documents" / "OpenAM-NL3-HW" / "ROMs");
        searchDirs.push_back(home / "Documents" / "OpenNL3" / "ROMs");
        searchDirs.push_back(home / "Downloads");
    }
    searchDirs.push_back(fs::current_path());
    searchDirs.push_back(fs::current_path() / "roms");

    auto matchesNl3 = [](const std::string& name) {
        std::string low = name;
        std::transform(low.begin(), low.end(), low.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        bool isNl3 = (low.find("lead 3") != std::string::npos) ||
                     (low.find("lead3") != std::string::npos) ||
                     (low.find("nl3") != std::string::npos);
        bool okExt = (low.size() >= 4 &&
                      (low.compare(low.size() - 4, 4, ".zip") == 0 ||
                       low.compare(low.size() - 4, 4, ".exe") == 0 ||
                       low.compare(low.size() - 4, 4, ".bin") == 0));
        return isNl3 && okExt;
    };

    for (const auto& dir : searchDirs) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (matchesNl3(entry.path().filename().string())) {
                Nl3RomImage probe;
                if (loadFromFile(entry.path().string(), probe) && probe.valid) {
                    return entry.path().string();
                }
            }
        }
    }
    return {};
}

} // namespace nl3
