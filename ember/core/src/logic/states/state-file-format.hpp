/*
 * ------------------------------------------------------------------------
 * 名称：state-file-format.hpp
 * 说明：即时存档文件（.es）的格式：文件头加主机状态的字节块。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * 备注：格式（小端）：魔数 "EMST"、版本 u32（目前 2）、
 *       标识长度 u16 与标识（机型与卡带）、制式长度 u8 与制式（空，或 auto、ntsc、pal、dendy）、
 *       存档时间 u64（Unix 秒）、帧号 u64、主机状态的字节数 u64、主机状态；
 *       文件是不可信输入，解码时逐项检查长度与制式的取值。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ember::logic::states {

/** 解码出来的存档文件。 */
struct StateFileContent {
  /** 机型与卡带的标识。 */
  std::string identity;
  /** 存档时手动选的制式：空（不带制式），或 auto、ntsc、pal、dendy。 */
  std::string region;
  std::uint64_t savedAt{0};
  std::uint64_t frame{0};
  /** 主机状态的字节块。 */
  std::vector<std::uint8_t> machine;
};

/** 编码成文件内容。 */
[[nodiscard]] std::vector<std::uint8_t> encodeStateFile(const StateFileContent& content);

/** 解码；格式不对（魔数、版本、长度）时返回空。 */
[[nodiscard]] std::optional<StateFileContent> decodeStateFile(std::span<const std::uint8_t> bytes);

}  // namespace ember::logic::states
