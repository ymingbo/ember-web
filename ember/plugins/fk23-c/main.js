// ------------------------------------------------------------------------
// 名称：main.js
// 说明：FK23C（mapper 176）的寄存器逻辑：$5010-$5013 的外部寄存器、
//       $8000-$FFFF 的 MMC3 式寄存器（含扩展模式）、扫描线 IRQ 与子映射器 4 的语音芯片。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：寄存器写入后统一按状态重新计算各窗口；
//       IRQ 按 PPU 地址线 A12 的上升沿计数，条件满足后延迟 2 个 CPU 周期拉低 IRQ。
// ------------------------------------------------------------------------

const PRG_WINDOWS = ['prg-8000', 'prg-a000', 'prg-c000', 'prg-e000'];
const CHR_WINDOWS = ['chr-0000', 'chr-0400', 'chr-0800', 'chr-0c00', 'chr-1000', 'chr-1400', 'chr-1800', 'chr-1c00'];
const MIRRORING = ['vertical', 'horizontal', 'single0', 'single1'];
const INITIAL_REGISTERS = [0, 2, 4, 5, 6, 7, 0, 1, 0xfe, 0xff, 0xff, 0xff];
/** 外部寄存器 $5010-$5013：地址里这些位都为 1 才译码到（低 2 位选寄存器）。 */
const OUTER_REGISTER_BITS = 0x5010;
/** 16M 的卡把写 $8000 的 $46 与 $47 互换。 */
const SWAPPED_CARD_PRG_SIZE = 16384 * 1024;
const SWAPPED_SELECT_A = 0x46;
const SWAPPED_SELECT_B = 0x47;
/** 程序与图案都是 1M 的卡上电时外层页就是 $20。 */
const ONE_MEGABYTE = 1024 * 1024;
const ONE_MEGABYTE_OUTER_PAGE = 0x20;
/** 子映射器 4 是学习卡的板子：外层页的接线不同，收录的卡另带语音芯片。 */
const LEARNING_VARIANT = 4;
/** $A001 位 2 打开时读图案 RAM 的 1K 页数。 */
const FIRST_RAM_PAGES = 8;

/** 把 8K 的程序页 page 放进第 slot 个 8K 窗口。 */
function prg8(ctx, slot, page) {
  ctx.window(PRG_WINDOWS[slot]).setBank(page);
}

/** 从第 slot 个 16K 位置起放两个连续的 8K 页。 */
function prg16(ctx, slot, page) {
  prg8(ctx, slot * 2, page);
  prg8(ctx, slot * 2 + 1, page + 1);
}

/** 第 slot 个 1K 图案窗口接到第 page 个 1K 页（图案 ROM 或图案 RAM）。 */
function chr1(ctx, slot, page) {
  ctx.window(CHR_WINDOWS[slot]).select(usesChrRam(ctx, page) ? 'chr-ram' : 'chr', page);
}

/**
 * 图案页 page 读不读图案 RAM：卡带既有图案 ROM 又有图案 RAM 时，$5000 位 5 让全部图案页读 RAM，
 * $A001 位 5 与位 2 都为 1 时前 8 个 1K 页读 RAM；没有图案 ROM 的卡图案区本来就是 RAM。
 */
function usesChrRam(ctx, page) {
  const state = ctx.state;
  if (ctx.header.chrSize === 0 || ctx.storage('chr-ram').size === 0) return false;
  return state.selectChrRam !== 0 || (state.wramConfig !== 0 && state.chrRamFirst !== 0 && page < FIRST_RAM_PAGES);
}

/** 按 $5010 的程序模式重算 4 个 8K 程序窗口。 */
function updatePrg(ctx) {
  const state = ctx.state;
  switch (state.prgMode) {
    case 0:
    case 1:
    case 2: {
      const swap = state.invertPrg ? 2 : 0;
      if (state.extended) {
        const outer = state.prgBase << 1;
        prg8(ctx, 0 ^ swap, state.r6 | outer);
        prg8(ctx, 1, state.r7 | outer);
        prg8(ctx, 2 ^ swap, state.r8 | outer);
        prg8(ctx, 3, state.r9 | outer);
      } else {
        const innerMask = 0x3f >> state.prgMode;
        const outer = (state.prgBase << 1) & ~innerMask;
        prg8(ctx, 0 ^ swap, (state.r6 & innerMask) | outer);
        prg8(ctx, 1, (state.r7 & innerMask) | outer);
        prg8(ctx, 2 ^ swap, (0xfe & innerMask) | outer);
        prg8(ctx, 3, (0xff & innerMask) | outer);
      }
      break;
    }
    case 3:
      prg16(ctx, 0, state.prgBase << 1);
      prg16(ctx, 1, state.prgBase << 1);
      break;
    case 4: {
      const first = (state.prgBase & 0xffe) << 1;
      for (let slot = 0; slot < 4; slot++) prg8(ctx, slot, first + slot);
      break;
    }
    case 5: {
      const base = (state.prgBase << 1) & ~0x0f;
      prg16(ctx, 0, base | ((state.latch & 0x07) << 1));
      prg16(ctx, 1, base | 0x0e);
      break;
    }
    default:
      for (let slot = 0; slot < 4; slot++) prg8(ctx, slot, slot);
      break;
  }
}

/** 按 MMC3 或 CNROM 模式重算 8 个 1K 图案窗口。 */
function updateChr(ctx) {
  const state = ctx.state;
  if (!state.mmc3ChrMode) {
    const innerMask = state.cnromMode ? (state.outerChrSize ? 1 : 3) : 0;
    for (let slot = 0; slot < 8; slot++) chr1(ctx, slot, (((state.cnromChr & innerMask) | state.chrBase) << 3) + slot);
    return;
  }
  const swap = state.invertChr ? 4 : 0;
  if (state.extended) {
    const outer = state.chrBase << 3;
    chr1(ctx, 0 ^ swap, state.r0 | outer);
    chr1(ctx, 1 ^ swap, state.r10 | outer);
    chr1(ctx, 2 ^ swap, state.r1 | outer);
    chr1(ctx, 3 ^ swap, state.r11 | outer);
    chr1(ctx, 4 ^ swap, state.r2 | outer);
    chr1(ctx, 5 ^ swap, state.r3 | outer);
    chr1(ctx, 6 ^ swap, state.r4 | outer);
    chr1(ctx, 7 ^ swap, state.r5 | outer);
    return;
  }
  const innerMask = state.outerChrSize ? 0x7f : 0xff;
  const outer = (state.chrBase << 3) & ~innerMask;
  chr1(ctx, 0 ^ swap, ((state.r0 & 0xfe) & innerMask) | outer);
  chr1(ctx, 1 ^ swap, ((state.r0 | 0x01) & innerMask) | outer);
  chr1(ctx, 2 ^ swap, ((state.r1 & 0xfe) & innerMask) | outer);
  chr1(ctx, 3 ^ swap, ((state.r1 | 0x01) & innerMask) | outer);
  chr1(ctx, 4 ^ swap, (state.r2 & innerMask) | outer);
  chr1(ctx, 5 ^ swap, (state.r3 & innerMask) | outer);
  chr1(ctx, 6 ^ swap, (state.r4 & innerMask) | outer);
  chr1(ctx, 7 ^ swap, (state.r5 & innerMask) | outer);
}

/** 重算镜像、程序与图案窗口、工作 RAM 窗口。 */
function updateState(ctx) {
  const state = ctx.state;
  ctx.nametable.set(MIRRORING[state.mirroring & (state.allowSingle ? 3 : 1)]);
  updatePrg(ctx);
  updateChr(ctx);
  const ram = ctx.window('prg-ram');
  if (state.wramConfig) {
    ram.setBank(state.wramBank);
    ram.setAccess('rw');
  } else if (state.wramEnabled) {
    ram.setBank(0);
    ram.setAccess(state.wramProtect ? 'r' : 'rw');
  } else {
    ram.unmap();
  }
}

/** 是不是子映射器 4 的学习卡板子。 */
function isLearningBoard(ctx) {
  return ctx.header.variant === LEARNING_VARIANT;
}

/** 清单给这张卡声明了语音芯片（只有收录了校验值的学习卡声明）；上电时查一次记进状态 speech。 */
function hasSpeech(ctx) {
  return ctx.state.speech !== 0;
}

/** 清单有没有声明这个设备：没有声明的设备 ctx.device 会报错。 */
function declares(ctx, id) {
  try {
    ctx.device(id);
    return true;
  } catch (error) {
    return false;
  }
}

/** $5000-$5FFF 的写入：地址位 11 为 1 且有语音芯片时给语音芯片，否则是外部寄存器。 */
function writeLow(ctx, addr, value) {
  const state = ctx.state;
  if (hasSpeech(ctx) && (addr & 0x800) !== 0) {
    ctx.device('speech').write('pe', value);
    return;
  }
  if (!state.fk23Regs && state.wramConfig) return;
  if ((addr & OUTER_REGISTER_BITS) !== OUTER_REGISTER_BITS) return;
  switch (addr & 0x03) {
    case 0:
      state.prgMode = value & 0x07;
      state.outerChrSize = (value & 0x10) >> 4;
      state.selectChrRam = (value & 0x20) !== 0 ? 1 : 0;
      state.mmc3ChrMode = (value & 0x40) === 0 ? 1 : 0;
      if (!isLearningBoard(ctx)) state.prgBase = (state.prgBase & ~0x180) | ((value & 0x80) << 1) | ((value & 0x08) << 4);
      break;
    case 1:
      state.prgBase = (state.prgBase & ~0x7f) | (value & 0x7f);
      break;
    case 2:
      if (isLearningBoard(ctx)) state.prgBase = (state.prgBase & ~0x80) | (value & 0x80);
      else state.prgBase = (state.prgBase & ~0x200) | ((value & 0x40) << 3);
      state.chrBase = value;
      state.cnromChr = 0;
      break;
    default:
      state.extended = (value & 0x02) !== 0 ? 1 : 0;
      state.cnromMode = (value & 0x44) !== 0 ? 1 : 0;
      break;
  }
  updateState(ctx);
}

/** $8000-$FFFF 的写入：MMC3 式的寄存器、镜像、工作 RAM 控制与 IRQ。 */
function writeHigh(ctx, addr, rawValue) {
  const state = ctx.state;
  let value = rawValue;
  if (state.cnromMode && (addr <= 0x9fff || addr >= 0xc000)) {
    state.cnromChr = value & 0x03;
    updateState(ctx);
  }
  state.latch = value;
  if (state.prgMode >= 5) {
    updateState(ctx);
    return;
  }
  switch (addr & 0xe001) {
    case 0x8000:
      if (ctx.header.prgSize === SWAPPED_CARD_PRG_SIZE && (value === SWAPPED_SELECT_A || value === SWAPPED_SELECT_B)) value ^= 1;
      state.invertPrg = (value & 0x40) !== 0 ? 1 : 0;
      state.invertChr = (value & 0x80) !== 0 ? 1 : 0;
      state.curReg = value & 0x0f;
      updateState(ctx);
      break;
    case 0x8001: {
      const reg = state.curReg & (state.extended ? 0x0f : 0x07);
      if (reg < 12) {
        state['r' + reg] = value;
        updateState(ctx);
      }
      break;
    }
    case 0xa000:
      state.mirroring = value & 0x03;
      updateState(ctx);
      break;
    case 0xa001:
      if ((value & 0x20) === 0) value &= 0xc0;
      state.wramBank = value & 0x03;
      state.chrRamFirst = (value & 0x04) !== 0 ? 1 : 0;
      state.allowSingle = (value & 0x08) !== 0 ? 1 : 0;
      state.wramConfig = (value & 0x20) !== 0 ? 1 : 0;
      // 位 6 同时打开 $5000 的外部寄存器与工作 RAM 的写保护，两个开关接在同一位上。
      state.fk23Regs = (value & 0x40) !== 0 ? 1 : 0;
      state.wramProtect = (value & 0x40) !== 0 ? 1 : 0;
      state.wramEnabled = (value & 0x80) !== 0 ? 1 : 0;
      updateState(ctx);
      break;
    case 0xc000:
      state.irqLatch = value;
      break;
    case 0xc001:
      state.irqCounter = 0;
      state.irqReload = 1;
      break;
    case 0xe000:
      // 只关 IRQ 并撤销请求；已经登记、还差不到 2 个周期的请求照样到来。
      state.irqEnabled = 0;
      ctx.irq.release();
      break;
    default:
      state.irqEnabled = 1;
      break;
  }
}

export default {
  /** 上电复位：寄存器回到初值并重算；软复位不改寄存器。 */
  reset(ctx, kind) {
    const state = ctx.state;
    if (kind !== 'power') {
      // 软复位只在带电池、工作 RAM 分页设置与图案 RAM 都打开时回到第一个外层页，
      // 其他寄存器保持（语音芯片由宿主复位）。
      if (state.wramConfig !== 0 && state.selectChrRam !== 0 && ctx.header.battery) {
        state.prgBase = 0;
        updateState(ctx);
      }
      return;
    }
    state.prgMode = 0;
    state.mmc3ChrMode = 1;
    state.prgBase = ctx.header.prgSize === ONE_MEGABYTE && ctx.header.prgSize === ctx.header.chrSize ? ONE_MEGABYTE_OUTER_PAGE : 0;
    state.speech = declares(ctx, 'speech') ? 1 : 0;
    state.wramEnabled = isLearningBoard(ctx) ? 1 : 0;
    for (let index = 0; index < INITIAL_REGISTERS.length; index++) state['r' + index] = INITIAL_REGISTERS[index];
    updateState(ctx);
  },
  /** 读：带语音的卡在地址位 11 为 1 时读语音芯片是否可写，其余不驱动数据线。 */
  read(ctx, bus, addr) {
    if (hasSpeech(ctx) && (addr & 0x800) !== 0) return ctx.device('speech').read('ready');
    return undefined;
  },
  /** 写：$8000 以下是外部寄存器与语音，以上是 MMC3 式的寄存器。 */
  write(ctx, bus, addr, value) {
    if (addr < 0x8000) writeLow(ctx, addr, value);
    else writeHigh(ctx, addr, value);
  },
  onA12(ctx) {
    const state = ctx.state;
    if (state.irqCounter === 0 || state.irqReload) state.irqCounter = state.irqLatch;
    else state.irqCounter = state.irqCounter - 1;
    if (state.irqCounter === 0 && state.irqEnabled) ctx.timer.after('irq', 2);
    state.irqReload = 0;
  },
  /** A12 计数到 0 两个周期后拉低中断。 */
  onTimer(ctx) {
    ctx.irq.assert();
  }
};
