/*
 * ------------------------------------------------------------------------
 * 名称：wav-file.hpp
 * 说明：WAV 文件编码：把单声道浮点采样编码成 16 位 PCM 的 WAV 文件内容。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-09
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <vector>

namespace ember::logic::inspector {

/** 把单声道采样（范围 -1 到 1，超出的截断）编码成 16 位 PCM 的 WAV 文件内容。 */
[[nodiscard]] std::vector<std::uint8_t> encodeWavMono16(const std::vector<float>& samples, std::uint32_t sampleRate);

}  // namespace ember::logic::inspector
