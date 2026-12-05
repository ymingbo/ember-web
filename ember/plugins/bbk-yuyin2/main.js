// ------------------------------------------------------------------------
// 名称：main.js
// 说明：步步高语音二号的寄存器逻辑：$5000-$5003 的页寄存器与 $5027 的镜像、语音复位。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：扩展卡只译码六位页号，$C0-$FF 折回 $80-$BF；
//       $5027 位 0 由 0 变 1 时让语音芯片复位，位 1 为 1 时水平镜像。
// ------------------------------------------------------------------------

const WINDOWS = ['prg-8000', 'prg-a000', 'prg-c000', 'prg-e000'];

export default {
  /**
   * 写寄存器：$5027 选镜像、位 0 上升沿复位语音芯片；
   * $5000-$5003 选 4 个 8K 窗口的页（扩展卡页回绕到 $80-$BF）。
   */
  write(ctx, bus, addr, value) {
    if (addr === 0x5027) {
      ctx.nametable.set((value & 0x02) !== 0 ? 'horizontal' : 'vertical');
      if ((value & 0x01) !== 0 && (ctx.state.control & 0x01) === 0) ctx.device('speech').write('reset', 0);
      ctx.state.control = value;
      return;
    }
    const bank = value >= 0x80 ? 0x80 | (value & 0x3f) : value;
    ctx.window(WINDOWS[addr & 0x03]).setBank(bank);
  }
};
