/*
 * ------------------------------------------------------------------------
 * 名称：main.js
 * 说明：Mapper 15的寄存器逻辑。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-11-17
 * 备注：寄存器写入后统一重新计算各窗口，与状态保持一致。
 * ------------------------------------------------------------------------
 */

const PRG = ["prg-8000","prg-a000","prg-c000","prg-e000"];

function write(ctx, bus, addr, value) {
  ctx.nametable.set((value & 0x40) !== 0 ? 'horizontal' : 'vertical');
  const sub = value >> 7;
  let bank = (value & 0x7F) << 1;
  const mode = addr & 0x03;
  /*
   * 这里原本有一行
   *   ctx.window('chr-0000').setAccess(mode === 0 || mode === 3 ? 'r' : 'rw');
   * 按某些 100-in-1 硬件的规格，模式 0 和 3 下 CHR RAM 写保护。但 SuporV20 (C)
   * 这张卡是 PRG 512KB + CHR RAM 无 CHR ROM 的类型，全靠软件用 STA $2007 把图形
   * 数据写进 CHR RAM（ROM 里 209 处），而它切 bank 用的正是 STA $8000（模式 0）。
   * 一旦写保护，每次切 bank 都会把 CHR RAM 锁成只读，后续写入全部失败，
   * CHR RAM 保持全 0 —— 表现就是画面全黑，而 CPU、APU 和键盘照常工作。
   *
   * VirtuaNESex 的 Mapper015::Write() 只切 PRG bank 和镜像，完全不碰 CHR 的访问
   * 权限，这里与之一致。
   */
  const set = (slot, page) => ctx.window(PRG[slot]).setBank(page);
  switch (mode) {
    case 0:
      for (let slot = 0; slot < 4; slot += 1) set(slot, (bank + slot) ^ sub);
      break;
    case 1:
    case 3:
      bank |= sub;
      set(0, bank);
      set(1, bank + 1);
      bank = (mode === 3 ? bank : bank | 0x0E) | sub;
      set(2, bank);
      set(3, bank + 1);
      break;
    case 2:
      bank |= sub;
      for (let slot = 0; slot < 4; slot += 1) set(slot, bank);
      break;
  }
}

export default {
  reset(ctx) {
    write(ctx, 'cpu', 0x8000, 0);
  },
  write
};
