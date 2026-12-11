/*
 * ------------------------------------------------------------------------
 * 名称：debug-file-writer.hpp
 * 说明：output 契约：调试输出文件的写入：把文本或字节写成调试输出目录下的文件，供检查器保存跟踪、调用记录与代码数据标记。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-14
 * 备注：只接受不含目录的文件名，规则与截图保存相同；错误码见 screenshot-service.hpp（output.invalidFileName、output.fileFailed）。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ember::contracts::output {

/** 解码后的图片：像素按行从上到下，每像素 4 字节 RGBA。 */
struct DecodedImage {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::vector<std::uint8_t> rgba;
};

/** 调试输出文件的写入；可在任意线程调用。 */
class DebugFileWriter {
 public:
  virtual ~DebugFileWriter() = default;

  /**
   * 检查文件名：只含字母、数字、点、下划线、短横线与空格，不含目录，不以点或空格开头与结尾。
   * @throws shared::CoreError output.invalidFileName。
   */
  virtual void validateName(const std::string& name) const = 0;

  /**
   * 把文本行写成调试输出目录下的文件，每行以换行结尾；同名文件被替换。
   * @return 文件的完整路径。
   * @throws shared::CoreError output.invalidFileName、output.fileFailed。
   */
  virtual std::string writeLines(const std::string& fileName, const std::vector<std::string>& lines) = 0;

  /**
   * 把字节写成调试输出目录下的文件；同名文件被替换。
   * @return 文件的完整路径。
   * @throws shared::CoreError output.invalidFileName、output.fileFailed。
   */
  virtual std::string writeBytes(const std::string& fileName, std::span<const std::uint8_t> bytes) = 0;

  /**
   * 读调试输出目录下的一个文件的全部内容。
   * @param maxBytes 允许读的最大字节数，文件更大时报错。
   * @throws shared::CoreError output.invalidFileName、
   *   output.fileNotFound、output.fileFailed（含文件超过 maxBytes）。
   */
  virtual std::vector<std::uint8_t> readBytes(const std::string& fileName, std::size_t maxBytes) = 0;

  /**
   * 把 RGBA 像素（每像素 4 字节，不透明）编码成 PNG 字节，不写文件。
   * @throws shared::CoreError output.fileFailed（编码失败）。
   */
  virtual std::vector<std::uint8_t> encodePng(std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba) = 0;

  /**
   * 把 PNG 字节解码成 RGBA 像素；支持非隔行的灰度、
   * 调色板、RGB、带透明的各种位深（最大 8192 × 8192）。
   * @throws shared::CoreError output.fileFailed（不是有效的 PNG 或超出支持范围）。
   */
  virtual DecodedImage decodePng(std::span<const std::uint8_t> png) = 0;
};

}  // namespace ember::contracts::output
