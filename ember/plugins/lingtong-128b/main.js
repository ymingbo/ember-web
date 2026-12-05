// ------------------------------------------------------------------------
// 名称：main.js
// 说明：灵童 SMART-128B 的寄存器逻辑：程序 ROM 与程序 RAM 的分页、
//       图案 RAM 的单元选择、位图显示开关与镜像。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：寄存器译码在 $5000-$57FF，
//       写入的值同时记在 8K 的寄存器存储区 mram 里（下标为地址减 $4000），
//       没有接任何输入的地址读出这份记录；
//       $5000 位 6 为 0 时 $8000-$FFFF 读程序 ROM 的 16K 页（页号位 6、
//       5 取自 $5100 位 4、2，位 4 取自 $5000 位 5，位 3-0 取自 $5000 低 4 位，
//       $C000 总取同一个 512K 里的最后一页），$5080 位 0-1 非 0 时接游戏卡槽（空，读出开放总线）；
//       位 6 为 1 时是程序 RAM：布局由 $5000 低 4 位决定；
//       $5180 位 0 为 1 时背景按名称表分四带读图案 RAM（由电路 quarter 完成），
//       CPU 的读写按 $5388 的低 2 位选 4K 单元；位 0 为 0 时 CPU 看到从 $5388 号单元起的连续 8K；
//       键盘是输入口上的 PEC-586 矩阵键盘（清单的 keyboard-pyramid）；并口打印机：
//       $5200 是数据，$5100 位 0 的下降沿送出，读 $5300 位 7 为 1 表示就绪；
//       语音芯片（灵童变体）：写 $5700 送一个码流字节，读 $5700 位 7 为 1 表示还能写；
//       5.25 英寸软驱：$5600-$56FF 的低 4 位是控制器的寄存器号，
//       $5300 位 3 为 1 表示驱动器里没有盘片；
//       鼠标、扫描线计数器与游戏图案模式尚未接入。
// ------------------------------------------------------------------------

const DRAM_SIZE = 0x200000;
const DRAM_SIZES = [0, 0x200000, 0x20000, 0x40000, 0x80000, 0x80000, 0x100000, 0x100000, 0, 0, 0, 0, 0x80000, 0x80000, 0x80000, 0x80000];
const WINDOWS = ['w8', 'wa', 'wc', 'we'];
const DRAM_KEYS = ['dram0', 'dram1', 'dram2', 'dram3'];
const PRG_KEYS = ['prg0', 'prg1', 'prg2', 'prg3'];
const MIRROR_BIT = 0x80;
/** $5300 读出的位：位 7 打印机就绪，位 3 驱动器里没有盘片。 */
const PRINTER_READY = 0x80;
const NO_DISK = 0x08;
/** $5300 位 4 是串行键盘的时钟线：没有接串行键盘，每次读都翻转，程序的握手才不会卡住。 */
const SERIAL_KEYBOARD_CLOCK = 0x10;
/** $50C0、$50C1 是串行键盘的数据，没有接时读出 0。 */
const SERIAL_KEYBOARD_NO_DATA = 0;
/** $5100 复位后的值：页号位 6、5 为 1（最后一个 512K），选通线为高。 */
const RESET_5100 = 0x1f;
/** $5100 的打印机选通位。 */
const PRINTER_STROBE = 0x01;
/** 语音设备 ready 寄存器里“还能收”的位，与 $5700 读出的就绪位。 */
const SPEECH_CAN_TAKE = 0x40;
const SPEECH_READY = 0x80;
/** 并口状态寄存器里“不忙”的位。 */
const NOT_BUSY = 0x01;
/** $5600-$56FF 的低 4 位是软驱控制器的寄存器号。 */
const DISK_REGISTER_MASK = 0x0f;

/**
 * 把第 index 个 8K 窗口接到程序 RAM 的 offset 处；
 * 窗口只读，写入由 $8000-$FFFF 的寄存器截获后写进程序 RAM。
 */
function mapDram(ctx, index, offset) {
  const window = ctx.window(WINDOWS[index]);
  const wrapped = offset & (DRAM_SIZE - 1);
  window.select('dram', 0);
  window.setOffset(wrapped);
  window.setAccess('r');
  ctx.state[DRAM_KEYS[index]] = wrapped;
}

/** 按 $5000、$5080、$5100、$5400、$5580 与 $55C0-$55C3 重算 $8000-$FFFF 的窗口。 */
function updateProgram(ctx) {
  const state = ctx.state;
  let cartRegs = 0;
  let dramWrite = 0;
  if ((state.reg5000 & 0x40) !== 0) {
    const mode = state.reg5000 & 0x0f;
    if (mode === 0x00) {
      for (let index = 0; index < 4; index += 1) {
        const bank = ((((state.reg5400 * 4) | index) & ~state.reg5580) | (state[PRG_KEYS[index]] & state.reg5580)) >>> 0;
        mapDram(ctx, index, bank * 0x2000);
      }
      dramWrite = 1;
    } else if (mode === 0x08) {
      for (let index = 0; index < 4; index += 1) mapDram(ctx, index, state.cartBank * 0x8000 + index * 0x2000);
      cartRegs = 1;
    } else if (mode === 0x0a || mode === 0x0b) {
      const size = mode === 0x0a ? 0x20000 : 0x40000;
      const low = (state.cartBank * 0x4000) & (size - 1);
      mapDram(ctx, 0, low);
      mapDram(ctx, 1, low + 0x2000);
      mapDram(ctx, 2, size - 0x4000);
      mapDram(ctx, 3, size - 0x2000);
      cartRegs = 1;
    } else {
      // 布局表里没有大小的模式（只剩 9）按整块程序 RAM 折回。
      const lastBank = (DRAM_SIZES[mode] || DRAM_SIZE) / 0x2000 - 1;
      const defaults = [state.reg5400 * 2, state.reg5400 * 2 + 1, lastBank - 1, lastBank];
      for (let index = 0; index < 4; index += 1) {
        const bank = ((((defaults[index] & ~state.reg5580) | (state[PRG_KEYS[index]] & state.reg5580)) >>> 0) & lastBank) >>> 0;
        mapDram(ctx, index, bank * 0x2000);
      }
      dramWrite = 1;
    }
  } else if ((state.reg5080 & 0x03) !== 0) {
    for (const id of WINDOWS) ctx.window(id).unmap();
  } else {
    const quarter = ((state.reg5100 & 0x10) !== 0 ? 0x40 : 0) | ((state.reg5100 & 0x04) !== 0 ? 0x20 : 0);
    const lowPage = quarter | ((state.reg5000 & 0x20) !== 0 ? 0x10 : 0) | (state.reg5000 & 0x0f);
    const highPage = quarter | 0x1f;
    WINDOWS.forEach((id, index) => {
      const window = ctx.window(id);
      window.select('prg', (index < 2 ? lowPage : highPage) * 2 + (index & 1));
      window.setAccess('r');
    });
  }
  state.cartRegs = cartRegs;
  state.dramWrite = dramWrite;
}

/** 按 $5180 与 $5388 重算两个 4K 图案窗口，并告诉分带电路是否打开位图显示。 */
function updateCharacter(ctx) {
  const state = ctx.state;
  const bitmap = (state.reg5180 & 0x01) !== 0;
  if (bitmap) {
    ctx.window('chr-0000').setBank(state.reg5388 & 0x03);
    ctx.window('chr-1000').setBank(4 + (state.reg5388 & 0x03));
  } else {
    ctx.window('chr-0000').setBank(state.reg5388 & 0x07);
    ctx.window('chr-1000').setBank((state.reg5388 + 1) & 0x07);
  }
  ctx.circuit('quarter').write(0, bitmap ? 1 : 0);
}

/** 寄存器存储区里地址 addr 写入过的值。 */
function reg(ctx, addr) {
  return ctx.storage('mram').read(addr - 0x4000);
}

export default {
  /** 复位：寄存器回到初值，两个寄存器镜像窗口接到存储区的对应位置。 */
  reset(ctx) {
    const state = ctx.state;
    state.reg5000 = 0;
    state.reg5080 = 0;
    state.reg5100 = RESET_5100;
    state.reg5180 = 0;
    state.reg5388 = 0;
    state.reg5400 = 0;
    state.reg5580 = 0;
    state.cartBank = 0;
    for (const key of PRG_KEYS) state[key] = 0;
    state.status5300 = 0;
    ctx.window('ram-4100').setOffset(0x100);
    ctx.window('ram-5800').setOffset(0x1800);
    updateProgram(ctx);
    updateCharacter(ctx);
  },
  /** 读寄存器：状态、串行键盘、软驱与语音读设备，其余读出写入的值。 */
  read(ctx, bus, addr) {
    if (addr === 0x5300) {
      ctx.state.status5300 ^= SERIAL_KEYBOARD_CLOCK;
      const ready = (ctx.device('printer').read('status') & NOT_BUSY) !== 0 ? PRINTER_READY : 0;
      const empty = ctx.device('disk').get('inserted') !== 0 ? 0 : NO_DISK;
      return ready | empty | ctx.state.status5300;
    }
    if (addr === 0x50c0 || addr === 0x50c1) return SERIAL_KEYBOARD_NO_DATA;
    if (addr === 0x5700) return (ctx.device('speech').read('ready') & SPEECH_CAN_TAKE) !== 0 ? SPEECH_READY : 0;
    if (addr >= 0x5600 && addr <= 0x56ff) return ctx.device('disk').read(`r${addr & DISK_REGISTER_MASK}`);
    return reg(ctx, addr);
  },
  /** 写寄存器与程序 RAM：记下写入的值，按地址重算窗口或转给设备。 */
  write(ctx, bus, addr, value) {
    const state = ctx.state;
    if (addr >= 0x8000) {
      if (state.cartRegs !== 0) {
        state.cartBank = value;
        updateProgram(ctx);
      } else if (state.dramWrite !== 0) {
        const index = (addr - 0x8000) >> 13;
        ctx.storage('dram').write(state[DRAM_KEYS[index]] + (addr & 0x1fff), value);
      }
      return;
    }
    ctx.storage('mram').write(addr - 0x4000, value);
    if (addr >= 0x5600 && addr <= 0x56ff) {
      ctx.device('disk').write(`r${addr & DISK_REGISTER_MASK}`, value);
      return;
    }
    switch (addr) {
      case 0x5000:
        state.reg5000 = value;
        updateProgram(ctx);
        break;
      case 0x5080:
        state.reg5080 = value;
        updateProgram(ctx);
        break;
      case 0x5100:
        if ((state.reg5100 & PRINTER_STROBE) !== 0 && (value & PRINTER_STROBE) === 0) {
          ctx.device('printer').write('data', reg(ctx, 0x5200));
        }
        state.reg5100 = value;
        updateProgram(ctx);
        break;
      case 0x5180:
        state.reg5180 = value;
        updateCharacter(ctx);
        break;
      case 0x5300:
        if (value === 0x02) ctx.nametable.set('single0');
        else if (value === 0x03) ctx.nametable.set('single1');
        else ctx.nametable.set((value & MIRROR_BIT) !== 0 ? 'vertical' : 'horizontal');
        break;
      case 0x5388:
      case 0x538c:
        state.reg5388 = value;
        updateCharacter(ctx);
        break;
      case 0x5400:
        state.reg5400 = value;
        updateProgram(ctx);
        break;
      case 0x5580:
        state.reg5580 = value;
        updateProgram(ctx);
        break;
      case 0x5700:
        ctx.device('speech').write('data', value);
        break;
      case 0x55c0:
      case 0x55c1:
      case 0x55c2:
      case 0x55c3:
        state[PRG_KEYS[addr & 0x03]] = value;
        updateProgram(ctx);
        break;
      default:
        break;
    }
  }
};
