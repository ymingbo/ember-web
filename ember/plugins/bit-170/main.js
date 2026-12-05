// ------------------------------------------------------------------------
// 名称：main.js
// 说明：比特学习卡的寄存器逻辑：$5000 的页选择（整页或每 1K 换位）、镜像与位图文字开关。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：$8000-$FFFF 分成 32 个 1K 窗口，每个窗口单独换页：
//       位 4 为 1 时是下半 256K 的 32K 页，位 4 为 0 时是上半 256K 里
//       每个 8K 块的最后 1K；位 4 为 0 且位 6 为 1 时前 8 个窗口换成一个 8K 页。
//       寄存器按地址位 8-10 译码，只有第 0 号生效；
//       读 $5000-$5FFF 返回 $28。
// ------------------------------------------------------------------------

const WINDOW_COUNT = 32;
/**
 * $5000 的位：位 4 选下半 256K 的 32K 页（页号在低 3 位），
 * 位 6 把前 8 个窗口换成 8K 页，位 7 打开位图文字。
 */
const LOWER_HALF_BIT = 0x10;
const PAGE_32K_MASK = 0x07;
const PAGE_8K_BIT = 0x40;
const TEXT_BIT = 0x80;
/** 位 4 与位 3 同为 1 时水平镜像。 */
const HORIZONTAL_BITS = 0x18;
/** 8K 页号：低 4 位加上半 256K 的起点 $20，再把位 5 移到位 4。 */
const PAGE_8K_LOW_MASK = 0x0f;
const UPPER_HALF_8K = 0x20;
const PAGE_8K_HIGH_BIT = 0x20;
/** 一个 32K 页与一个 8K 页各占几个 1K 块。 */
const BLOCKS_PER_32K = 32;
const BLOCKS_PER_8K = 8;
/** 复位代码所在：上半 256K（第 256 块起）里每个 8K 块的最后 1K，窗口号放在位 3 起。 */
const RESET_BLOCK_BASE = 0x107;
const RESET_WINDOW_SHIFT = 3;
/** 读 $5000-$5FFF 读出的固定值。 */
const READ_VALUE = 0x28;
/** 地址位 8-10 译出寄存器号，只有第 0 号生效。 */
const REGISTER_SHIFT = 8;
const REGISTER_MASK = 0x07;

/** 按 $5000 重算 32 个 1K 窗口、镜像与位图文字开关。 */
function update(ctx) {
  const reg = ctx.state.reg;
  const blocks = ctx.storage('prg').size >> 10;
  for (let i = 0; i < WINDOW_COUNT; i++) {
    let block;
    if ((reg & LOWER_HALF_BIT) !== 0) {
      block = (reg & PAGE_32K_MASK) * BLOCKS_PER_32K + i;
    } else if ((reg & PAGE_8K_BIT) !== 0 && i < BLOCKS_PER_8K) {
      block = ((reg & PAGE_8K_LOW_MASK) | UPPER_HALF_8K | ((reg & PAGE_8K_HIGH_BIT) >> 1)) * BLOCKS_PER_8K + i;
    } else {
      block = RESET_BLOCK_BASE | (i << RESET_WINDOW_SHIFT);
    }
    ctx.window('prg-' + i).setBank(block % blocks);
  }
  ctx.nametable.set((reg & HORIZONTAL_BITS) === HORIZONTAL_BITS ? 'horizontal' : 'vertical');
  ctx.circuit('text').write(0, reg & TEXT_BIT);
}

export default {
  /** 复位：寄存器回到 0，窗口回到复位代码所在的页。 */
  reset(ctx) {
    ctx.state.reg = 0;
    update(ctx);
  },
  read() {
    return READ_VALUE;
  },
  /** 写寄存器：只有译码到第 0 号的写入生效。 */
  write(ctx, bus, addr, value) {
    if (((addr >> REGISTER_SHIFT) & REGISTER_MASK) !== 0) return;
    ctx.state.reg = value;
    update(ctx);
  }
};
