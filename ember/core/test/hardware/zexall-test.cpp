/*
 * ------------------------------------------------------------------------
 * 名称：zexall-test.cpp
 * 说明：用 zexall 对 Z80 核做全指令集穷举校验：全部指令的标志组合（含未文档化的
 *       位 3、位 5）逐组算 CRC 与参考值比对，输出不含 ERROR 且以 Tests complete 结束。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-30
 * 备注：数据在 core/test/data/zexall/，来源见该目录的 README.md；
 *       CP/M 的 BDOS 输出调用在测试里模拟，不依赖操作系统。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "logic/hardware/cpu-z80/cpu-z80.hpp"

#ifndef EMBER_TEST_DATA_DIR
#error "EMBER_TEST_DATA_DIR 由 CMake 传入：测试数据目录"
#endif

namespace {

namespace hw = ember::contracts::hardware;
using ember::logic::hardware::CpuZ80;

/** 64KB 内存的假总线，累计 T 状态。 */
class ZexallRig {
 public:
  std::array<std::uint8_t, 0x10000> mem{};
  std::uint64_t tstates{0};
  std::string output;

  ZexallRig() : cpu(bus_) {
    bus_.rig = this;
    cpu.reset();
  }

  CpuZ80 cpu;

 private:
  class Bus final : public hw::Z80Bus {
   public:
    ZexallRig* rig{nullptr};
    std::uint8_t read(std::uint16_t address, unsigned tstates) override {
      rig->tstates += tstates;
      return rig->mem[address];
    }
    void write(std::uint16_t address, std::uint8_t value, unsigned tstates) override {
      rig->tstates += tstates;
      rig->mem[address] = value;
    }
    void idle(unsigned tstates) override { rig->tstates += tstates; }
  };

  Bus bus_;
};

std::vector<std::uint8_t> readZexall() {
  const std::string path = std::string(EMBER_TEST_DATA_DIR) + "/zexall/zexall.com";
  std::ifstream file(path, std::ios::binary);
  EXPECT_TRUE(file.is_open()) << "找不到 " << path;
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

TEST(CpuZ80Zexall, AllInstructionGroupsMatchReferenceCrc) {
  ZexallRig rig;
  const auto program = readZexall();
  ASSERT_EQ(program.size(), 8704u);
  for (std::size_t index = 0; index < program.size(); ++index) {
    rig.mem[0x0100 + index] = program[index];
  }

  auto regs = rig.cpu.registers();
  regs.pc = 0x0100;
  regs.sp = 0xFFFE;
  rig.cpu.setRegisters(regs);

  // PC 到 BDOS 入口就让出，测试按 CP/M 约定处理输出后模拟 RET。
  rig.cpu.setYield([&] {
    const auto pc = rig.cpu.pc();
    return pc == 0x0005 || pc == 0x0000;
  });

  bool done = false;
  // 上限防死循环：zexall 正常在几十亿 T 状态内完成。
  constexpr std::uint64_t LIMIT = 200'000'000'000ULL;
  while (!done && rig.tstates < LIMIT) {
    rig.cpu.run(1'000'000);
    auto current = rig.cpu.registers();
    if (current.pc == 0x0000) {
      done = true;
      break;
    }
    if (current.pc != 0x0005) continue;

    const std::uint8_t function = current.c;
    if (function == 9) {
      std::uint16_t at = static_cast<std::uint16_t>((current.d << 8) | current.e);
      while (rig.mem[at] != '$') {
        rig.output += static_cast<char>(rig.mem[at]);
        ++at;
      }
    } else if (function == 2) {
      rig.output += static_cast<char>(current.e);
    } else if (function == 0) {
      done = true;
      break;
    }
    // 模拟 RET：从栈弹出返回地址。
    const std::uint8_t lo = rig.mem[current.sp];
    const std::uint8_t hi = rig.mem[static_cast<std::uint16_t>(current.sp + 1)];
    current.pc = static_cast<std::uint16_t>((hi << 8) | lo);
    current.sp = static_cast<std::uint16_t>(current.sp + 2);
    rig.cpu.setRegisters(current);
  }

  EXPECT_TRUE(done) << "zexall 没有在预算内结束";
  EXPECT_NE(rig.output.find("Tests complete"), std::string::npos) << rig.output;
  EXPECT_EQ(rig.output.find("ERROR"), std::string::npos) << rig.output;
}

}  // namespace