/*
 * ------------------------------------------------------------------------
 * 名称：bung-machine-test.cpp
 * 说明：主机型号 bung（邦谷学习机）的测试：BIOS 大小、装载模式的地址译码与程序 RAM
 *       读写分组、存档 RAM、主板 RAM 与寄存器、离开装载模式后的窗口、系统模式的程序页、
 *       软盘游戏的接管与 MMC1、MMC3 接线、字符页宽度、名称表连接、外部锁存的记录、
 *       周期计数 IRQ、语音就绪位、盘片种类、鼠标报告、软复位、KW2000 与 KW3000 的识别、
 *       窗口与光盘机、字符页表的 $1800 窗口、真实 BIOS 开机。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-01
 * 备注：真实 BIOS 在仓库的 ember/roms/bung_v1.0a.rom、bung_v1.5a.rom（32KB）与
 *       bung_kw2000.rom、bung_kw3000.rom（128KB），都是纯 BIOS、没有文件头，文件不存在时跳过。
 * ------------------------------------------------------------------------
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "../support/real-rom-support.hpp"
#include "bootstrap/machines/bung/bung.hpp"
#include "contracts/hardware/hardware-error.hpp"
#include "shared/errors/core-error.hpp"
#include "shared/hash/crc32.hpp"

namespace {

namespace hw = ember::contracts::hardware;
using ember::bootstrap::BungBoard;
using ember::bootstrap::BungMachine;

/** BIOS 4K 页的大小与页数。 */
constexpr std::size_t PAGE = 0x1000;
constexpr std::size_t PAGES = BungBoard::ROM_SIZE / PAGE;

/**
 * 合成的 BIOS：每个 4K 页的第一个字节是页号，其余是 NOP；复位向量指向 $F100，
 * 那里是一个把 $00 加 1 的死循环。
 */
std::vector<std::uint8_t> syntheticBios() {
  std::vector<std::uint8_t> bios(BungBoard::ROM_SIZE, 0xEA);
  for (std::size_t page = 0; page < PAGES; ++page) bios[page * PAGE] = static_cast<std::uint8_t>(page);
  const std::size_t lastPage = (PAGES - 1) * PAGE;
  const std::uint8_t loop[] = {0xE6, 0x00, 0x4C, 0x00, 0xF1};
  std::copy(std::begin(loop), std::end(loop), bios.begin() + static_cast<std::ptrdiff_t>(lastPage) + 0x100);
  bios[BungBoard::ROM_SIZE - 4] = 0x00;
  bios[BungBoard::ROM_SIZE - 3] = 0xF1;
  return bios;
}

std::uint8_t peek(BungMachine& machine, std::uint16_t address) { return machine.peekCpuBus(address); }

/** KW BIOS 的 4K 页数。 */
constexpr std::size_t KW_PAGES = BungBoard::KW_ROM_SIZE / PAGE;
constexpr std::uint32_t KW3000_CRC = 0xCFF8F964U;

/**
 * 合成的 KW BIOS：每个 4K 页的第一个字节是页号，第 0 组最后一页的 $F100 放 program，复位向量指向它。
 */
std::vector<std::uint8_t> syntheticKwBios(const std::vector<std::uint8_t>& program = {}) {
  std::vector<std::uint8_t> bios(BungBoard::KW_ROM_SIZE, 0xEA);
  for (std::size_t page = 0; page < KW_PAGES; ++page) bios[page * PAGE] = static_cast<std::uint8_t>(page);
  const std::size_t groupLastPage = (PAGES - 1) * PAGE;
  std::copy(program.begin(), program.end(), bios.begin() + static_cast<std::ptrdiff_t>(groupLastPage) + 0x100);
  bios[groupLastPage + 0xFFC] = 0x00;
  bios[groupLastPage + 0xFFD] = 0xF1;
  return bios;
}

/** 经真实的总线写 CPU 地址（与 CPU 写一样有副作用）。 */
void poke(BungMachine& machine, std::uint16_t address, std::uint8_t value) {
  const std::uint8_t bytes[] = {value};
  machine.debugger()->writeMemory("cpu", address, bytes);
}

void pokeVideo(BungMachine& machine, std::uint16_t address, std::uint8_t value) {
  const std::uint8_t bytes[] = {value};
  machine.debugger()->writeMemory("ppu", address, bytes);
}

std::uint8_t peekVideo(BungMachine& machine, std::uint16_t address) {
  std::uint8_t value = 0;
  machine.debugger()->readMemory("ppu", address, std::span<std::uint8_t>(&value, 1));
  return value;
}

/** 通电后的合成机器。 */
struct Rig {
  Rig() : machine(syntheticBios()) { machine.powerOn(); }
  BungMachine machine;
};

/** 往程序 RAM 里每个 8K 页的第一个字节放标记（页号加 base）。 */
void markProgramPages(BungMachine& machine, unsigned pages, std::uint8_t base) {
  for (unsigned bank = 0; bank < pages; ++bank) machine.board().programRam()[bank * 0x2000] = static_cast<std::uint8_t>(base + bank);
}

/** 往字符 RAM 里每个 1K 页的第一个字节放标记（页号加 base）。 */
void markCharacterPages(BungMachine& machine, unsigned pages, std::uint8_t base) {
  for (unsigned bank = 0; bank < pages; ++bank) machine.board().characterRam()[bank * 0x400] = static_cast<std::uint8_t>(base + bank);
}

/** 软盘游戏的装载程序在内部 RAM 里留下的标记。 */
void markDiskGame(BungMachine& machine) {
  const std::uint8_t mark[] = {'F', 'C', ' ', 'G', 'A', 'M', 'E', 'S'};
  machine.debugger()->writeMemory("board.ram", 0x600, mark);
}

/**
 * 让一个软盘游戏接管机器：程序 RAM 的 16 页放标记 0x20 起，程序页号掩码为 3（16 个 8K 页），
 * 机器模式 mode，最后用 handover 写 $42FF 交出机器。
 */
void startDiskGame(BungMachine& machine, unsigned mode, std::uint8_t handover) {
  markProgramPages(machine, 16, 0x20);
  markDiskGame(machine);
  poke(machine, 0x4183, 0x30);
  poke(machine, 0x4181, static_cast<std::uint8_t>(mode << 4));
  poke(machine, 0x42FF, handover);
}

/** 把一段数据最后 4 个字节改成合适的值，让整段的 CRC-32 等于 target。 */
void forgeCrc32Tail(std::span<std::uint8_t> data, std::uint32_t target) {
  const std::size_t head = data.size() - 4;
  const auto& table = ember::shared::detail::CRC32_TABLE;
  const std::uint32_t start = ~ember::shared::crc32(std::span<const std::uint8_t>(data.data(), head));
  std::uint32_t want = ~target;
  unsigned index[4] = {};
  for (int step = 3; step >= 0; --step) {
    unsigned found = 0;
    while ((table[found] >> 24) != (want >> 24)) ++found;
    index[step] = found;
    want = (want ^ table[found]) << 8;
  }
  std::uint32_t state = start;
  for (unsigned step = 0; step < 4; ++step) {
    data[head + step] = static_cast<std::uint8_t>((state ^ index[step]) & 0xFFU);
    state = table[index[step]] ^ (state >> 8);
  }
}

/** 往机器送一个鼠标位移与按键状态。 */
void moveMouse(BungMachine& machine, double dx, double dy, std::uint8_t buttons) {
  hw::MouseInput mouse;
  mouse.kind = hw::MouseKind::Move;
  mouse.dx = dx;
  mouse.dy = dy;
  mouse.buttons = buttons;
  machine.input(mouse);
}

/** MMC1 的串行写入：五次写入之间隔几个 CPU 周期，免得被当成同一次读改写。 */
void writeMmc1(BungMachine& machine, std::uint16_t address, std::uint8_t value) {
  for (int bit = 0; bit < 5; ++bit) {
    poke(machine, address, static_cast<std::uint8_t>((value >> bit) & 1U));
    machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 4);
  }
}

TEST(BungMachine, RejectsABiosOfTheWrongSize) {
  try {
    BungMachine machine(std::vector<std::uint8_t>(BungBoard::ROM_SIZE / 2, 0));
    FAIL() << "应该抛出异常";
  } catch (const ember::shared::CoreError& error) {
    EXPECT_EQ(error.code(), hw::ERROR_INVALID_ARGUMENT);
  }
}

// ---------------------------------------------------------------- 装载模式

TEST(BungMachine, LoadModeShowsTheBiosPageNamedByTheRegisterAtE000AndTheLastPageAtF000) {
  Rig rig;
  EXPECT_EQ(peek(rig.machine, 0xE000), 0) << "上电后 $4180 为 0：$E000 是第 0 页";
  EXPECT_EQ(peek(rig.machine, 0xF000), PAGES - 1);
  poke(rig.machine, 0x4180, 0x03);
  EXPECT_EQ(peek(rig.machine, 0xE000), 3);
  EXPECT_EQ(peek(rig.machine, 0xF000), PAGES - 1) << "$F000 一直是最后一页";
  poke(rig.machine, 0x4180, 0x83);
  EXPECT_EQ(peek(rig.machine, 0xE000), 3) << "位 7 是存档 RAM 的开关，不影响 BIOS 页";
}

TEST(BungMachine, OnlyBiosGroupZeroHasContent) {
  Rig rig;
  poke(rig.machine, 0x41AF, 0x01);
  EXPECT_EQ(peek(rig.machine, 0xF000), 0) << "第 1 组没有内容，读出 0";
  EXPECT_EQ(peek(rig.machine, 0xE000), 0);
  poke(rig.machine, 0x41AF, 0x00);
  EXPECT_EQ(peek(rig.machine, 0xF000), PAGES - 1);
}

TEST(BungMachine, ProgramRamHasSeparateReadAndWriteGroupsAndSixThousandIsTheGroupsTail) {
  Rig rig;
  poke(rig.machine, 0x4190, 2);
  poke(rig.machine, 0x4191, 5);
  poke(rig.machine, 0x8000, 0xAA);
  poke(rig.machine, 0x6000, 0xBB);
  EXPECT_EQ(rig.machine.board().programRam()[5 * 0x8000], 0xAA) << "写入落在写组";
  EXPECT_EQ(rig.machine.board().programRam()[5 * 0x8000 + 0x6000], 0xBB) << "$6000 是写组的后 8K";
  EXPECT_EQ(peek(rig.machine, 0x8000), 0) << "读组还是第 2 组";
  poke(rig.machine, 0x4190, 5);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0xAA);
  EXPECT_EQ(peek(rig.machine, 0x6000), 0xBB);
  poke(rig.machine, 0xE000, 0x11);
  EXPECT_NE(peek(rig.machine, 0xE000), 0x11) << "$E000 以上是 ROM，写入忽略";
}

TEST(BungMachine, TheSaveRamWindowReplacesSixThousandWhileBitSevenOfTheBiosRegisterIsSet) {
  Rig rig;
  poke(rig.machine, 0x4191, 1);
  poke(rig.machine, 0x6000, 0x11);
  poke(rig.machine, 0x4180, 0x80);
  poke(rig.machine, 0x6000, 0x22);
  EXPECT_EQ(peek(rig.machine, 0x6000), 0x22);
  EXPECT_EQ(rig.machine.board().saveRam()[0], 0x22);
  EXPECT_EQ(rig.machine.board().programRam()[0x8000 + 0x6000], 0x11) << "之前写进程序 RAM 的不受影响";
  poke(rig.machine, 0x41AF, 0x01);
  EXPECT_EQ(peek(rig.machine, 0x6000), 0) << "$41AF 位 1-0 选存档 RAM 的 8K 页";
  poke(rig.machine, 0x6000, 0x33);
  EXPECT_EQ(rig.machine.board().saveRam()[0x2000], 0x33);
}

TEST(BungMachine, BoardRamKeepsWhatIsWrittenToAddressesTheRegistersDoNotHandle) {
  Rig rig;
  poke(rig.machine, 0x4200, 0x5A);
  poke(rig.machine, 0x5FFF, 0xA5);
  EXPECT_EQ(peek(rig.machine, 0x4200), 0x5A);
  EXPECT_EQ(peek(rig.machine, 0x5FFF), 0xA5);
  EXPECT_EQ(rig.machine.board().boardRam()[0x0200], 0x5A);
  EXPECT_EQ(rig.machine.board().boardRam()[0x1FFF], 0xA5);
}

TEST(BungMachine, RegistersKeepTheirValueAndOnlySomeReadBack) {
  Rig rig;
  poke(rig.machine, 0x4192, 0x77);
  EXPECT_EQ(rig.machine.board().registers()[0x12], 0x77);
  EXPECT_EQ(peek(rig.machine, 0x4192), 0x77) << "没有专门处理的寄存器写入同时落在主板 RAM 里";
  poke(rig.machine, 0x4182, 0x20);
  EXPECT_EQ(rig.machine.board().registers()[0x02], 0x20);
  EXPECT_EQ(peek(rig.machine, 0x4182), 0) << "$4182 有专门的处理，不落在主板 RAM";
  poke(rig.machine, 0x41AE, 0x6C);
  EXPECT_EQ(peek(rig.machine, 0x41AE), 0x6C);
  poke(rig.machine, 0x41AF, 0x02);
  EXPECT_EQ(peek(rig.machine, 0x41AF), 0x02);
}

// ---------------------------------------------------------------- 离开装载模式

TEST(BungMachine, WritingA42FcLeavesLoadModeAndTheBiosFillsTheWholeWindow) {
  Rig rig;
  EXPECT_TRUE(rig.machine.board().loadMode());
  poke(rig.machine, 0x42FC, 0);
  EXPECT_FALSE(rig.machine.board().loadMode());
  for (std::size_t page = 0; page < PAGES; ++page) EXPECT_EQ(peek(rig.machine, static_cast<std::uint16_t>(0x8000 + page * PAGE)), page);
  EXPECT_EQ(peek(rig.machine, 0x6000), 0) << "$6000 是存档 RAM";
  poke(rig.machine, 0x6000, 0x42);
  EXPECT_EQ(peek(rig.machine, 0x6000), 0x42);
  poke(rig.machine, 0x8000, 0x99);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0) << "ROM 不可写";
}

TEST(BungMachine, SystemModeMapsTheWindowOntoProgramRamPagesByTheWidthField) {
  Rig rig;
  markProgramPages(rig.machine, 64, 0x40);
  poke(rig.machine, 0x4183, 0xFF);
  poke(rig.machine, 0x4190, 5);
  poke(rig.machine, 0x4191, 6);
  poke(rig.machine, 0x4192, 7);
  poke(rig.machine, 0x4193, 8);
  poke(rig.machine, 0x4181, 0x10);
  poke(rig.machine, 0x42FC, 0);
  // 8K 页：四个窗口各用一个页寄存器。
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x45);
  EXPECT_EQ(peek(rig.machine, 0xA000), 0x46);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x47);
  EXPECT_EQ(peek(rig.machine, 0xE000), 0x48);
  // 16K 页：$4190 与 $4192 各管 16K。
  poke(rig.machine, 0x4190, 2);
  poke(rig.machine, 0x4192, 3);
  poke(rig.machine, 0x4181, 0x14);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x44);
  EXPECT_EQ(peek(rig.machine, 0xA000), 0x45);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x46);
  EXPECT_EQ(peek(rig.machine, 0xE000), 0x47);
  // 32K 页：只用 $4190。
  poke(rig.machine, 0x4190, 1);
  poke(rig.machine, 0x4181, 0x18);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x44);
  EXPECT_EQ(peek(rig.machine, 0xE000), 0x47);
}

TEST(BungMachine, TheProgramPageMaskCutsTheSystemPageNumbers) {
  Rig rig;
  markProgramPages(rig.machine, 64, 0x40);
  poke(rig.machine, 0x4183, 0x10);
  poke(rig.machine, 0x4190, 0x0D);
  poke(rig.machine, 0x4181, 0x10);
  poke(rig.machine, 0x42FC, 0);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x45) << "掩码为 1 时 8K 页号只留低 3 位：13 变成 5";
}

TEST(BungMachine, SystemModeWritesGoToProgramRam) {
  Rig rig;
  poke(rig.machine, 0x4183, 0xFF);
  poke(rig.machine, 0x4190, 3);
  poke(rig.machine, 0x4181, 0x10);
  poke(rig.machine, 0x42FC, 0);
  poke(rig.machine, 0x8123, 0x5C);
  EXPECT_EQ(rig.machine.board().programRam()[3 * 0x2000 + 0x123], 0x5C);
  EXPECT_EQ(peek(rig.machine, 0x8123), 0x5C);
}

// ---------------------------------------------------------------- 软盘游戏

TEST(BungMachine, HandingOverADiskGameCopiesTheProgramAndItsBankWritesBankTheProgram) {
  Rig rig;
  BungBoard& board = rig.machine.board();
  startDiskGame(rig.machine, 0, 0x00);
  EXPECT_TRUE(board.diskGame());
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x20);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x2E) << "高半固定在最后 16K";
  EXPECT_EQ(board.gameRam()[0x2000], 0x21) << "程序 RAM 复制进了游戏程序 RAM";
  // 交接值的位 7-5 为 0 时按程序页数定模式：16 页是模式 2，写入换低半 16K。
  poke(rig.machine, 0x8000, 0x03);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x26) << "写 $8000 选第 3 个 16K（8K 页 6）";
  EXPECT_EQ(peek(rig.machine, 0xA000), 0x27);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x2E);
}

TEST(BungMachine, TheGameModeFieldOfTheHandoverValueSelectsTheBankingStyle) {
  Rig rig;
  startDiskGame(rig.machine, 0, 0x80);
  poke(rig.machine, 0x8000, 0x03);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x22) << "模式 4：位 7-5 为 4，写入的位 6-4 选 32K 组，第 0 组的 $C000 是 8K 页 2";
  poke(rig.machine, 0x8000, 0x10);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x24) << "第 1 个 32K 是 8K 页 4-7";
}

TEST(BungMachine, ADiskGameWhoseProgramHasTheKnownChecksumUsesHorizontalMirroring) {
  const auto programWithChecksum = [](bool known) {
    Rig rig;
    markProgramPages(rig.machine, 16, 0x20);
    if (known) {
      auto& ram = rig.machine.board().programRam();
      forgeCrc32Tail(std::span<std::uint8_t>(ram.data(), 16 * 0x2000), 0x0B6DB15DU);
      EXPECT_EQ(ember::shared::crc32(std::span<const std::uint8_t>(ram.data(), 16 * 0x2000)), 0x0B6DB15DU);
    }
    markDiskGame(rig.machine);
    poke(rig.machine, 0x4183, 0x30);
    poke(rig.machine, 0x4181, 0x00);
    poke(rig.machine, 0x42FF, 0x00);
    pokeVideo(rig.machine, 0x2000, 0x11);
    return std::pair{peekVideo(rig.machine, 0x2400), peekVideo(rig.machine, 0x2800)};
  };
  EXPECT_EQ(programWithChecksum(true), (std::pair<std::uint8_t, std::uint8_t>{0x11, 0})) << "横向镜像：$2400 与 $2000 同页";
  EXPECT_EQ(programWithChecksum(false), (std::pair<std::uint8_t, std::uint8_t>{0, 0x11})) << "其他游戏按交接值的位 4 取垂直镜像";
}

TEST(BungMachine, AnAddressLoadedIntoTheNametableSelectsTheBootScreenCharacterPage) {
  Rig rig;
  markCharacterPages(rig.machine, 512, 0);
  poke(rig.machine, 0x42FC, 0);
  poke(rig.machine, 0x4194, 0x41);
  poke(rig.machine, 0x2006, 0x23);
  poke(rig.machine, 0x2006, 0x00);
  EXPECT_EQ(peekVideo(rig.machine, 0x1000), static_cast<std::uint8_t>((0x41 + 3 - 2) * 4)) << "名称表地址的位 9-8 为 3：第 3 行组";
  poke(rig.machine, 0x2006, 0x21);
  poke(rig.machine, 0x2006, 0x00);
  EXPECT_EQ(peekVideo(rig.machine, 0x1000), static_cast<std::uint8_t>((0x41 + 1 - 2) * 4));
  poke(rig.machine, 0x2006, 0x10);
  poke(rig.machine, 0x2006, 0x00);
  EXPECT_EQ(peekVideo(rig.machine, 0x1000), static_cast<std::uint8_t>((0x41 + 1 - 2) * 4)) << "地址不在名称表里不换页";
}

TEST(BungMachine, ADiskGameSwitchesToNtscWhenItStartsAndAHardResetGoesBackToDendy) {
  const auto frameTicks = [](Rig& rig) {
    const auto before = rig.machine.clock().now();
    rig.machine.runFrame();
    return rig.machine.clock().now() - before;
  };
  Rig rig;
  EXPECT_FALSE(rig.machine.ntsc());
  EXPECT_NEAR(rig.machine.framesPerSecond(), 50.0, 0.01);
  std::fill(rig.machine.board().programRam().begin(), rig.machine.board().programRam().end(), std::uint8_t{0xEA});
  markDiskGame(rig.machine);
  poke(rig.machine, 0x4183, 0x30);
  poke(rig.machine, 0x4181, 0x00);
  poke(rig.machine, 0x42FF, 0x00);
  ASSERT_TRUE(rig.machine.board().diskGame());
  EXPECT_FALSE(rig.machine.ntsc()) << "要等下一个帧时钟";
  for (int frame = 0; frame < 3; ++frame) rig.machine.runFrame();
  EXPECT_TRUE(rig.machine.ntsc());
  EXPECT_NEAR(rig.machine.framesPerSecond(), 60.0988, 0.001);
  EXPECT_EQ(rig.machine.fixedRegion(), hw::Region::Ntsc) << "软盘游戏换成 NTSC 后制式跟着变";
  EXPECT_NEAR(static_cast<double>(frameTicks(rig)), 262.0 * 341.0 * 5.0, 200.0);
  rig.machine.powerOn();
  EXPECT_FALSE(rig.machine.ntsc());
  EXPECT_NEAR(rig.machine.framesPerSecond(), 50.0, 0.01);
  for (int frame = 0; frame < 2; ++frame) rig.machine.runFrame();
  EXPECT_NEAR(static_cast<double>(frameTicks(rig)), 312.0 * 341.0 * 5.0, 200.0);
}

TEST(BungMachine, AnOwnGameDiskKeepsTheDendyTiming) {
  Rig rig;
  std::fill(rig.machine.board().programRam().begin(), rig.machine.board().programRam().end(), std::uint8_t{0xEA});
  markDiskGame(rig.machine);
  poke(rig.machine, 0x4183, 0x30);
  poke(rig.machine, 0x4181, 0x40);
  poke(rig.machine, 0x42FF, 0x00);
  for (int frame = 0; frame < 3; ++frame) rig.machine.runFrame();
  EXPECT_FALSE(rig.machine.ntsc());
}

TEST(BungMachine, AFirstHandoverWithoutTheDiskGameMarkIsNotADiskGame) {
  Rig rig;
  markProgramPages(rig.machine, 16, 0x20);
  poke(rig.machine, 0x42FC, 0x00);
  EXPECT_FALSE(rig.machine.board().diskGame());
  EXPECT_EQ(peek(rig.machine, 0xA000), 2) << "窗口仍是 BIOS 的页";
}

TEST(BungMachine, MmcOneGamesSelectProgramPagesThroughTheShiftRegister) {
  Rig rig;
  startDiskGame(rig.machine, 2, 0x00);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x20);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x2E);
  writeMmc1(rig.machine, 0xE000, 3);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x26) << "第 3 个 16K";
  EXPECT_EQ(peek(rig.machine, 0xA000), 0x27);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x2E) << "$C000 固定最后 16K";
}

TEST(BungMachine, MmcThreeGamesSelectEightKilobytePagesAndKeepTheLastTwoFixed) {
  Rig rig;
  startDiskGame(rig.machine, 3, 0x00);
  poke(rig.machine, 0x8000, 6);
  poke(rig.machine, 0x8001, 5);
  poke(rig.machine, 0x8000, 7);
  poke(rig.machine, 0x8001, 9);
  EXPECT_EQ(peek(rig.machine, 0x8000), 0x25);
  EXPECT_EQ(peek(rig.machine, 0xA000), 0x29);
  EXPECT_EQ(peek(rig.machine, 0xC000), 0x2E) << "倒数第二页按游戏的页数取";
  EXPECT_EQ(peek(rig.machine, 0xE000), 0x2F);
}

// ---------------------------------------------------------------- 字符页与名称表

TEST(BungMachine, InLoadModeAnyCharacterRegisterSelectsAnEightKilobytePage) {
  Rig rig;
  markCharacterPages(rig.machine, 64, 0x10);
  poke(rig.machine, 0x4198, 2);
  EXPECT_EQ(peekVideo(rig.machine, 0x0000), 0x10 + 16);
  poke(rig.machine, 0x419C, 0x42);
  EXPECT_EQ(peekVideo(rig.machine, 0x0000), 0x10 + 16) << "只有 $4198 的值有用，且只取低 6 位";
}

TEST(BungMachine, TheCharacterPageWidthFieldDecidesWhichRegistersMapWhichWindows) {
  Rig rig;
  markCharacterPages(rig.machine, 128, 0x10);
  poke(rig.machine, 0x42FC, 0);
  // 1K 页：每个寄存器管一个 1K 窗口。
  poke(rig.machine, 0x4181, 0x00);
  poke(rig.machine, 0x419B, 5);
  EXPECT_EQ(peekVideo(rig.machine, 0x0C00), 0x10 + 5);
  // 2K 页：偶数寄存器管 2K。
  poke(rig.machine, 0x4181, 0x01);
  poke(rig.machine, 0x419A, 3);
  EXPECT_EQ(peekVideo(rig.machine, 0x0800), 0x10 + 6);
  EXPECT_EQ(peekVideo(rig.machine, 0x0C00), 0x10 + 7);
  // 4K 页：每 4 个寄存器管 4K。
  poke(rig.machine, 0x4181, 0x02);
  poke(rig.machine, 0x419C, 2);
  EXPECT_EQ(peekVideo(rig.machine, 0x1000), 0x10 + 8);
  EXPECT_EQ(peekVideo(rig.machine, 0x1C00), 0x10 + 11);
  // 8K 页：只用 $4198。
  poke(rig.machine, 0x4181, 0x03);
  poke(rig.machine, 0x4198, 1);
  EXPECT_EQ(peekVideo(rig.machine, 0x0000), 0x10 + 8);
  EXPECT_EQ(peekVideo(rig.machine, 0x1C00), 0x10 + 15);
}

TEST(BungMachine, TheMirrorTypeFieldOfTheCounterRegisterConnectsTheNametables) {
  Rig rig;
  poke(rig.machine, 0x4182, 0x20);
  pokeVideo(rig.machine, 0x2000, 0x11);
  pokeVideo(rig.machine, 0x2400, 0x22);
  EXPECT_EQ(peekVideo(rig.machine, 0x2800), 0x11) << "类型 2：垂直镜像";
  EXPECT_EQ(peekVideo(rig.machine, 0x2C00), 0x22);
  poke(rig.machine, 0x4182, 0x30);
  EXPECT_EQ(peekVideo(rig.machine, 0x2400), 0x11) << "类型 3：水平镜像";
  poke(rig.machine, 0x4182, 0x00);
  EXPECT_EQ(peekVideo(rig.machine, 0x2C00), peekVideo(rig.machine, 0x2000)) << "类型 0：四个名称表都用第 0 页";
  poke(rig.machine, 0x4182, 0x10);
  pokeVideo(rig.machine, 0x2000, 0x33);
  EXPECT_EQ(peekVideo(rig.machine, 0x2C00), 0x33) << "类型 1：四个名称表都用第 1 页";
}

TEST(BungMachine, WritingTheNametableRecordsTheCharacterPageForTheExternalLatch) {
  Rig rig;
  poke(rig.machine, 0x418D, 0x02);
  poke(rig.machine, 0x4194, 0x33);
  pokeVideo(rig.machine, 0x2005, 0x41);
  pokeVideo(rig.machine, 0x2405, 0x42);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x005], 0x33);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x405], 0x33);
  poke(rig.machine, 0x4194, 0x44);
  pokeVideo(rig.machine, 0x2005, 0x43);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x005], 0x44);
  poke(rig.machine, 0x418D, 0x00);
  poke(rig.machine, 0x4194, 0x55);
  pokeVideo(rig.machine, 0x2005, 0x44);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x005], 0x44) << "位 1 为 0 时不记录";
}

// ---------------------------------------------------------------- 周期计数 IRQ

TEST(BungMachine, TheCounterRunsUpFromTheLoadedValueAndRaisesAnIrqAtTheTop) {
  Rig rig;
  poke(rig.machine, 0x4182, 0x02);
  poke(rig.machine, 0x41A1, 0xF0);
  poke(rig.machine, 0x41A2, 0xFF);
  EXPECT_EQ(rig.machine.board().counterValue(), 0xFFF0);
  EXPECT_EQ(peek(rig.machine, 0x41A1), 0xF0);
  EXPECT_EQ(peek(rig.machine, 0x41A2), 0xFF);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 100);
  EXPECT_EQ(rig.machine.board().counterValue(), 0xFFF0) << "没有允许时不走";
  EXPECT_FALSE(rig.machine.board().counterIrqPending());
  poke(rig.machine, 0x41A3, 0x01);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 100);
  EXPECT_TRUE(rig.machine.board().counterIrqPending());
  EXPECT_EQ(rig.machine.board().counterValue(), 0xFFFF);
  poke(rig.machine, 0x41A3, 0x00);
  EXPECT_FALSE(rig.machine.board().counterIrqPending()) << "写 $41A3 撤销请求";
}

TEST(BungMachine, TheCounterRunsDownToZeroInModeThree) {
  Rig rig;
  poke(rig.machine, 0x4182, 0x03);
  poke(rig.machine, 0x41A1, 0x05);
  poke(rig.machine, 0x41A2, 0x00);
  poke(rig.machine, 0x41A3, 0x01);
  EXPECT_EQ(rig.machine.board().counterValue(), 5);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 100);
  EXPECT_TRUE(rig.machine.board().counterIrqPending());
  EXPECT_EQ(rig.machine.board().counterValue(), 0);
}

TEST(BungMachine, TheCounterDoesNotRunInTheOtherModes) {
  Rig rig;
  poke(rig.machine, 0x4182, 0x01);
  poke(rig.machine, 0x41A1, 0x05);
  poke(rig.machine, 0x41A3, 0x01);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 100);
  EXPECT_FALSE(rig.machine.board().counterIrqPending());
  EXPECT_EQ(rig.machine.board().counterValue(), 5);
}

// ---------------------------------------------------------------- 语音与盘片

TEST(BungMachine, TheSpeechChipIsReadyAfterItsStartupWaitAndANonNibbleWriteResetsIt) {
  Rig rig;
  EXPECT_EQ(peek(rig.machine, 0x41AC), 0) << "复位后要等一阵才就绪";
  for (int frame = 0; frame < 3; ++frame) rig.machine.runFrame();
  EXPECT_EQ(peek(rig.machine, 0x41AC), 0x40);
  poke(rig.machine, 0x41AC, 0x51);
  poke(rig.machine, 0x41AC, 0x52);
  EXPECT_EQ(peek(rig.machine, 0x41AC), 0x40);
  poke(rig.machine, 0x41AC, 0x00);
  EXPECT_EQ(peek(rig.machine, 0x41AC), 0) << "写入高半字节不是 5 就复位语音芯片";
}

TEST(BungMachine, TheDiskTypeIsRecognizedFromTheImageContentOnceTheFirstFrameHasPassed) {
  struct Case {
    std::vector<const char*> texts;
    std::uint8_t type;
  };
  const Case cases[] = {{{"FCEC_CE"}, 1}, {{"SMDOS", "MCCDOS"}, 2}, {{"JR_WINFD", "BUNGWINS"}, 3}, {{"SMDOS"}, 0}};
  for (const Case& item : cases) {
    Rig rig;
    std::vector<std::uint8_t> image(1474560, 0);
    std::size_t offset = 0x2600;
    for (const char* text : item.texts) {
      std::copy(text, text + std::char_traits<char>::length(text), image.begin() + static_cast<std::ptrdiff_t>(offset));
      offset += 0x40;
    }
    rig.machine.floppyDrive(0)->insertImage(std::move(image), false, "disk.img");
    EXPECT_EQ(peek(rig.machine, 0x41AF) & 0x01, 0) << "第一帧之前还没有记下盘片";
    rig.machine.runFrame();
    EXPECT_EQ(rig.machine.board().diskType(), item.type) << item.texts.front();
    EXPECT_EQ(peek(rig.machine, 0x41AF) & 0x01, 0x01);
    EXPECT_EQ(peek(rig.machine, 0x41AB) & 0x10, 0x10);
  }
}

TEST(BungMachine, ADiskAlreadyInTheDriveAtPowerOnIsRecognizedAtOnce) {
  BungMachine machine(syntheticBios());
  std::vector<std::uint8_t> image(1474560, 0);
  const char text[] = "FCEC_CE";
  std::copy(text, text + 7, image.begin() + 0x2600);
  machine.floppyDrive(0)->insertImage(std::move(image), false, "disk.img");
  machine.powerOn();
  EXPECT_EQ(machine.board().diskType(), 1);
}

// ---------------------------------------------------------------- 鼠标

TEST(BungMachine, TheMouseReportIsDepositedAtFfabEveryFrameInSystemMode) {
  Rig rig;
  poke(rig.machine, 0x4183, 0xFF);
  for (unsigned reg = 0; reg < 4; ++reg) poke(rig.machine, static_cast<std::uint16_t>(0x4190 + reg), static_cast<std::uint8_t>(reg));
  poke(rig.machine, 0x4181, 0x10);
  poke(rig.machine, 0x42FC, 0);
  moveMouse(rig.machine, 3, -2, 1);
  rig.machine.runFrame();
  EXPECT_EQ(peek(rig.machine, 0xFFAB), 0xC0 | 0x20 | 0x0C) << "左键按下；纵向 -2 的位 7、6 为 1、1，放在位 3、2";
  EXPECT_EQ(peek(rig.machine, 0xFFAC), 0x83);
  EXPECT_EQ(peek(rig.machine, 0xFFAD), 0xBE);
  rig.machine.runFrame();
  EXPECT_EQ(peek(rig.machine, 0xFFAB), 0xC0 | 0x20) << "位移每帧取走一次，下一帧没有位移，按键还按着";
  EXPECT_EQ(peek(rig.machine, 0xFFAC), 0x80);
  EXPECT_EQ(peek(rig.machine, 0xFFAD), 0x80);
}

TEST(BungMachine, TheMouseReportIsNotDepositedOutsideSystemMode) {
  Rig rig;
  poke(rig.machine, 0x42FC, 0);
  moveMouse(rig.machine, 3, 0, 1);
  for (int frame = 0; frame < 3; ++frame) rig.machine.runFrame();
  EXPECT_EQ(rig.machine.board().programRam()[0x1FAB], 0);
  EXPECT_EQ(rig.machine.board().programRam()[0x1FAC], 0);
}

// ---------------------------------------------------------------- 外设与电源

TEST(BungMachine, APollOfTheIdleKeyboardFindsTheClockLowRightAfterTheHostLetsGo) {
  Rig rig;
  poke(rig.machine, 0x418E, 0x01);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 4);
  poke(rig.machine, 0x418E, 0x03);
  EXPECT_EQ(peek(rig.machine, 0x418E) & 0x03, 0x01) << "时钟线还没有升回高，数据线是高";
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 200);
  EXPECT_EQ(peek(rig.machine, 0x418E) & 0x03, 0x03);
}

TEST(BungMachine, ACommandByteWrittenWhileTheDorHoldsTheFloppyControllerInResetReleasesTheReset) {
  Rig rig;
  poke(rig.machine, 0x418B, 0x1C);
  poke(rig.machine, 0x418B, 0x00);
  EXPECT_EQ(peek(rig.machine, 0x418B) & 0x04, 0) << "写数据寄存器之前复位还是着的";
  EXPECT_EQ(peek(rig.machine, 0x4188) & 0x80, 0x80);
  poke(rig.machine, 0x4189, 0x0F);
  EXPECT_EQ(peek(rig.machine, 0x418B) & 0x04, 0x04);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 400);
  EXPECT_EQ(peek(rig.machine, 0x4188) & 0xC0, 0x80) << "第一个命令字节已被取走，控制器等着第二个参数字节";
  poke(rig.machine, 0x4189, 0x00);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 400);
  EXPECT_EQ(peek(rig.machine, 0x4188) & 0x80, 0x80);
}

TEST(BungMachine, FloppyDriveKeyboardAndMouseBelongToTheMachine) {
  Rig rig;
  EXPECT_NE(rig.machine.floppyDrive(0), nullptr);
  EXPECT_EQ(rig.machine.floppyDrive(1), nullptr);
  EXPECT_TRUE(rig.machine.keyboardIsMachineInput());
  EXPECT_TRUE(rig.machine.hasMouse());
  EXPECT_EQ(rig.machine.padPortCount(), 1U);
  EXPECT_THROW(rig.machine.setButtons(1, 0), ember::shared::CoreError);
}

TEST(BungMachine, APressedKeyReachesTheKeyboardInterfaceAndRaisesItsRequest) {
  Rig rig;
  rig.machine.input(hw::KeyInput{"KeyA", true});
  rig.machine.runFrame();
  EXPECT_TRUE(rig.machine.keyboard().requesting());
}

TEST(BungMachine, PowerOnRunsTheProgramFromTheResetVectorAndASoftResetKeepsTheRegisters) {
  Rig rig;
  rig.machine.runFrame();
  rig.machine.runFrame();
  EXPECT_NE(peek(rig.machine, 0x00), 0) << "程序在运行";
  poke(rig.machine, 0x4180, 0x05);
  poke(rig.machine, 0x4190, 0x03);
  rig.machine.softReset();
  EXPECT_EQ(rig.machine.board().registers()[0x00], 0x05) << "软复位不动主板";
  EXPECT_EQ(rig.machine.board().registers()[0x10], 0x03);
  rig.machine.runFrame();
  EXPECT_TRUE(rig.machine.isPoweredOn());
  rig.machine.powerOff();
  rig.machine.powerOn();
  EXPECT_EQ(rig.machine.board().registers()[0x00], 0) << "上电清零寄存器";
  EXPECT_EQ(rig.machine.board().registers()[0x03], 0xFF);
  EXPECT_TRUE(rig.machine.board().loadMode());
}

TEST(BungMachine, TheFrameRateIsFiftyHertz) {
  Rig rig;
  EXPECT_NEAR(rig.machine.framesPerSecond(), 50.0, 0.1);
}

// ---------------------------------------------------------------- 并口打印机

/** 记下收到的页的输出口。 */
class RecordingOutput final : public hw::PrinterOutput {
 public:
  void outputPage(hw::PrintedPage page) override { pages.push_back(std::move(page)); }
  [[nodiscard]] hw::PrinterModel model() const override { return hw::PrinterModel::NinePin; }
  [[nodiscard]] hw::PrinterPaper paper() const override { return hw::PrinterPaper::Narrow; }
  std::vector<hw::PrintedPage> pages;
};

/** 经 $4184 与 $4186 送出一个字节：先放数据，再把选通拉高、放低。 */
void sendToPrinter(BungMachine& machine, std::uint8_t byte) {
  poke(machine, 0x4184, byte);
  poke(machine, 0x4186, 0x00);
  poke(machine, 0x4186, 0x01);
  poke(machine, 0x4186, 0x00);
}

/** 依次经选通送出一串字节。 */
void sendBytesToPrinter(BungMachine& machine, std::initializer_list<std::uint8_t> bytes) {
  for (const std::uint8_t byte : bytes) sendToPrinter(machine, byte);
}

TEST(BungMachine, TheStrobeRisingEdgeOnTheParallelPortSendsTheDataByteToThePrinter) {
  RecordingOutput output;
  BungMachine machine(syntheticBios(), nullptr, nullptr, &output);
  machine.powerOn();
  ASSERT_NE(machine.printer(), nullptr);
  sendBytesToPrinter(machine, {0x1B, 0x40, 0x1B, 0x2A, 0x00, 0x01, 0x00, 0x80});
  EXPECT_TRUE(machine.printer()->pageHasContent()) << "ESC * 0 的位图数据已到打印机";
  sendToPrinter(machine, 0x0C);
  EXPECT_EQ(output.pages.size(), 1U);
}

/** 数一页里黑点的个数。 */
int inkOf(const hw::PrintedPage& page) {
  int ink = 0;
  for (const std::uint8_t row : page.rows) {
    for (int bit = 0; bit < 8; ++bit) ink += (row >> bit) & 1;
  }
  return ink;
}

TEST(BungMachine, AHeldStrobeSendsTheByteOnlyOnce) {
  const auto printWith = [](bool heldStrobe) {
    RecordingOutput output;
    BungMachine machine(syntheticBios(), nullptr, nullptr, &output);
    machine.powerOn();
    sendBytesToPrinter(machine, {0x1B, 0x40, 0x1B, 0x2A, 0x00, 0x01, 0x00});
    if (heldStrobe) {
      poke(machine, 0x4184, 0x80);
      poke(machine, 0x4186, 0x01);
      poke(machine, 0x4186, 0x01);
      poke(machine, 0x4184, 0xFF);
      poke(machine, 0x4186, 0x01);
    } else {
      sendToPrinter(machine, 0x80);
    }
    sendToPrinter(machine, 0x0C);
    return output.pages.empty() ? -1 : inkOf(output.pages.front());
  };
  const int single = printWith(false);
  ASSERT_GT(single, 0);
  EXPECT_EQ(printWith(true), single) << "电平一直高的第二次与改了数据的第三次都不再送出";
}

TEST(BungMachine, WithoutAnOutputThereIsNoPrinter) {
  Rig rig;
  EXPECT_EQ(rig.machine.printer(), nullptr);
  sendToPrinter(rig.machine, 0x41);
  EXPECT_EQ(peek(rig.machine, 0x4184), 0x41) << "数据寄存器照常记住写入值";
}

// ---------------------------------------------------------------- KW2000、KW3000

std::vector<std::uint8_t> syntheticKw3000Bios() {
  std::vector<std::uint8_t> bios = syntheticKwBios();
  forgeCrc32Tail(bios, KW3000_CRC);
  return bios;
}

/** 光盘机测试程序：先把 commands 写进 $41AE，记下 $41AF 到 $0210，再从 $41AE 读 8 字节到 $0200，最后再记下 $41AF 到 $0211。 */
std::vector<std::uint8_t> cdProgram(std::initializer_list<std::uint8_t> commands) {
  std::vector<std::uint8_t> code;
  for (const std::uint8_t command : commands) code.insert(code.end(), {0xA9, command, 0x8D, 0xAE, 0x41});
  code.insert(code.end(), {0xAD, 0xAF, 0x41, 0x8D, 0x10, 0x02});
  code.insert(code.end(), {0xA2, 0x00, 0xAD, 0xAE, 0x41, 0x9D, 0x00, 0x02, 0xE8, 0xE0, 0x08, 0xD0, 0xF5});
  code.insert(code.end(), {0xAD, 0xAF, 0x41, 0x8D, 0x11, 0x02});
  const std::size_t here = 0xF100 + code.size();
  code.insert(code.end(), {0x4C, static_cast<std::uint8_t>(here & 0xFFU), static_cast<std::uint8_t>(here >> 8)});
  return code;
}

/** 跑 cdProgram 后返回内部 RAM $0200-$0211 的内容。 */
std::vector<std::uint8_t> runCdProgram(std::initializer_list<std::uint8_t> commands) {
  BungMachine machine(syntheticKwBios(cdProgram(commands)));
  machine.powerOn();
  machine.runFrame();
  machine.runFrame();
  std::vector<std::uint8_t> result;
  for (std::uint16_t address = 0x0200; address <= 0x0211; ++address) result.push_back(peek(machine, address));
  return result;
}

TEST(BungMachineKw, ABiosOf128KilobytesIsToldApartByItsChecksum) {
  Rig standard;
  EXPECT_EQ(standard.machine.board().bios(), BungBoard::Bios::Standard);
  BungMachine kw2000(syntheticKwBios());
  EXPECT_EQ(kw2000.board().bios(), BungBoard::Bios::Kw2000);
  BungMachine kw3000(syntheticKw3000Bios());
  EXPECT_EQ(kw3000.board().bios(), BungBoard::Bios::Kw3000);
}

TEST(BungMachineKw, TheFrameHasThreeHundredTenLines) {
  BungMachine machine(syntheticKwBios());
  EXPECT_NEAR(machine.framesPerSecond(), 26'601'712.0 / (5.0 * 341.0 * 310.0), 0.001);
}

TEST(BungMachineKw, Kw2000LeavesLoadModeWhenTheBiosWritesTheRegisterAt41A5) {
  BungMachine machine(syntheticKwBios());
  machine.powerOn();
  EXPECT_TRUE(machine.board().loadMode());
  poke(machine, 0x41A5, 0x01);
  EXPECT_FALSE(machine.board().loadMode());
}

TEST(BungMachineKw, TheOriginalBiosIgnoresTheKwRegisters) {
  Rig rig;
  poke(rig.machine, 0x41A5, 0x01);
  poke(rig.machine, 0x41B5, 0x00);
  EXPECT_TRUE(rig.machine.board().loadMode());
}

TEST(BungMachineKw, Kw3000SplitsTheLoadModeWindowIntoBiosAndProgramRamAndKeepsSixThousandAsSaveRam) {
  BungMachine machine(syntheticKw3000Bios());
  machine.powerOn();
  EXPECT_EQ(peek(machine, 0xF000), 1) << "$E000 起是 BIOS 的前 8K：$F000 是第 1 个 4K 页";
  poke(machine, 0x41B4, 0x03);
  EXPECT_EQ(peek(machine, 0xC000), 6) << "$41B4 位 3-0 选 8K BIOS 页：页 3 是 4K 页 6";
  EXPECT_EQ(peek(machine, 0xD000), 7);
  poke(machine, 0x4183, 0xF0);
  poke(machine, 0x4190, 2);
  poke(machine, 0x8010, 0x5A);
  EXPECT_EQ(machine.board().programRam()[2 * 0x4000 + 0x10], 0x5A) << "$8000-$BFFF 是 $4190 选的 16K 程序 RAM，读写同一页";
  EXPECT_EQ(peek(machine, 0x8010), 0x5A);
  poke(machine, 0xC010, 0x77);
  EXPECT_NE(peek(machine, 0xC010), 0x77) << "BIOS 页不能写";

  poke(machine, 0x6000, 0x11);
  EXPECT_EQ(machine.board().saveRam()[0], 0) << "$41B4 位 7 为 0 时存档 RAM 的第 0 页不能写";
  poke(machine, 0x41B4, 0x83);
  poke(machine, 0x41B7, 2);
  poke(machine, 0x6000, 0x77);
  EXPECT_EQ(machine.board().saveRam()[2 * 0x2000], 0x77) << "位 7 打开后是 $41B7 选的 8K 页";
  EXPECT_EQ(peek(machine, 0x6000), 0x77);
}

TEST(BungMachineKw, Kw3000BitFiveOfTheRegisterAt41B5IsTheLoadModeItself) {
  BungMachine machine(syntheticKw3000Bios());
  machine.powerOn();
  poke(machine, 0x41B5, 0x00);
  EXPECT_FALSE(machine.board().loadMode());
  poke(machine, 0x41B5, 0x20);
  EXPECT_TRUE(machine.board().loadMode()) << "KW3000 可以回到装载模式";
}

TEST(BungMachineKw, ASoftResetPutsTheRegistersAndTheMappingBackButKeepsTheRam) {
  BungMachine machine(syntheticKwBios());
  machine.powerOn();
  poke(machine, 0x41A5, 0x01);
  poke(machine, 0x4180, 0x05);
  machine.board().programRam()[0x100] = 0x66;
  machine.softReset();
  EXPECT_EQ(machine.board().registers()[0x00], 0);
  EXPECT_TRUE(machine.board().loadMode());
  EXPECT_EQ(machine.board().programRam()[0x100], 0x66);
}

TEST(BungMachineKw, TheCdPlayerAnswersAnEmptyTrayWithEightBytesAndRaisesTheDataFlagUntilTheyAreRead) {
  const std::vector<std::uint8_t> result = runCdProgram({0xA1});
  const std::uint8_t expected[] = {0, 0, 0, 1, 0, 0x80, 0, 0};
  EXPECT_TRUE(std::equal(std::begin(expected), std::end(expected), result.begin())) << "不是 $A0 的命令第 5 个字节为 0";
  EXPECT_EQ(result[0x10], 0x80) << "有应答字节等着读时 $41AF 位 7 为 1";
  EXPECT_EQ(result[0x11], 0) << "8 个字节都读走后位 7 回到 0";
}

TEST(BungMachineKw, TheCommandThatStartsPlayingReportsTrackOne) {
  const std::vector<std::uint8_t> result = runCdProgram({0xA0});
  const std::uint8_t expected[] = {0, 0, 0, 1, 1, 0x80, 0, 0};
  EXPECT_TRUE(std::equal(std::begin(expected), std::end(expected), result.begin()));
}

TEST(BungMachineKw, TheProgressCommandTakesSevenParameterBytesAndAnswersWithZeros) {
  const std::vector<std::uint8_t> result = runCdProgram({0xC5, 0, 0, 0, 0, 0, 0, 0});
  const std::uint8_t expected[] = {0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_TRUE(std::equal(std::begin(expected), std::end(expected), result.begin()));
  EXPECT_EQ(result[0x10], 0x80) << "参数收齐后才应答";
}

TEST(BungMachineKw, PanelKeysAndTheNoOpByteGetNoAnswer) {
  const std::vector<std::uint8_t> result = runCdProgram({0x12, 0xFF});
  EXPECT_EQ(result[0x10], 0) << "低于 $A0 的字节是面板按键，$FF 是空操作，都不应答";
  EXPECT_EQ(result[0x00], 0);
}

// ---------------------------------------------------------------- 行计数器、模式 0 与中断来源

TEST(BungMachine, TheLineCounterCountsVisibleLinesAndRaisesAnIrqWhenTheEightBitCountWraps) {
  Rig rig;
  const hw::MasterTime line = 341 * BungMachine::PPU_TICKS_PER_DOT;
  poke(rig.machine, 0x4182, 0x01);
  poke(rig.machine, 0x41A0, 0xFD);
  poke(rig.machine, 0x41A3, 0x01);
  /* 每次走一条线的时间正好越过一条线的边界；开始数的那一条线不算，越过三条边界后才回零。 */
  int crossed = 0;
  while (!rig.machine.board().lineIrqPending() && crossed < 10) {
    rig.machine.run(line);
    ++crossed;
  }
  EXPECT_EQ(crossed, 3);
  EXPECT_FALSE(rig.machine.board().counterIrqPending()) << "行计数器不动周期计数器";
  poke(rig.machine, 0x41A3, 0x00);
  EXPECT_FALSE(rig.machine.board().lineIrqPending()) << "写 $41A3 为 0 撤销请求";
}

TEST(BungMachine, TheLineCounterDoesNotCountWhileTheCounterIsNotInModeOne) {
  Rig rig;
  const hw::MasterTime line = 341 * BungMachine::PPU_TICKS_PER_DOT;
  poke(rig.machine, 0x4182, 0x20);
  poke(rig.machine, 0x41A0, 0xFF);
  poke(rig.machine, 0x41A3, 0x01);
  rig.machine.run(line * 5);
  EXPECT_FALSE(rig.machine.board().lineIrqPending());
}

TEST(BungMachine, ModeZeroOfTheCounterCountsUpLikeModeTwo) {
  Rig rig;
  poke(rig.machine, 0x4182, 0x00);
  poke(rig.machine, 0x41A1, 0xF0);
  poke(rig.machine, 0x41A2, 0xFF);
  poke(rig.machine, 0x41A3, 0x01);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 100);
  EXPECT_TRUE(rig.machine.board().counterIrqPending());
  EXPECT_EQ(rig.machine.board().counterValue(), 0xFFFF);
}

TEST(BungMachine, ReadingTheInterruptSourceRegisterNamesTheCounterAndAnswersIt) {
  /* 程序等 $418F 非零，把它存进 $0200，再读一次存进 $0201。 */
  const std::vector<std::uint8_t> program = {0xAD, 0x8F, 0x41, 0xF0, 0xFB, 0x8D, 0x00, 0x02, 0xAD, 0x8F, 0x41, 0x8D, 0x01, 0x02, 0x4C, 0x0E, 0xF1};
  BungMachine machine(syntheticKwBios(program));
  machine.powerOn();
  poke(machine, 0x4182, 0x03);
  poke(machine, 0x41A1, 0x01);
  poke(machine, 0x41A2, 0x00);
  poke(machine, 0x41A3, 0x01);
  machine.runFrame();
  EXPECT_EQ(peek(machine, 0x0200), 0x20) << "位 5 是计数器";
  EXPECT_EQ(peek(machine, 0x0201), 0) << "读过一次就应答了";
  EXPECT_FALSE(machine.board().counterIrqPending());
}

// ---------------------------------------------------------------- KW 的鼠标行中断

/** KW2000 进系统模式，$FF84 起放系统程序的 IRQ 入口地址。 */
struct KwSystemRig {
  explicit KwSystemRig(std::uint16_t irqTarget) : machine(syntheticKwBios()) {
    machine.powerOn();
    poke(machine, 0x4183, 0xFF);
    for (unsigned reg = 0; reg < 4; ++reg) poke(machine, static_cast<std::uint16_t>(0x4190 + reg), static_cast<std::uint8_t>(reg));
    poke(machine, 0x4181, 0x10);
    poke(machine, 0x41A5, 0x01);
    poke(machine, 0xFF84, static_cast<std::uint8_t>(irqTarget & 0xFFU));
    poke(machine, 0xFF85, static_cast<std::uint8_t>(irqTarget >> 8));
  }
  BungMachine machine;
};

TEST(BungMachineKw, TheMouseRaisesItsLineInterruptWhileAProgramOwnsTheIrqEntryAndTheLineMaskIsSet) {
  KwSystemRig rig(0x9000);
  BungMachine& machine = rig.machine;
  poke(machine, 0x41B6, 0x08);
  moveMouse(machine, 3, 0, 0);
  machine.runFrame();
  EXPECT_TRUE(machine.board().mouseLineIrq());
  EXPECT_EQ(peek(machine, 0x418F) & 0x08, 0x08) << "位 3 是鼠标";
  machine.runFrame();
  EXPECT_TRUE(machine.board().mouseLineIrq()) << "保持到程序写 $41B6";
  poke(machine, 0x41B6, 0x08);
  EXPECT_FALSE(machine.board().mouseLineIrq());
  machine.runFrame();
  EXPECT_FALSE(machine.board().mouseLineIrq()) << "没有新的位移或按键变化";
  moveMouse(machine, 0, 0, 1);
  machine.runFrame();
  EXPECT_TRUE(machine.board().mouseLineIrq()) << "按键变化也算";
}

TEST(BungMachineKw, TheMouseLineInterruptStaysOffWhileTheBiosOwnsTheIrqEntryOrTheMaskIsZero) {
  KwSystemRig biosRig(0xE123);
  BungMachine& bios = biosRig.machine;
  poke(bios, 0x41B6, 0x08);
  moveMouse(bios, 3, 0, 0);
  bios.runFrame();
  EXPECT_FALSE(bios.board().mouseLineIrq()) << "入口在 $E000 以上是 BIOS 自己的处理程序";
  KwSystemRig maskedRig(0x9000);
  BungMachine& masked = maskedRig.machine;
  moveMouse(masked, 3, 0, 0);
  masked.runFrame();
  EXPECT_FALSE(masked.board().mouseLineIrq()) << "$41B6 没有开鼠标线";
  Rig standard;
  poke(standard.machine, 0x41B6, 0x08);
  moveMouse(standard.machine, 3, 0, 0);
  standard.machine.runFrame();
  EXPECT_FALSE(standard.machine.board().mouseLineIrq()) << "邦谷博士 PC Jr. 没有这条线";
}

// ---------------------------------------------------------------- KW 的语音录放器

/** 半个编码位多一点的 CPU 周期数（一个编码位约 72.2 个 CPU 周期）。 */
constexpr hw::MasterTime VOICE_HALF_BIT_TICKS = BungMachine::CPU_TICKS_PER_CYCLE * 37;

TEST(BungMachineKw, TheVoiceRecorderClockRisesAndFallsOncePerBitAndIsReadOnBitOne) {
  BungMachine machine(syntheticKwBios());
  machine.powerOn();
  poke(machine, 0x41AB, 0x02);
  EXPECT_EQ(peek(machine, 0x41AB) & 0x02, 0) << "刚开始时钟是低的";
  machine.run(VOICE_HALF_BIT_TICKS);
  EXPECT_EQ(peek(machine, 0x41AB) & 0x02, 0x02) << "半个位周期后升起";
  machine.run(VOICE_HALF_BIT_TICKS);
  EXPECT_EQ(peek(machine, 0x41AB) & 0x02, 0) << "一个位周期后落下";
}

TEST(BungMachineKw, RecordingReadsAnAlternatingBitOnBitZeroThatFlipsWhenTheClockFalls) {
  BungMachine machine(syntheticKwBios());
  machine.powerOn();
  poke(machine, 0x41AB, 0x04);
  machine.run(VOICE_HALF_BIT_TICKS);
  EXPECT_EQ(peek(machine, 0x41AB) & 0x01, 0);
  machine.run(VOICE_HALF_BIT_TICKS);
  EXPECT_EQ(peek(machine, 0x41AB) & 0x01, 0x01) << "时钟落下时翻转：没有麦克风，录到的是交替的位";
  machine.run(VOICE_HALF_BIT_TICKS * 2);
  EXPECT_EQ(peek(machine, 0x41AB) & 0x01, 0);
}

TEST(BungMachineKw, PlaybackPutsASoundOnTheOutputAndItDiesAwayAfterTheModeIsCleared) {
  BungMachine machine(syntheticKwBios());
  machine.powerOn();
  poke(machine, 0x41AB, 0x03);
  machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 3000);
  std::vector<float> samples;
  machine.takeAudio(samples);
  ASSERT_FALSE(samples.empty());
  EXPECT_GT(*std::max_element(samples.begin(), samples.end()), 0.01F) << "放音的位全是 1，输出一路上升";
  poke(machine, 0x41AB, 0x00);
  machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 200000);
  samples.clear();
  machine.takeAudio(samples);
  ASSERT_FALSE(samples.empty());
  EXPECT_EQ(samples.back(), 0.0F) << "停止后输出回到静音";
}

TEST(BungMachineKw, TheOriginalBiosHasNoVoiceRecorder) {
  Rig rig;
  poke(rig.machine, 0x41AB, 0x03);
  rig.machine.run(BungMachine::CPU_TICKS_PER_CYCLE * 3000);
  EXPECT_EQ(peek(rig.machine, 0x41AB) & 0x02, 0x02) << "读回的是写入值，时钟不动";
  std::vector<float> samples;
  rig.machine.takeAudio(samples);
  ASSERT_FALSE(samples.empty());
  EXPECT_LE(*std::max_element(samples.begin(), samples.end()), 0.0F);
}

// ---------------------------------------------------------------- NumLock 与假 Shift

/** 在 NumLock 状态为 numLock 时按下 ArrowUp（可同时按着 Shift），返回键盘队列里排了几个字节。 */
std::size_t queuedBytesForArrowUp(bool numLock, bool shiftHeld, bool consoleDecoder) {
  KwSystemRig rig(0x9000);
  BungMachine& machine = rig.machine;
  poke(machine, 0xFFED, numLock ? 0x20 : 0x00);
  if (consoleDecoder) {
    poke(machine, 0xFF81, 0x18);
    poke(machine, 0xFF82, 0xFE);
  }
  if (shiftHeld) machine.input(hw::KeyInput{"ShiftLeft", true});
  machine.input(hw::KeyInput{"ArrowUp", true});
  machine.runFrame();
  return machine.keyboard().queued();
}

TEST(BungMachineKw, WithNumLockOnACursorKeyIsSentBetweenAFakeShiftPressAndRelease) {
  EXPECT_EQ(queuedBytesForArrowUp(true, false, false), 4U) << "Shift 按下、方向键、$F0、Shift 松开";
}

TEST(BungMachineKw, ACursorKeyIsSentAloneWhenNumLockIsOffShiftIsHeldOrTheConsoleDecoderIsReading) {
  EXPECT_EQ(queuedBytesForArrowUp(false, false, false), 1U);
  EXPECT_EQ(queuedBytesForArrowUp(true, true, false), 2U) << "用户自己按着 Shift：Shift 按下加方向键";
  EXPECT_EQ(queuedBytesForArrowUp(true, false, true), 1U) << "控制台式解码器把假 Shift 当成按住 Shift";
}

// ---------------------------------------------------------------- 字符页表的窗口

TEST(BungMachine, TheCharacterPageTableIsLoadedThroughTheWindowAt1800WhileTheCharacterRegisterIs3F) {
  Rig rig;
  poke(rig.machine, 0x4198, 0x3F);
  pokeVideo(rig.machine, 0x1805, 0x42);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x005], 0x42);
  poke(rig.machine, 0x4198, 0x01);
  pokeVideo(rig.machine, 0x1806, 0x43);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x006], 0) << "$4198 不是 $3F 时这段地址是普通的字符 RAM";
}

TEST(BungMachine, TheProcessorReadsTheCharacterPageTableBackThroughTheSameWindow) {
  /* 程序：$4198 写 $3F，把 PPU 地址设成 $1805，经 $2007 读两次（第一次只是装入缓冲），第二次的结果存进 $0200。 */
  const std::vector<std::uint8_t> program = {0xA9, 0x3F, 0x8D, 0x98, 0x41, 0xA9, 0x18, 0x8D, 0x06, 0x20, 0xA9, 0x05, 0x8D, 0x06, 0x20,
                                             0xAD, 0x07, 0x20, 0xAD, 0x07, 0x20, 0x8D, 0x00, 0x02, 0x4C, 0x18, 0xF1};
  BungMachine machine(syntheticKwBios(program));
  machine.powerOn();
  machine.board().tileBanks()[0x005] = 0x99;
  machine.runFrame();
  EXPECT_EQ(peek(machine, 0x0200), 0x99);
}

TEST(BungMachine, TheCharacterPageTableFollowsTheNametableConnection) {
  Rig rig;
  poke(rig.machine, 0x418D, 0x02);
  poke(rig.machine, 0x4182, 0x30);
  poke(rig.machine, 0x4194, 0x33);
  pokeVideo(rig.machine, 0x2405, 0x41);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x005], 0x33) << "水平连接：$2400 与 $2000 同页";
  poke(rig.machine, 0x4194, 0x44);
  pokeVideo(rig.machine, 0x2805, 0x42);
  EXPECT_EQ(rig.machine.board().tileBanks()[0x405], 0x44) << "$2800 是另一页";
  EXPECT_EQ(rig.machine.board().tileBanks()[0x005], 0x33);
}

// ---------------------------------------------------------------- 真实 BIOS

void bootRealBios(const char* file, int frames = 200, std::size_t minimumColors = 2) {
  std::vector<std::uint8_t> bios = ember::test::readMachineRom(file);
  if (bios.empty()) GTEST_SKIP() << std::string("没有找到 ember/roms/") + file;
  BungMachine machine(std::move(bios));
  machine.powerOn();
  for (int frame = 0; frame < frames; ++frame) machine.runFrame();
  const hw::FrameBuffer picture = machine.frame();
  ASSERT_EQ(picture.width, 256U);
  ASSERT_EQ(picture.height, 240U);
  const std::set<std::uint32_t> colors(picture.pixels.begin(), picture.pixels.end());
  EXPECT_GE(colors.size(), minimumColors) << "BIOS 开机后画面不应该是纯色";
}

TEST(BungMachineRealBios, BootsVersionOneZeroA) { bootRealBios("bung_v1.0a.rom"); }

TEST(BungMachineRealBios, BootsVersionOneFiveA) { bootRealBios("bung_v1.5a.rom"); }

TEST(BungMachineRealBios, Kw2000ShowsTheCdPlayerScreenWithoutADisc) { bootRealBios("bung_kw2000.rom", 600, 6); }

TEST(BungMachineRealBios, Kw3000ShowsTheCdPlayerScreenWithoutADisc) { bootRealBios("bung_kw3000.rom", 600, 6); }

}  // namespace
