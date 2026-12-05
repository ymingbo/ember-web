// ------------------------------------------------------------------------
// 名称：main.js
// 说明：裕兴 V5.0 学习机的寄存器逻辑：程序页、工作 RAM 页、图案 RAM 页、镜像与位图文字开关。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：$5500 的译码只看地址位 8-15 与位 0，所以 $5500、$5502 等偶数地址都是它；$5501 单独译码；
//       $4800 位 7 为 1 且 $5500 位 7 为 0 时打开位图文字
//       （分带显示用的 $5500 位 7 为 1 时不处理）；
//       没有认领的 $4020-$5FFF 读出地址的高字节，$5002 读出 2。
//       软驱控制器（$4200、$4201、$4205 写，$4304、$4305 读，另有一组把寄存器号放在地址位里的别名）
//       与语音芯片（$4700 写、$4701 读）的访问都转给清单声明的设备；
//       XT 键盘接在 $4016、$4017 上，由设备自己处理；
//       这台机器的 XT 键盘与打印机共用 $4016 的命令，所以没有打印机；光盘与调制解调器没有做。
// ------------------------------------------------------------------------

const ROM_MODE_16K = 0x04;
const MIRROR_HORIZONTAL = 0x08;
const SPLIT_BANDS = 0x80;
const TEXT_ENABLE = 0x80;
/** 16K 页模式下固定在 $C000 的页。 */
const FIXED_PAGE = 0x27;
/** 16K 页模式下 $8000 的页号基数，再加上 $8000 写入值的低 3 位。 */
const LOW_PAGE_BASE = 0x20;

/** 软驱控制器别名的地址掩码与固定位：寄存器号放在地址的位 7、位 4、位 5。 */
const FLOPPY_ALIAS_MASK = 0xfe4f;
const FLOPPY_ALIAS_PATTERN = 0x4244;

/** 别名地址对应的软驱控制器寄存器名。 */
function aliasRegister(addr) {
  return 'r' + (((addr >> 7) & 1) | ((addr >> 3) & 2) | ((addr >> 3) & 4));
}

/** 按 $4800、$5500、$5501 重算程序页、镜像、工作 RAM 页、图案页与位图文字开关。 */
function update(ctx) {
  const state = ctx.state;
  const low = ctx.window('prg-8000');
  const high = ctx.window('prg-c000');
  if ((state.reg5500 & ROM_MODE_16K) !== 0) {
    low.setBank(LOW_PAGE_BASE | state.reg8000);
    high.setBank(FIXED_PAGE);
  } else {
    const bank = state.reg4800 & 0x1f;
    low.setBank(bank * 2);
    high.setBank(bank * 2 + 1);
  }
  ctx.nametable.set((state.reg5500 & MIRROR_HORIZONTAL) !== 0 ? 'horizontal' : 'vertical');
  ctx.window('pram-6000').setBank(state.reg5500 & 0x03);
  ctx.window('chr-0000').setBank(state.reg5501 & 0x03);
  const text = (state.reg4800 & TEXT_ENABLE) !== 0 && (state.reg5500 & SPLIT_BANDS) === 0;
  ctx.circuit('text').write(0, text ? 1 : 0);
}

export default {
  /** 复位：寄存器回到 0 并重算窗口。 */
  reset(ctx) {
    ctx.state.reg4800 = 0;
    ctx.state.reg5500 = 0;
    ctx.state.reg5501 = 0;
    ctx.state.reg8000 = 0;
    update(ctx);
  },
  /** 读寄存器：软驱控制器与语音芯片转给设备，$5002 读出 2，其余读出地址高字节。 */
  read(ctx, bus, addr) {
    if ((addr & FLOPPY_ALIAS_MASK) === FLOPPY_ALIAS_PATTERN) return ctx.device('fdc').read(aliasRegister(addr));
    if (addr === 0x4304) return ctx.device('fdc').read('r4');
    if (addr === 0x4305) return ctx.device('fdc').read('r5');
    if (addr === 0x4701) return ctx.device('speech').read('status');
    return addr === 0x5002 ? 2 : addr >> 8;
  },
  /** 写寄存器：页选择、软驱控制器与语音芯片。 */
  write(ctx, bus, addr, value) {
    if (addr >= 0x8000) {
      if ((ctx.state.reg5500 & ROM_MODE_16K) !== 0) ctx.state.reg8000 = value & 0x07;
    } else if ((addr & FLOPPY_ALIAS_MASK) === FLOPPY_ALIAS_PATTERN) {
      ctx.device('fdc').write(aliasRegister(addr), value);
      return;
    } else if (addr === 0x4200) {
      ctx.device('fdc').write('r7', value);
      return;
    } else if (addr === 0x4201) {
      ctx.device('fdc').write('r2', value);
      return;
    } else if (addr === 0x4205) {
      ctx.device('fdc').write('r5', value);
      return;
    } else if (addr === 0x4700) {
      ctx.device('speech').write('scrambled', value);
      return;
    } else if (addr === 0x4800) {
      ctx.state.reg4800 = value;
    } else if ((addr & 0xff01) === 0x5500) {
      ctx.state.reg5500 = value;
    } else if (addr === 0x5501) {
      ctx.state.reg5501 = value;
    } else {
      return;
    }
    update(ctx);
  }
};
