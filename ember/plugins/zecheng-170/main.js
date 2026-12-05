// ------------------------------------------------------------------------
// 名称：main.js
// 说明：泽诚型学习卡的寄存器逻辑：$5000 的 32K 页选择、镜像与位图文字开关，$5500 的设置位读出。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：寄存器按地址位 8-10 译码，只有译码到第 0 号（$5000、$5800）
//       的写入影响页与显示；读 $5000-$5FFF 返回 $28，$5500 返回 0（设置位全为 0）。
// ------------------------------------------------------------------------

function update(ctx) {
  const reg = ctx.state.reg;
  ctx.window('prg-8000-32k').setBank(reg & 0x0f);
  ctx.nametable.set((reg & 0x18) === 0x18 ? 'horizontal' : 'vertical');
  ctx.circuit('text').write(0, reg & 0x80);
}

export default {
  /** 复位：寄存器回到 0 并重算窗口。 */
  reset(ctx) {
    ctx.state.reg = 0;
    update(ctx);
  },
  /** 读 $5000-$5FFF：$5500 读出设置位，其余读出固定值。 */
  read(ctx, bus, addr) {
    return addr === 0x5500 ? 0 : 0x28;
  },
  /** 写寄存器：只有译码到第 0 号的写入生效。 */
  write(ctx, bus, addr, value) {
    if (((addr >> 8) & 0x07) !== 0) return;
    ctx.state.reg = value;
    update(ctx);
  }
};
