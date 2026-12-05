// ------------------------------------------------------------------------
// 名称：main.js
// 说明：八通 BT-686 的寄存器逻辑：锁存器、$4500 页号、
//       $8000-$FFFF 的来源（内置 ROM、系统卡、RAM 卡）、镜像与分带。
// 作者：sungbin
// 邮箱：sungbin@3578.cn
// 日期：2026-12-04
// 备注：程序区的前 512K 是内置 ROM，其后是系统卡（槽 2），系统卡在时 RAM 卡（槽 3）也在；
//       锁存器 0 与 1 选 $8000-$FFFF：都为 0 内置 ROM，
//       仅 1 为 1 系统卡槽，仅 0 为 1 RAM 卡槽，都为 1 什么也没有；
//       锁存器 2（或旧主板的锁存器 11）为 1 时分带，
//       锁存器 3 为 1 时水平镜像，锁存器 4 为 1 时写 $8000-$FFFF 装入 $4500；
//       锁存器 5 为 1 时 RAM 卡的 $C000-$FFFF 固定在卡的最后 16K；
//       RAM 卡映射在 $8000-$FFFF 时，写这个范围的数据经寄存器截获后由脚本写进 RAM 卡；
//       软驱控制器由清单声明（$4200 起写、$4300 起读）；
//       $4600 是语音芯片（裕兴的 LPC 解码器，字节没有被异或打乱），读出位 7 为 1 表示可以写；
//       一段语音的第一次写决定送法：“半字节”（$C0 加半字节，低半在先，$00 结束一段）
//       或“整字节”（文件头到 $FC 为止被跳过，之后是帧数据，连续 4 个 $FF 结束一段）；
//       旧主板（内置 ROM 校验值 B4300B49）只收整字节；
//       打印机：向 $4700 写 8 次，每次把写入值的位 7 移进一个字节，
//       锁存器 7 从 1 变 0 时把这个字节送给打印机；
//       $4017 位 0 是打印机的就绪线，由清单声明的状态线设备接上。
// ------------------------------------------------------------------------

const MASK_ROM_SIZE = 0x80000;
const PAGE_BYTES = 0x8000;
const HALF_BYTES = 0x4000;
const RAM_SIZE = 0x20000;
/** 旧主板的内置 ROM 的校验值。 */
const OLDER_BOARD_CRC = 0xb4300b49;
/** 语音送法：还没决定、半字节、整字节。 */
const FORMAT_UNKNOWN = 0;
const FORMAT_HALF = 1;
const FORMAT_WHOLE = 2;
/** 整字节送法里文件头的结束字节与连续多少个 $FF 算一段的结束。 */
const HEADER_END = 0xfc;
const STOPS_TO_END = 4;
/** 不决定送法的字节：整字节的填充 $FF、半字节的复位码 $00 与结束码 $DF。 */
const SPEECH_PAD = 0xff;
const SPEECH_RESET = 0x00;
const SPEECH_END = 0xdf;
/** 读 $4600 的位 7：语音芯片可以写；设备寄存器 ready 不为 0 表示可以写。 */
const SPEECH_WRITABLE = 0x80;
/** 半字节送法：高半字节为 $C 的字节带一个半字节。 */
const NIBBLE_TAG_MASK = 0xf0;
const NIBBLE_TAG = 0xc0;
const NIBBLE_MASK = 0x0f;

/** 内置 ROM 的校验值是不是旧主板的（宿主给的校验值是数字）。 */
function isOlderBoard(ctx) {
  return ctx.header.crc32Prg === OLDER_BOARD_CRC;
}

/** 语音芯片结束一段：复位解码器，下一段从复位过的解码器开始，第一次写再决定送法。 */
function endSpeechPhrase(ctx) {
  const state = ctx.state;
  state.speechFormat = FORMAT_UNKNOWN;
  state.speechInHeader = 1;
  state.speechStops = 0;
  ctx.device('speech').write('reset', 0);
}

/** 半字节送法：$C0 加半字节（低半在先），$00 结束一段，其他字节丢弃。 */
function writeSpeechHalf(ctx, value) {
  if ((value & NIBBLE_TAG_MASK) === NIBBLE_TAG) {
    ctx.device('speech').write('nibble', value & NIBBLE_MASK);
  } else if (value === SPEECH_RESET) {
    endSpeechPhrase(ctx);
  }
}

/** 整字节送法：文件头到 $FC 为止跳过，之后的帧数据送给芯片，连续几个 $FF 结束一段。 */
function writeSpeechWhole(ctx, value) {
  const state = ctx.state;
  if (state.speechInHeader !== 0) {
    if (value === HEADER_END) {
      state.speechInHeader = 0;
      state.speechStops = 0;
    }
    return;
  }
  if (value === SPEECH_PAD) {
    state.speechStops += 1;
    if (state.speechStops === STOPS_TO_END) {
      endSpeechPhrase(ctx);
      return;
    }
  } else {
    state.speechStops = 0;
  }
  ctx.device('speech').write('data', value);
}

/**
 * $4600 写：一段的第一次有效写决定送法，旧主板只收整字节；
 * 还没决定送法时跳过 $FF、$00、$DF：整字节的卡在一段末尾补一串 $FF，开机时也写几个 $FF 探测芯片，
 * 半字节的卡用 $00 复位、$DF 结束，每段都先写一个 $00，这些都不是一段的开头。
 */
function writeSpeech(ctx, value) {
  const state = ctx.state;
  if (state.speechFormat === FORMAT_UNKNOWN) {
    if (value === SPEECH_PAD || value === SPEECH_RESET || value === SPEECH_END) return;
    state.speechFormat = (value & NIBBLE_TAG_MASK) === NIBBLE_TAG && !isOlderBoard(ctx) ? FORMAT_HALF : FORMAT_WHOLE;
  }
  if (state.speechFormat === FORMAT_HALF) writeSpeechHalf(ctx, value);
  else writeSpeechWhole(ctx, value);
}

/** 锁存器 number（0 到 15）现在的值，0 或 1。 */
function latch(ctx, number) {
  return number < 8 ? (ctx.state.latches >> number) & 1 : (ctx.state.latches2 >> (number - 8)) & 1;
}

/** 把 $8000-$FFFF 的两个 16K 窗口都挂到程序区的某两个 16K 页。 */
function showRom(ctx, low, high) {
  const lowWindow = ctx.window('prg-8000');
  const highWindow = ctx.window('prg-c000');
  lowWindow.select('prg', low);
  lowWindow.setAccess('r');
  highWindow.select('prg', high);
  highWindow.setAccess('r');
  ctx.state.ramActive = 0;
}

/**
 * 把 $8000-$FFFF 接到 128K RAM 卡：低 16K 按 $4500 选，高 16K 由锁存器 5 定在最后 16K 或跟着页号。
 */
function showRam(ctx) {
  const page = ctx.state.page & 0x0f;
  const lower = ((page & 0x03) * PAGE_BYTES + ((page & 0x04) !== 0 ? HALF_BYTES : 0)) % RAM_SIZE;
  const upper = latch(ctx, 5) !== 0 ? RAM_SIZE - HALF_BYTES : (page * PAGE_BYTES + HALF_BYTES) % RAM_SIZE;
  const lowWindow = ctx.window('prg-8000');
  const highWindow = ctx.window('prg-c000');
  lowWindow.select('ram', 0);
  lowWindow.setOffset(lower);
  lowWindow.setAccess('rw');
  highWindow.select('ram', 0);
  highWindow.setOffset(upper);
  highWindow.setAccess('rw');
  ctx.state.ramActive = 1;
  ctx.state.ramLow = lower;
  ctx.state.ramHigh = upper;
}

/** 按锁存器与 $4500 重算 $8000-$FFFF 看的是内置 ROM、系统卡槽还是 RAM 卡，以及镜像与分带。 */
function update(ctx) {
  const romSize = ctx.storage('prg').size;
  const cardPages = romSize > MASK_ROM_SIZE ? (romSize - MASK_ROM_SIZE) / PAGE_BYTES : 0;
  const page = ctx.state.page & 0x0f;
  const slotTwo = latch(ctx, 1) !== 0;
  const slotThree = latch(ctx, 0) !== 0;
  if (slotTwo && slotThree) {
    ctx.window('prg-8000').unmap();
    ctx.window('prg-c000').unmap();
    ctx.state.ramActive = 0;
  } else if (slotTwo) {
    if (cardPages === 0) {
      ctx.window('prg-8000').unmap();
      ctx.window('prg-c000').unmap();
      ctx.state.ramActive = 0;
    } else {
      const first = (MASK_ROM_SIZE / HALF_BYTES) + 2 * (page & (cardPages - 1));
      showRom(ctx, first, first + 1);
    }
  } else if (slotThree) {
    if (cardPages === 0) {
      ctx.window('prg-8000').unmap();
      ctx.window('prg-c000').unmap();
      ctx.state.ramActive = 0;
    } else {
      showRam(ctx);
    }
  } else {
    showRom(ctx, page * 2, page * 2 + 1);
  }
  ctx.nametable.set(latch(ctx, 3) !== 0 ? 'horizontal' : 'vertical');
  /* 锁存器 11 只在旧主板上分带。 */
  ctx.circuit('band').write(0, latch(ctx, 2) !== 0 || (isOlderBoard(ctx) && latch(ctx, 11) !== 0) ? 1 : 0);
}

/** 访问 $4100-$41FF 设置一个锁存器：地址位 1-3 选锁存器，位 4 选第二组，位 0 是新值。 */
function setLatch(ctx, addr) {
  const bit = 1 << ((addr >> 1) & 0x07);
  const key = (addr & 0x10) !== 0 ? 'latches2' : 'latches';
  const current = ctx.state[key];
  const next = (addr & 0x01) !== 0 ? current | bit : current & ~bit;
  if (next === current) return;
  // 锁存器 7 从 1 变 0：把移好的字节送给打印机。
  if (key === 'latches' && (current & 0x80) !== 0 && (next & 0x80) === 0) ctx.device('printer').write('data', ctx.state.printShift);
  ctx.state[key] = next;
  update(ctx);
}

export default {
  /** 复位：锁存器、页号与打印、语音的送法状态回到初值。 */
  reset(ctx) {
    ctx.state.latches = 0;
    ctx.state.latches2 = 0;
    ctx.state.page = 0;
    ctx.state.printShift = 0;
    ctx.state.speechFormat = FORMAT_UNKNOWN;
    ctx.state.speechInHeader = 1;
    ctx.state.speechStops = 0;
    update(ctx);
  },
  /** 读寄存器：读 $4100-$41FF 也设置锁存器（读出地址高字节），$4600 读语音芯片是否可写。 */
  read(ctx, bus, addr) {
    if (addr <= 0x41ff) {
      setLatch(ctx, addr);
      return addr >> 8;
    }
    return addr === 0x4600 ? (ctx.device('speech').read('ready') !== 0 ? SPEECH_WRITABLE : 0) : 0;
  },
  /**
   * 写寄存器：锁存器、$4500 页号、$4600 语音、$4700 打印移位；
   * $8000 以上在锁存器 4 为 1 时选页，否则写 RAM 卡。
   */
  write(ctx, bus, addr, value) {
    if (addr >= 0x8000) {
      if (latch(ctx, 4) !== 0) {
        ctx.state.page = value;
        update(ctx);
      } else if (ctx.state.ramActive !== 0) {
        const base = addr < 0xc000 ? ctx.state.ramLow + (addr - 0x8000) : ctx.state.ramHigh + (addr - 0xc000);
        ctx.storage('ram').write(base % RAM_SIZE, value);
      }
    } else if (addr <= 0x41ff) {
      setLatch(ctx, addr);
    } else if (addr === 0x4500) {
      ctx.state.page = value;
      update(ctx);
    } else if (addr === 0x4600) {
      writeSpeech(ctx, value);
    } else if (addr === 0x4700) {
      ctx.state.printShift = ((ctx.state.printShift << 1) | (value >> 7)) & 0xff;
    }
  }
};
