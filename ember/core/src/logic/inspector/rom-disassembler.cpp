/*
 * ------------------------------------------------------------------------
 * 名称：rom-disassembler.cpp
 * 说明：按代码与数据标记（CDL）反汇编整块 PRG 的实现，见 rom-disassembler.hpp。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-10
 * ------------------------------------------------------------------------
 */

#include "logic/inspector/rom-disassembler.hpp"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

#include "contracts/hardware/machine-debugger.hpp"
#include "contracts/inspector/inspector-error.hpp"
#include "shared/errors/core-error.hpp"

namespace ember::logic::inspector {

namespace api = contracts::inspector;
namespace hw = contracts::hardware;

namespace {

/**
 * 官方指令表：每项前三个字母是助记符，第四个字母是寻址方式：
 * i 隐含、a 累加器、m 立即数、z 零页、x 零页 X、y 零页 Y、A 绝对、X 绝对 X、Y 绝对 Y、n 间接、
 * p (零页,X)、q (零页),Y、r 相对；"---" 是非官方指令，当数据处理。
 */
constexpr const char* TABLE[256] = {
    "BRKi", "ORAp", "---",  "---",  "---",  "ORAz", "ASLz", "---",  "PHPi", "ORAm", "ASLa", "---",  "---",  "ORAA", "ASLA", "---",  //
    "BPLr", "ORAq", "---",  "---",  "---",  "ORAx", "ASLx", "---",  "CLCi", "ORAY", "---",  "---",  "---",  "ORAX", "ASLX", "---",  //
    "JSRA", "ANDp", "---",  "---",  "BITz", "ANDz", "ROLz", "---",  "PLPi", "ANDm", "ROLa", "---",  "BITA", "ANDA", "ROLA", "---",  //
    "BMIr", "ANDq", "---",  "---",  "---",  "ANDx", "ROLx", "---",  "SECi", "ANDY", "---",  "---",  "---",  "ANDX", "ROLX", "---",  //
    "RTIi", "EORp", "---",  "---",  "---",  "EORz", "LSRz", "---",  "PHAi", "EORm", "LSRa", "---",  "JMPA", "EORA", "LSRA", "---",  //
    "BVCr", "EORq", "---",  "---",  "---",  "EORx", "LSRx", "---",  "CLIi", "EORY", "---",  "---",  "---",  "EORX", "LSRX", "---",  //
    "RTSi", "ADCp", "---",  "---",  "---",  "ADCz", "RORz", "---",  "PLAi", "ADCm", "RORa", "---",  "JMPn", "ADCA", "RORA", "---",  //
    "BVSr", "ADCq", "---",  "---",  "---",  "ADCx", "RORx", "---",  "SEIi", "ADCY", "---",  "---",  "---",  "ADCX", "RORX", "---",  //
    "---",  "STAp", "---",  "---",  "STYz", "STAz", "STXz", "---",  "DEYi", "---",  "TXAi", "---",  "STYA", "STAA", "STXA", "---",  //
    "BCCr", "STAq", "---",  "---",  "STYx", "STAx", "STXy", "---",  "TYAi", "STAY", "TXSi", "---",  "---",  "STAX", "---",  "---",  //
    "LDYm", "LDAp", "LDXm", "---",  "LDYz", "LDAz", "LDXz", "---",  "TAYi", "LDAm", "TAXi", "---",  "LDYA", "LDAA", "LDXA", "---",  //
    "BCSr", "LDAq", "---",  "---",  "LDYx", "LDAx", "LDXy", "---",  "CLVi", "LDAY", "TSXi", "---",  "LDYX", "LDAX", "LDXY", "---",  //
    "CPYm", "CMPp", "---",  "---",  "CPYz", "CMPz", "DECz", "---",  "INYi", "CMPm", "DEXi", "---",  "CPYA", "CMPA", "DECA", "---",  //
    "BNEr", "CMPq", "---",  "---",  "---",  "CMPx", "DECx", "---",  "CLDi", "CMPY", "---",  "---",  "---",  "CMPX", "DECX", "---",  //
    "CPXm", "SBCp", "---",  "---",  "CPXz", "SBCz", "INCz", "---",  "INXi", "SBCm", "NOPi", "---",  "CPXA", "SBCA", "INCA", "---",  //
    "BEQr", "SBCq", "---",  "---",  "---",  "SBCx", "INCx", "---",  "SEDi", "SBCY", "---",  "---",  "---",  "SBCX", "INCX", "---",  //
};

/** 一个 bank 在 PRG 里的位置。 */
struct Bank {
  std::size_t start{0};
  std::size_t length{0};
  std::uint16_t org{0};
};

/** 一条解码出的指令。 */
struct Decoded {
  std::size_t length{1};
  std::string mnemonic;
  char mode{'i'};
  std::uint8_t operandLow{0};
  std::uint8_t operandHigh{0};
};

/** 指令的字节数。 */
std::size_t lengthOfMode(char mode) {
  switch (mode) {
    case 'i':
    case 'a':
      return 1;
    case 'A':
    case 'X':
    case 'Y':
    case 'n':
      return 3;
    default:
      return 2;
  }
}

/** 在 bank 的 offset 处解码一条官方指令；是非官方指令或超出 bank 末尾时返回空。 */
std::optional<Decoded> decode(std::span<const std::uint8_t> prg, const Bank& bank, std::size_t offset) {
  const char* entry = TABLE[prg[bank.start + offset]];
  if (entry[0] == '-') return std::nullopt;
  Decoded result;
  result.mnemonic.assign(entry, 3);
  result.mode = entry[3];
  result.length = lengthOfMode(result.mode);
  if (offset + result.length > bank.length) return std::nullopt;
  if (result.length > 1) result.operandLow = prg[bank.start + offset + 1];
  if (result.length > 2) result.operandHigh = prg[bank.start + offset + 2];
  return result;
}

std::string hex(std::uint32_t value, int digits) {
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%0*X", digits, value);
  return buffer;
}

/** 标号：子程序入口 sub_，其余 loc_；后面是 bank 序号与 CPU 地址。 */
std::string labelName(bool sub, std::size_t bank, std::uint16_t address) { return std::string(sub ? "sub_" : "loc_") + hex(static_cast<std::uint32_t>(bank), 2) + "_" + hex(address, 4); }

}  // namespace

DisassembleResult disassemblePrg(std::span<const std::uint8_t> prg, std::span<const std::uint8_t> flags, const DisassembleOptions& options) {
  if (prg.empty()) throw shared::CoreError(api::ERROR_INVALID_CDL, "PRG 是空的，没有可以反汇编的内容");
  if (flags.size() != prg.size()) {
    throw shared::CoreError(api::ERROR_INVALID_CDL, "代码与数据标记有 " + std::to_string(flags.size()) + " 字节，与 PRG 的 " + std::to_string(prg.size()) + " 字节不一样长，不是这个卡带的标记");
  }
  if (options.bankSize == 0 || options.bankSize > 0x10000) throw shared::CoreError(api::ERROR_INVALID_CDL, "bankSize 要在 1 到 65536 之间");

  std::vector<Bank> banks;
  for (std::size_t start = 0; start < prg.size(); start += options.bankSize) {
    banks.push_back({start, std::min(options.bankSize, prg.size() - start), options.org});
  }
  banks.back().org = options.lastBankOrg;

  // 目标地址落在哪个 bank 的哪个偏移：先看自己所在的 bank，再看固定 bank
  const auto resolve = [&](std::size_t from, std::uint16_t target) -> std::optional<std::pair<std::size_t, std::size_t>> {
    const auto inside = [&](std::size_t index) { return target >= banks[index].org && static_cast<std::size_t>(target - banks[index].org) < banks[index].length; };
    if (inside(from)) return std::make_pair(from, static_cast<std::size_t>(target - banks[from].org));
    const std::size_t last = banks.size() - 1;
    if (last != from && inside(last)) return std::make_pair(last, static_cast<std::size_t>(target - banks[last].org));
    return std::nullopt;
  };

  // 第一遍：收集标号（true 表示子程序入口）
  std::map<std::pair<std::size_t, std::size_t>, bool> labels;
  // 每个字节是不是某条指令的操作数
  std::vector<bool> operandByte(prg.size(), false);
  const auto addLabel = [&](const std::pair<std::size_t, std::size_t>& key, bool sub) {
    auto [it, inserted] = labels.emplace(key, sub);
    if (!inserted && sub) it->second = true;
  };
  for (std::size_t index = 0; index < banks.size(); ++index) {
    const Bank& bank = banks[index];
    for (std::size_t offset = 0; offset < bank.length;) {
      const std::uint8_t flag = flags[bank.start + offset];
      if ((flag & hw::CDL_SUB_ENTRY) != 0) addLabel({index, offset}, true);
      else if ((flag & hw::CDL_JUMP_TARGET) != 0) addLabel({index, offset}, false);
      const auto code = (flag & hw::CDL_CODE) != 0 ? decode(prg, bank, offset) : std::nullopt;
      if (!code.has_value()) {
        ++offset;
        continue;
      }
      const bool branch = code->mode == 'r';
      const bool direct = code->mode == 'A' && (code->mnemonic == "JSR" || code->mnemonic == "JMP");
      if (branch || direct) {
        const auto target = branch ? static_cast<std::uint16_t>(bank.org + offset + 2 + static_cast<std::int8_t>(code->operandLow)) : static_cast<std::uint16_t>(code->operandLow | (code->operandHigh << 8));
        if (const auto where = resolve(index, target)) addLabel(*where, code->mnemonic == "JSR");
      }
      for (std::size_t part = 1; part < code->length; ++part) operandByte[bank.start + offset + part] = true;
      offset += code->length;
    }
  }
  // 标号不能落在某条指令的操作数字节上，否则写不出来
  for (auto it = labels.begin(); it != labels.end();) {
    it = operandByte[banks[it->first.first].start + it->first.second] ? labels.erase(it) : std::next(it);
  }

  // 按目标地址取标号名：目标不在已知 bank 里或没有标号时返回空
  const auto labelFor = [&](std::size_t from, std::uint16_t target) -> std::optional<std::string> {
    const auto where = resolve(from, target);
    if (!where.has_value()) return std::nullopt;
    const auto found = labels.find(*where);
    if (found == labels.end()) return std::nullopt;
    return labelName(found->second, where->first, target);
  };

  // 第二遍：写出源文本
  DisassembleResult result;
  result.banks = banks.size();
  result.labels = labels.size();
  auto& lines = result.lines;
  lines.push_back("; " + (options.title.empty() ? std::string("PRG 反汇编") : options.title));
  lines.push_back("; 由 Ember 的 emu_disasm 按代码与数据标记（CDL）生成：标了代码的字节写成指令，其余写成 .byte。");
  lines.push_back("; 每个 bank 一段（.segment），要重新汇编需要自己写 ca65 的链接配置；非官方指令也写成 .byte。");
  for (std::size_t index = 0; index < banks.size(); ++index) {
    const Bank& bank = banks[index];
    lines.push_back("");
    lines.push_back("; ---- bank " + hex(static_cast<std::uint32_t>(index), 2) + "  文件偏移 $" + hex(static_cast<std::uint32_t>(bank.start), 6) + "  CPU $" + hex(bank.org, 4) + "-$" + hex(static_cast<std::uint32_t>(bank.org + bank.length - 1), 4) + " ----");
    lines.push_back(".segment \"BANK" + hex(static_cast<std::uint32_t>(index), 2) + "\"");
    std::string dataLine;
    std::size_t dataCount = 0;
    std::uint16_t dataAddress = 0;
    const auto flushData = [&] {
      if (dataCount == 0) return;
      lines.push_back("    .byte " + dataLine + "  ; $" + hex(dataAddress, 4));
      dataLine.clear();
      dataCount = 0;
    };
    for (std::size_t offset = 0; offset < bank.length;) {
      const auto address = static_cast<std::uint16_t>(bank.org + offset);
      if (const auto label = labels.find({index, offset}); label != labels.end()) {
        flushData();
        lines.push_back(labelName(label->second, index, address) + ":");
      }
      const auto code = (flags[bank.start + offset] & hw::CDL_CODE) != 0 ? decode(prg, bank, offset) : std::nullopt;
      if (!code.has_value()) {
        if (dataCount == 0) dataAddress = address;
        if (!dataLine.empty()) dataLine += ",";
        dataLine += "$" + hex(prg[bank.start + offset], 2);
        ++result.dataBytes;
        if (++dataCount == 16) flushData();
        ++offset;
        continue;
      }
      flushData();
      const std::uint16_t absolute = static_cast<std::uint16_t>(code->operandLow | (code->operandHigh << 8));
      std::string operand;
      const bool call = code->mnemonic == "JSR" || code->mnemonic == "JMP";
      switch (code->mode) {
        case 'i':
          break;
        case 'a':
          operand = "A";
          break;
        case 'm':
          operand = "#$" + hex(code->operandLow, 2);
          break;
        case 'z':
          operand = "$" + hex(code->operandLow, 2);
          break;
        case 'x':
          operand = "$" + hex(code->operandLow, 2) + ",X";
          break;
        case 'y':
          operand = "$" + hex(code->operandLow, 2) + ",Y";
          break;
        case 'p':
          operand = "($" + hex(code->operandLow, 2) + ",X)";
          break;
        case 'q':
          operand = "($" + hex(code->operandLow, 2) + "),Y";
          break;
        case 'n':
          operand = "($" + hex(absolute, 4) + ")";
          break;
        case 'r': {
          const auto target = static_cast<std::uint16_t>(address + 2 + static_cast<std::int8_t>(code->operandLow));
          operand = labelFor(index, target).value_or("$" + hex(target, 4));
          break;
        }
        default: {
          // 绝对寻址：目标在已知 bank 里的跳转与调用用标号，值小于 $100 的要写 a: 强制绝对寻址
          std::string text = "$" + hex(absolute, 4);
          if (call && code->mode == 'A') {
            if (const auto name = labelFor(index, absolute)) text = *name;
          } else if (absolute < 0x100) {
            text = "a:" + text;
          }
          operand = text + (code->mode == 'X' ? ",X" : (code->mode == 'Y' ? ",Y" : ""));
          break;
        }
      }
      lines.push_back("    " + code->mnemonic + (operand.empty() ? "" : " " + operand));
      result.codeBytes += code->length;
      offset += code->length;
    }
    flushData();
  }
  return result;
}

}  // namespace ember::logic::inspector
