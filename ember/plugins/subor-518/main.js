// ------------------------------------------------------------------------
// 名称：main.js
// 说明：小霸王 V13 学习卡（mapper 518 板）的寄存器逻辑：
//       $5000 的程序页与 $5200 的分页模式、镜像、背景图案表选择。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：$5200 的写入只有在位 2 为 1（32K 分页）
//       时才重新计算窗口，镜像与图案表的变化随下一次 $5000 的写入生效；
//       背景图案表的选择交给电路 pattern：位 1 为 1 时，
//       名称表落在镜像后第二页的背景图块读图案表 1。
// ------------------------------------------------------------------------

function update(ctx) {
  const state = ctx.state;
  const low = ctx.window('prg-8000-16k');
  const high = ctx.window('prg-c000-16k');
  if ((state.mode & 0x04) !== 0) {
    const page = (state.prgReg & 0x3f) << 1;
    low.setBank(page);
    high.setBank(page + 1);
  } else {
    low.setBank(state.prgReg & 0x7f);
    high.setBank(0);
  }
  state.mirrorH = (state.mode & 0x01) !== 0 ? 1 : 0;
  ctx.nametable.set(state.mirrorH ? 'horizontal' : 'vertical');
  applyPattern(ctx);
}

/**
 * 背景图案表按名称表所在的页选择：垂直镜像时名称表 1、3 在第二页，水平镜像时名称表 2、3 在第二页。
 */
function applyPattern(ctx) {
  const state = ctx.state;
  let mask = 0;
  if ((state.mode & 0x02) !== 0) mask = state.mirrorH ? 0x0c : 0x0a;
  ctx.circuit('pattern').write(0, mask);
}

export default {
  /** 复位：$5000 与 $5200 回到 0 并重算窗口。 */
  reset(ctx) {
    ctx.state.prgReg = 0;
    ctx.state.mode = 0;
    update(ctx);
  },
  /** 写寄存器：$5000 选程序页；$5200 位 2 为 1 时重算窗口，为 0 时只换图案表。 */
  write(ctx, bus, addr, value) {
    if (addr === 0x5000) {
      ctx.state.prgReg = value;
      update(ctx);
    } else if (addr === 0x5200) {
      ctx.state.mode = value;
      if ((value & 0x04) !== 0) update(ctx);
      else applyPattern(ctx);
    }
  }
};
