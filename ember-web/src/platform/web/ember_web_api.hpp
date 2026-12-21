/*
 * ------------------------------------------------------------------------
 * 名称：ember_web_api.hpp
 * 说明：Ember FC 模拟器 WebAssembly C API：简化的接口，直接基于 Machine 层，
 *       避开 Core/RequestRouter/ThreadPool 等多线程架构，更适合 Web 环境。
 *       支持 FC 卡带模式和学习机模式（裕兴/小霸王/步步高/金字塔等）。
 * 备注：所有函数均为 C 接口，供 Embind/JavaScript 调用。
 *       跨 wasm 边界的缓冲区一律传「wasm 内存地址」，
 *       JavaScript 侧通过 Module.HEAPU8 / Module.HEAPF32 读写，不要直接传 JS 数组。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <cstdint>
#include <cstddef>

#ifdef __cplusplus
extern "C" {
#endif

/** 手柄按键掩码。 */
#define EMBER_PAD_A      0x01
#define EMBER_PAD_B      0x02
#define EMBER_PAD_SELECT 0x04
#define EMBER_PAD_START  0x08
#define EMBER_PAD_UP     0x10
#define EMBER_PAD_DOWN   0x20
#define EMBER_PAD_LEFT   0x40
#define EMBER_PAD_RIGHT  0x80

/** 鼠标按键位。 */
#define EMBER_MOUSE_LEFT   1
#define EMBER_MOUSE_RIGHT  2
#define EMBER_MOUSE_MIDDLE 4

/** 鼠标事件类型。 */
#define EMBER_MOUSE_MOVE   0
#define EMBER_MOUSE_DOWN   1
#define EMBER_MOUSE_UP     2
#define EMBER_MOUSE_WHEEL  3
#define EMBER_MOUSE_LEAVE  4

/** 模拟器实例句柄。 */
typedef struct EmberEmulator EmberEmulator;

/** 创建模拟器实例。 */
EmberEmulator* ember_create(void);

/**
 * 创建模拟器实例并指定 mapper 插件目录（本机绝对路径）。
 * 原生平台（安卓）没有预加载的虚拟文件系统，用它替代 "/plugins"。
 * @param pluginDirectory 插件目录；传 NULL 或空串等价于 ember_create()。
 */
EmberEmulator* ember_create_with_plugin_dir(const char* pluginDirectory);

/** 销毁模拟器实例。 */
void ember_destroy(EmberEmulator* emu);

/**
 * 在 wasm 内存里分配一块缓冲区。
 * 供 JavaScript 侧暂存 ROM / 软盘镜像等数据。
 * @param size 字节数。
 * @return 缓冲区起始地址（wasm 内存地址）；分配失败返回 NULL。
 */
void* ember_alloc(size_t size);

/**
 * 释放 ember_alloc 分配的缓冲区。
 * @param ptr 缓冲区地址；传 NULL 不做处理。
 */
void ember_free(void* ptr);

/**
 * 加载 iNES 格式 ROM（自动识别 FC 卡带或学习机）。
 * @param data ROM 数据指针（wasm 内存地址）。
 * @param size 数据大小（字节）。
 * @return 0 成功，非 0 失败。
 */
int ember_load_rom(EmberEmulator* emu, const uint8_t* data, size_t size);

/**
 * 按机型名直接装载裸 ROM（无 iNES 头的学习机固件，例如上游 ember/roms/*.bin）。
 *
 * 跳过 iNES 解析，整份数据当作 ROM 本体交给指定机型。ROM 大小是否合法
 * 由机型自己校验，名字非法或大小不对都会通过 lastError 报出来。
 *
 * @param emu 模拟器实例。
 * @param data ROM 数据（裸 PRG，不含文件头）。
 * @param size 数据大小（字节）。
 * @param machineName 机型名，必须是 machine-catalog 认识的名字（yuxing/bbg98/...）。
 * @return 0 成功，非 0 失败。
 */
int ember_load_rom_as_machine(EmberEmulator* emu, const uint8_t* data, size_t size, const char* machineName);

/** 上电并运行。 */
void ember_power_on(EmberEmulator* emu);

/** 断电。 */
void ember_power_off(EmberEmulator* emu);

/** 软复位。 */
void ember_reset(EmberEmulator* emu);

/** 释放 Web 页面持有的键盘与手柄输入。 */
void ember_release_input(EmberEmulator* emu);

/** 暂停。 */
void ember_pause(EmberEmulator* emu);

/** 继续运行。 */
void ember_resume(EmberEmulator* emu);

/** 是否正在运行。 */
int ember_is_running(EmberEmulator* emu);

/** 是否通电。 */
int ember_is_powered_on(EmberEmulator* emu);

/**
 * 运行一帧画面。
 * @return 帧号。
 */
uint64_t ember_run_frame(EmberEmulator* emu);

/**
 * 获取帧缓冲（RGBA8，256x240）。
 * @return 指向像素数据的指针（wasm 内存地址）。
 */
const uint8_t* ember_get_framebuffer(EmberEmulator* emu);

/**
 * 把当前帧缓冲拷贝到调用方的缓冲区。
 * @param out 输出缓冲区（wasm 内存地址）。
 * @param max_bytes 输出缓冲区容量（字节）。
 * @return 实际拷贝的字节数；容量不足时返回 0。
 */
size_t ember_copy_framebuffer(EmberEmulator* emu, uint8_t* out, size_t max_bytes);

/** 帧宽度。 */
uint32_t ember_get_frame_width(EmberEmulator* emu);

/** 帧高度。 */
uint32_t ember_get_frame_height(EmberEmulator* emu);

/**
 * 当前机型的手柄口数量（2 = 裕兴/FC/金字塔/SB-2000，1 = 步步高等单口机型）。
 * 给 2 号口发指令前先查这个，单口机型不要发。
 */
int ember_pad_port_count(EmberEmulator* emu);

/**
 * 设置手柄 1 的按键。
 * @param buttons 按键掩码。
 * @return 0 成功；非 0 表示核心拒收（如单口机型收到越界端口）。
 */
int ember_set_controller1(EmberEmulator* emu, uint8_t buttons);

/**
 * 设置手柄 2 的按键。
 * @param buttons 按键掩码。
 */
int ember_set_controller2(EmberEmulator* emu, uint8_t buttons);

/**
 * 获取音频采样（单声道，float -1.0 ~ 1.0）。
 * @param out_samples 输出缓冲区（wasm 内存地址）。
 * @param max_samples 缓冲区最大采样数。
 * @return 实际写入的采样数。
 */
int ember_get_audio_samples(EmberEmulator* emu, float* out_samples, int max_samples);

/** 音频采样率。 */
int ember_get_audio_sample_rate(EmberEmulator* emu);

/** 每秒帧数。 */
double ember_get_fps(EmberEmulator* emu);

/** 获取最后一条错误消息。 */
const char* ember_get_error(EmberEmulator* emu);

// ============================================================================
// 扩展槽（苹果 II 类 / 中华学习机 / 金字塔 / 八通）
// ============================================================================

/**
 * 当前机型的扩展槽清单（JSON 文本）。
 *
 * 返回示例（无扩展槽的机型返回 "[]"）：
 * [{"slot":1,"card":"printer","name":"打印卡","acceptsRom":false,
 *   "choices":[{"card":"printer","name":"打印卡","kind":"builtin"}]}]
 *
 * 槽里插着卡时带 "card"（内置卡标识）或 "file"（ROM 卡文件名）与 "name"（显示名）。
 * 字符串指向 emu 内部缓冲，下次调用前有效；调用方立即复制。
 */
const char* ember_list_slots(EmberEmulator* emu);

/**
 * 往槽里插一张内置卡（card）或卡目录里的 ROM 卡（file 为文件名）。
 * 只记下配置，不当场重装配（与上游语义一致）；下次重装/重启该机型时生效。
 * @return 0 成功，非 0 失败（错误在 ember_get_error 里）。
 */
int ember_insert_card(EmberEmulator* emu, int slot, const char* card, const char* file);

/**
 * 按当前机型与槽位配置重新装配主机并恢复供电（「重启生效」用）。
 * @return 0 成功，非 0 失败。
 */
int ember_reassemble_machine(EmberEmulator* emu);

/**
 * 把槽里的卡拔掉（卡文件留在卡目录里）。
 * @return 0 成功，非 0 失败。
 */
int ember_remove_card(EmberEmulator* emu, int slot);

/** 当前机型是否有扩展槽（1 有，0 没有）。 */
int ember_has_slots(EmberEmulator* emu);

/**
 * 把一张 .rom 卡文件加入卡目录（按文件名存，同名覆盖）。
 * 前端通过 <input type=file> 读到的内容传进来。
 * @return 0 成功，非 0 失败。
 */
int ember_import_card_rom(EmberEmulator* emu, const char* fileName, const uint8_t* data, size_t size);

/**
 * 列出当前机型卡目录里的 .rom 文件名（JSON 字符串数组，如 ["a.rom","b.rom"]）。
 * 字符串指向 emu 内部缓冲，调用方立即复制。
 */
const char* ember_list_card_roms(EmberEmulator* emu);

// ============================================================================
// 键盘输入（学习机必备）
// ============================================================================

/**
 * 发送键盘事件。
 * @param code 物理键位，取 KeyboardEvent.code，如 "KeyA"、"Enter"、"Space"。
 * @param down 1 按下，0 松开。
 * @return 0 成功，非 0 失败。
 */
int ember_send_key(EmberEmulator* emu, const char* code, int down);

/**
 * 当前机型是否有内置键盘（学习机为 true，FC 为 false）。
 * 用于前端决定是否显示虚拟键盘或捕获键盘输入。
 */
int ember_has_keyboard(EmberEmulator* emu);

/** 添加一个 NES Game Genie 金手指码，成功返回 0。 */
int ember_cheat_add_game_genie(EmberEmulator* emu, const char* code);
/** 清空当前模拟器实例的金手指。 */
void ember_cheat_clear(EmberEmulator* emu);
/** 当前模拟器实例中的金手指数。 */
int ember_cheat_count(EmberEmulator* emu);

// ============================================================================
// 鼠标输入
// ============================================================================

/**
 * 发送鼠标事件。
 * @param kind 事件类型（EMBER_MOUSE_MOVE/DOWN/UP/WHEEL/LEAVE）。
 * @param x 画面 X 坐标（256x240 标准帧像素）。
 * @param y 画面 Y 坐标。
 * @param dx 相对位移 X。
 * @param dy 相对位移 Y。
 * @param buttons 当前按住的按键位（EMBER_MOUSE_LEFT/RIGHT/MIDDLE）。
 * @param wheel 滚轮滚动量（向下为正）。
 * @return 0 成功，非 0 失败。
 */
int ember_send_mouse(EmberEmulator* emu, int kind, double x, double y,
                     double dx, double dy, uint8_t buttons, double wheel);

/** 当前机型是否支持鼠标。 */
int ember_has_mouse(EmberEmulator* emu);

int ember_has_yuxing_modem(EmberEmulator* emu);
void ember_modem_enable(EmberEmulator* emu, int enabled);
int ember_modem_take_sent(EmberEmulator* emu);
int ember_modem_receive(EmberEmulator* emu, uint8_t value);
int ember_modem_receive_call(EmberEmulator* emu, const uint8_t* data, size_t size);

// ============================================================================
// 软驱（磁盘）
// ============================================================================

/** 软驱数量。 */
unsigned ember_floppy_drive_count(EmberEmulator* emu);

/**
 * 插入软盘镜像到指定软驱。
 * @param index 软驱编号（从 0 开始）。
 * @param data 镜像数据指针（wasm 内存地址）。
 * @param size 镜像大小（字节）。
 * @param write_protected 是否写保护（1 是，0 否）。
 * @param name 镜像名称/来源标识（字符串）。
 * @return 0 成功，非 0 失败。
 */
int ember_floppy_insert(EmberEmulator* emu, unsigned index,
                        const uint8_t* data, size_t size,
                        int write_protected, const char* name);

/**
 * 弹出指定软驱的盘片。
 * @param index 软驱编号。
 * @return 0 成功，非 0 失败。
 */
int ember_floppy_eject(EmberEmulator* emu, unsigned index);

/** Write a complete 1.44 MB image into a clean, idle, zero-filled drive. */
int ember_floppy_write_blank(EmberEmulator* emu, unsigned index, const uint8_t* data, size_t size);

/**
 * 指定软驱里是否有盘片。
 * @param index 软驱编号。
 * @return 1 有盘片，0 没有或编号无效。
 */
int ember_floppy_inserted(EmberEmulator* emu, unsigned index);

/**
 * 盘片是否已修改（需要保存）。
 * @param index 软驱编号。
 * @return 1 已修改，0 未修改或编号无效。
 */
/** 软驱马达是否在转：真机的读写灯跟马达同亮同灭，界面据此点亮指示灯。 */
int ember_floppy_motor_running(EmberEmulator* emu, unsigned index);

int ember_floppy_modified(EmberEmulator* emu, unsigned index);

/**
 * 软驱写入活动计数（单调递增，每次写盘 +1）。
 * @param index 软驱编号。
 * @return 累计写入次数；编号无效返回 0。
 * @remarks 界面拿它跟上一帧的值比较，变化即表示「这一刻正在写盘」，
 *          用于触发磁盘写入音效。不能改用 modified 标志 —— 那个只在
 *          「有未保存修改」时置位、保存后清零，无法反映写入的**时刻**。
 */
uint32_t ember_floppy_writes(EmberEmulator* emu, unsigned index);

/**
 * 获取盘片镜像数据（用于保存到本地）。
 * @param index 软驱编号。
 * @param out_size 输出：镜像大小（字节）。
 * @return 镜像数据指针（wasm 内存地址）；没有盘片返回 NULL。
 * @remarks 指针指向内部数据，调用 eject 或 insert 后失效。
 */
const uint8_t* ember_floppy_get_image(EmberEmulator* emu, unsigned index, size_t* out_size);

/* 存档：把主机与卡带的可变状态写成字节块，堆上分配后返回指针，大小写进 out_size。
   调用方用完要用 ember_free 释放。失败返回 nullptr。 */
uint8_t* ember_save_state(EmberEmulator* emu, size_t* out_size);

/* 读档：把 ember_save_state 写出的字节块恢复到主机。成功返回 1，失败返回 0。 */
int ember_load_state(EmberEmulator* emu, const uint8_t* data, size_t size);

/**
 * 设置或取消盘片的写保护。
 * @param index 软驱编号。
 * @param protect 非 0 表示写保护。
 * @return 0 成功；-1 emu 无效；-2 没有这个软驱。
 * @remarks 写保护由 FDC 控制器在执行写数据、格式化命令时拦截，学习机会收到
 *          「不可写」错误（ST1 的 NOT_WRITEABLE 位），与真机效果一致。
 */
int ember_floppy_set_write_protected(EmberEmulator* emu, unsigned index, int protect);

/**
 * 读取盘片的写保护状态。
 * @param index 软驱编号。
 * @return 1 写保护；0 未写保护（或没有这个软驱）。
 */
int ember_floppy_write_protected(EmberEmulator* emu, unsigned index);

// ============================================================================
// 打印机
// ============================================================================

/** 当前机型是否有打印机。 */
int ember_has_printer(EmberEmulator* emu);

/**
 * 自启动以来输出的页数。
 * @return 页数。
 */
uint64_t ember_printer_pages_output(EmberEmulator* emu);

/** 最新位图的更新序号。同一张纸补打也会更新。 */
uint64_t ember_printer_page_revision(EmberEmulator* emu);

/**
 * 获取最新一页打印输出（位图）。
 * @param out_width 输出：页宽（像素）。
 * @param out_height 输出：页高（像素）。
 * @param out_size 输出：位图数据大小（字节）。
 * @return 位图数据指针（1 位每像素，每行按字节补齐，高位在左）；没有页返回 NULL。
 */
const uint8_t* ember_printer_get_last_page(EmberEmulator* emu,
                                           unsigned* out_width,
                                           unsigned* out_height,
                                           size_t* out_size);
/** 读取从零开始编号的打印页。 */
const uint8_t* ember_printer_get_page(EmberEmulator* emu, size_t index,
                                      unsigned* width, unsigned* height, size_t* size);

/**
 * 当前页上是否已经有点。
 * @return 1 有内容，0 无内容或没有打印机。
 */
int ember_printer_page_has_content(EmberEmulator* emu);

/**
 * 当前页有内容且都已输出（纸停在撕纸位置，之后没有新内容）。
 * @return 1 是，0 否。
 */
int ember_printer_page_saved(EmberEmulator* emu);

/** 打印头在当前这张纸上已走的距离（像素，从页首算起）；没有打开纸时为 0。 */
int ember_printer_head_offset(EmberEmulator* emu);
uint32_t ember_printer_activity(EmberEmulator* emu);
uint32_t ember_floppy_writes(EmberEmulator* emu, unsigned index);

/**
 * 退纸：输出纸上的全部内容（含越过撕纸孔落在下一张上的部分），
 * 之后从新一张纸的页首打印；没有内容时没有效果。
 */
void ember_printer_flush_page(EmberEmulator* emu);

/**
 * 用户选的打印机型号：0 不接、1 九针、2 二十四针。
 * 选「不接」时主机的并口上没有打印机，ROM 会读到没纸。
 */
int ember_printer_get_model(EmberEmulator* emu);

/** 设置打印机型号（取值同 ember_printer_get_model）。 */
void ember_printer_set_model(EmberEmulator* emu, int model);

/**
 * 用户选的纸：0 窄行（80 列）、1 宽行（136 列，只有二十四针机认）。
 * 打印机在开始一张新纸时读取，所以改纸型要等下一张纸生效。
 */
int ember_printer_get_paper(EmberEmulator* emu);

/** 设置纸张（取值同 ember_printer_get_paper）。 */
void ember_printer_set_paper(EmberEmulator* emu, int paper);

// ============================================================================
// 磁带机
// ============================================================================

/** 当前机型是否有磁带机接口。 */
int ember_has_tape(EmberEmulator* emu);

/**
 * 载入磁带音频数据。
 * @param data 音频数据（96kHz 单声道 16 位 PCM）。
 * @param size 数据大小（字节）。
 * @return 0 成功，非 0 失败。
 */
int ember_tape_load(EmberEmulator* emu, const uint8_t* data, size_t size);

/** 播放、录音及停止。返回 0 表示成功。 */
int ember_tape_play(EmberEmulator* emu);
int ember_tape_record(EmberEmulator* emu);
int ember_tape_stop(EmberEmulator* emu);
int ember_tape_is_loaded(EmberEmulator* emu);
int ember_tape_is_recording(EmberEmulator* emu);
/** 已结束录音的单声道采样；调用方立即复制，无需释放。 */
const int16_t* ember_tape_get_recording(EmberEmulator* emu, size_t* out_samples);
unsigned ember_tape_recording_rate(void);

/** 倒带。 */
void ember_tape_rewind(EmberEmulator* emu);

/**
 * 磁带是否正在播放。
 * @return 1 播放中，0 未播放。
 */
int ember_tape_is_playing(EmberEmulator* emu);

/** 磁带当前位置（毫秒）；没有磁带时为 0。 */
int ember_tape_position(EmberEmulator* emu);

/** 磁带总时长（毫秒）；没有磁带或时长未知时为 0。 */
int ember_tape_duration(EmberEmulator* emu);

#ifdef __cplusplus
}
#endif
