// ------------------------------------------------------------------------
// 名称：main.js
// 说明：带字库的 C/E BASIC 与小霸王 V1.0 学习卡的寄存器逻辑：半区切换，以及半区对应的字库显示方式。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：变体 0（C/E BASIC）：前半区整个图案表都由字库的一个平面给出（方式 1），
//       后半区背景图块按名称表页 1 里的字节取字模（方式 2）；
//       变体 1（小霸王 V1.0）：前半区图案表读 8K 图案 RAM，
//       后半区背景图块按名称表页 1 里的字节取字库页（方式 3）；
//       名称表是垂直镜像，两页 1K 的名称表由卡带自己存放，字库电路读得到页 1。
// ------------------------------------------------------------------------

/** 按半区选 32K 程序页，并按变体与半区给字库电路选显示方式。 */
function update(ctx) {
  const second = ctx.state.second !== 0;
  ctx.window('prg-8000-32k').setBank(second ? 1 : 0);
  if (ctx.header.variant === 1) ctx.circuit('font').write(0, second ? 3 : 0);
  else ctx.circuit('font').write(0, second ? 2 : 1);
}

export default {
  /** 复位：名称表按竖直排列接到卡上的名称表 RAM，回到后半区，重算窗口。 */
  reset(ctx) {
    for (let slot = 0; slot < 4; slot += 1) ctx.nametable.map(slot, 'ntram', slot & 1);
    ctx.state.second = 1;
    update(ctx);
  },
  /** 每次写入在前后两个半区之间切换。 */
  write(ctx) {
    ctx.state.second ^= 1;
    update(ctx);
  }
};
