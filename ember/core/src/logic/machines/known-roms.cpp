/*
 * ------------------------------------------------------------------------
 * 名称：known-roms.cpp
 * 说明：已知的整机机型 ROM 表与查询的实现。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-21
 * ------------------------------------------------------------------------
 */

#include "logic/machines/known-roms.hpp"

#include <algorithm>
#include <array>

#include "shared/i18n/i18n.hpp"



namespace ember::logic::machines {

using ::ember::i18n::tr;

using ::ember::i18n::trNoop;

namespace {

/** 已知 ROM 表：校验值取自各机型的真实 ROM 文件。 */
constexpr std::array<KnownRom, 29> KNOWN_ROMS{{
    {0x40A4C574U, "sb97", "SB97"},
    {0xE07BD2C3U, "sb2000", "SB2000"},
    {0xB3D11A3CU, "bbg1", trNoop("软驱一号")},
    {0x8C8FE800U, "bbg98", trNoop("98型")},
    {0x8E6B53DAU, "pec9588", "PEC-9588"},
    {0xF1371ED2U, "pec9388", "PEC-9388"},
    {0x6EEF8BB7U, "pec586", "PEC-586"},
    {0x05F958C4U, "pec586", "PEC-686F"},
    {0x3DF65263U, "yuxingc", "V7.0"},
    {0x6BA6BD80U, "yuxingc", "V8.0-C"},
    {0x2B1B969EU, "yuxingd", "V8.2-D"},
    {0xA70FD0F3U, "yuxingd", "V8.3-D"},
    {0x6085FEE8U, "yuxing98", "V9.0-98"},
    {0x2A1E4D89U, "yuxing98", "V9.2-98"},
    {0x5C6CE13EU, "yuxingf", "V9.2-F"},
    {0xC8FBEF89U, "bung", "V1.0a"},
    {0x98F2033BU, "bung", "V1.5a"},
    {0x9982BF45U, "bung", "KW2000"},
    {0xCFF8F964U, "bung", "KW3000"},
    {0xB4300B49U, "bt686", "BT686-3"},
    {0xC52DBBB9U, "bt686", "BT040"},
    {0x23C31D9FU, "cec1", "V1.1a"},
    {0xD6F01F26U, "cec1", "V1.21"},
    {0x8F8FBB4CU, "cece", "CEC-E V1.0"},
    {0x979A6ECCU, "cec2000", "CEC-2000 V3.0"},
    {0xBA210588U, "apple2", trNoop("苹果 II")},
    {0x1D05C1B1U, "apple2plus", trNoop("苹果 II+")},
    {0x281592E5U, "apple2e", trNoop("苹果 IIe")},
    {0x1D70B193U, "apple2ee", trNoop("苹果 IIe（增强版）")},
}};

}  // namespace

std::optional<KnownRom> findKnownRom(std::uint32_t crc32) {
  const auto found = std::find_if(KNOWN_ROMS.begin(), KNOWN_ROMS.end(), [crc32](const KnownRom& rom) { return rom.crc32 == crc32; });
  if (found == KNOWN_ROMS.end()) return std::nullopt;
  return *found;
}

std::string romLabel(std::uint32_t crc32, const std::string& fileName) {
  const auto rom = findKnownRom(crc32);
  if (rom) {
    const std::string key(rom->version);
    return tr(key.c_str());
  }
  return fileName;
}

}  // namespace ember::logic::machines
