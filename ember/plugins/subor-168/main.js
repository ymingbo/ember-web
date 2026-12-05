// ------------------------------------------------------------------------
// 名称：main.js
// 说明：小霸王 V7 学习卡的寄存器逻辑：$5000 与 $5200 的程序页、镜像与背景图案表选择。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：寄存器写入后统一重新计算各窗口，与状态保持一致；背景图案表的选择交给电路 pattern：
//       名称表 2 的背景总是读图案表 1，$5200 位 1-0 为 2 时名称表 1、3 也读图案表 1。
// ------------------------------------------------------------------------

function update(ctx) {
  const state = ctx.state;
  const low = ctx.window('prg-8000-16k');
  const high = ctx.window('prg-c000-16k');
  if ((state.reg5200 & 0x04) !== 0) {
    const page = (state.reg5000 & 0x7f) * 2;
    low.setBank(page);
    high.setBank(page + 1);
  } else {
    low.setBank(state.reg5000 & 0x7f);
    high.setBank(0);
  }
  ctx.nametable.set((state.reg5200 & 0x01) !== 0 ? 'horizontal' : 'vertical');
  ctx.circuit('pattern').write(0, (state.reg5200 & 0x03) === 0x02 ? 0x0e : 0x04);
}

export default {
  /** 复位：$5000 与 $5200 回到 0 并重算窗口。 */
  reset(ctx) {
    ctx.state.reg5000 = 0;
    ctx.state.reg5200 = 0;
    update(ctx);
  },
  /** 写寄存器：$50xx 记为 $5000，其余记为 $5200，写后重算。 */
  write(ctx, bus, addr, value) {
    if ((addr & 0xff00) === 0x5000) ctx.state.reg5000 = value;
    else ctx.state.reg5200 = value;
    update(ctx);
  }
};
