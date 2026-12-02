/*
 * ------------------------------------------------------------------------
 * 名称：main.js
 * 说明：Mapper 241 的开放总线读取。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-02
 * 备注：照 VirtuaNESex 的 Mapper::ReadLow()：程序总线上没有器件的低位地址读回地址高字节，
 *       也就是 6502 开放总线上地址高字节浮到数据线的行为。
 *
 *       教育卡带在 $5000-$5FFF 挂了一颗 LPC 语音芯片（见 nesdev iNES Mapper 241
 *       的 LPC Speech Chip 一节），启动时用 LDA $5FF0 / AND #$40 / BEQ 等它置位
 *       报告“可以接收数据”。读回 0 会死在等待循环里，主程序和键盘扫描都跑不到。
 *       $5FF0 的高字节 $5F 位 6 为 1，等待循环正好通过。
 * ------------------------------------------------------------------------
 */

const LOW_FIRST = 0x4100;
const LOW_LAST = 0x5FFF;

export default {
  read(ctx, bus, addr) {
    if (bus !== 'cpu') return undefined;
    if (addr < LOW_FIRST || addr > LOW_LAST) return undefined;
    return addr >> 8;
  }
};
