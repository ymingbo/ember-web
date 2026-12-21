/*
 * ------------------------------------------------------------------------
 * 名称：slot-cards.hpp
 * 说明：整机机型的扩展槽配置：每个槽插着哪张卡，以及读档时读取 ROM 卡文件的来源。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-13
 * 备注：槽号从 1 起。内置卡的电路编在程序里，用标识指定；ROM 卡的内容来自卡目录里的 .rom 文件。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ember::contracts::hardware {

/** 打印机接口卡。 */
inline constexpr std::string_view CARD_PRINTER = "printer";
/** Disk II 软驱接口卡。 */
inline constexpr std::string_view CARD_DISK2 = "disk2";
/** Z80 协处理卡。 */
inline constexpr std::string_view CARD_Z80 = "z80";
/** 128K 汉卡（预装汉字字库的 128K 内存卡）。 */
inline constexpr std::string_view CARD_RAM128 = "ram128";
/** 128K 内存卡（八通的 SLOT_D 用，没有字库）。 */
inline constexpr std::string_view CARD_MEMORY128 = "memory128";
/** ROM 卡：内容来自卡目录里的文件。 */
inline constexpr std::string_view CARD_ROM = "rom";

/** 一个槽里插着的卡。 */
struct SlotCard {
  /** 槽号，从 1 起。 */
  unsigned slot{0};
  /** 内置卡的标识，或 CARD_ROM。 */
  std::string card;
  /** ROM 卡的文件名（卡目录里的 .rom 文件）；内置卡为空。 */
  std::string file;
  /** ROM 卡的内容；内置卡为空。 */
  std::vector<std::uint8_t> rom;
};

/** 读卡目录里的卡文件：读档时按存档记下的文件名把 ROM 卡放回槽里。 */
class CardRomSource {
 public:
  virtual ~CardRomSource() = default;

  /** @return 文件内容；文件不存在或读不出来时为空。 */
  [[nodiscard]] virtual std::optional<std::vector<std::uint8_t>> load(const std::string& file) const = 0;
};

/** 机型开机时的扩展槽配置。 */
struct SlotCardConfig {
  /** 插着卡的槽，每个槽最多一张，没有列出的槽是空的。 */
  std::vector<SlotCard> cards;
  /** ROM 卡文件的来源；为空时读档不能换回不同的 ROM 卡。 */
  std::shared_ptr<const CardRomSource> source;
};

}  // namespace ember::contracts::hardware
