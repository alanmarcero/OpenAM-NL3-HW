#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nl3 {

struct Nl3RomImage {
    uint8_t versionMajor = 0;
    uint8_t versionMinor = 0;

    uint32_t codeLoadAddr = 0x00100000;
    std::vector<uint8_t> code; // MC68331 OS binary (e.g. 0x317A8 bytes for v1.20)

    uint32_t dspLoadAddr = 0x00300164;
    std::vector<uint8_t> dsp;  // 6x DSP56362 firmware + wavetables (e.g. 0x7F94 bytes for v1.20)

    std::string sourcePath;
    std::string statusMessage;
    bool valid = false;
};

class Nl3RomLoader {
public:
    // Load from any supported container:
    //   - Nord Lead 3 OS v1.20 (via MIDI).zip
    //   - Nord Lead 3 OS v1.20 Update.exe
    //   - Extracted Clavia OS update payload ("Clavia OS update file V1.0\0Lead3\0...")
    //   - Already-decompressed inner OS image (containing DSP + CODE sections)
    static bool loadFromFile(const std::string& path, Nl3RomImage& out);
    static bool loadFromMemory(const uint8_t* data, size_t size,
                               const std::string& sourceLabel, Nl3RomImage& out);

    // Search standard user directories (Documents/OpenNL3/ROMs, Downloads, app dir)
    static std::string findDefaultRomPath();

    // Standalone LZO1X decompressor (exposed for unit tests)
    static bool decompressLzo1x(const uint8_t* src, size_t srcLen,
                                std::vector<uint8_t>& out, size_t expectedLen = 0);

    // Standalone RFC 1951 raw deflate decompressor (for .zip extraction)
    static bool inflateRaw(const uint8_t* src, size_t srcLen,
                           std::vector<uint8_t>& out, size_t expectedLen = 0);
};

} // namespace nl3
