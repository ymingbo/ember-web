/*
 * ------------------------------------------------------------------------
 * 名称：rom-disassembler.hpp
 * 说明：按代码与数据标记（CDL）把整块 PRG 反汇编成 ca65 语法的汇编源文本。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * 备注：纯算法，不碰文件与内存空间。
 *       每个 bank 一段（.segment "BANKnn"），标了代码的字节反汇编成指令，
 *       其余字节写成 .byte；跳转、调用、分支的目标按 bank 内与固定 bank 解析成标号。
 *       输出供阅读与进一步整理，链接配置要自己写。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ember::logic::inspector {

/** 反汇编的参数。 */
struct DisassembleOptions {
  /** 每个 bank 在 CPU 地址空间里的起始地址。 */
  std::uint16_t org{0x8000};
  /** 每个 bank 的字节数；最后一个 bank 可以更短。 */
  std::size_t bankSize{0x8000};
  /** 最后一个 bank（固定 bank）的起始地址；没有给时与 org 相同。 */
  std::uint16_t lastBankOrg{0x8000};
  /** 写进文件头注释的说明。 */
  std::string title;
};

/** 反汇编的结果。 */
struct DisassembleResult {
  std::vector<std::string> lines;
  std::size_t banks{0};
  std::size_t codeBytes{0};
  std::size_t dataBytes{0};
  std::size_t labels{0};
};

/**
 * 反汇编 prg：flags 是和 prg 等长的标记（位 0 代码、位 1 数据、位 2 跳转目标、位 3 子程序入口）。
 * @throws shared::CoreError inspector.invalidCdl（标记与 PRG 不等长，或参数不合格）。
 */
[[nodiscard]] DisassembleResult disassemblePrg(std::span<const std::uint8_t> prg, std::span<const std::uint8_t> flags, const DisassembleOptions& options);

}  // namespace ember::logic::inspector
